// SHADOWS-064B / SHADOWS-064C: Native RTX 5070 CUDA 13.4 (sm_120) Wire & Segment Acceleration Engine.
//
// Implements the 100% exact `kernel/frozen/shadow_exact_grammar.py` recognizer
// in __device__ CUDA C++ with zero recursion and exact 64/128-bit integer
// multinomial unranking.
//
// Subcommands:
//   sweep-depths <max_depth>          (1 <= max_depth <= 16)
//   sweep-cell <d> <t> <b> <r>        (1 <= d+t+b+r <= 32)
//   census-depths <min> <max> <budget_s> (SHADOWS-109; 1 <= min <= max <= 20)
//
// Outputs canonical JSON to stdout. Fails closed (non-zero exit) on any CUDA error.

#include <cuda_runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// Canonical symbol encoding matching D < T < B < R.
constexpr uint8_t SYM_D = 0;
constexpr uint8_t SYM_T = 1;
constexpr uint8_t SYM_B = 2;
constexpr uint8_t SYM_R = 3;

constexpr char SYM_CHARS[4] = {'D', 'T', 'B', 'R'};

constexpr uint32_t MAX_SWEEP_DEPTH = 16;
constexpr uint32_t MAX_CELL_DEPTH = 32;
constexpr uint32_t MAX_CELLS_D16 = 969;  // C(16 + 3, 3) = 969
constexpr uint32_t LUT_STRIDE = MAX_SWEEP_DEPTH + 1u;  // 17
constexpr uint32_t SAMPLE_STRATA = 512;

#define CUDA_CHECK(call)                                                       \
  do {                                                                         \
    cudaError_t err__ = (call);                                                \
    if (err__ != cudaSuccess) {                                                \
      std::fprintf(stderr, "CUDA error at %s:%d: %s\n", __FILE__, __LINE__,    \
                   cudaGetErrorString(err__));                                 \
      std::exit(2);                                                            \
    }                                                                          \
  } while (0)

// ---------------------------------------------------------------------------
// Exact __device__ grammar recognizer (100% parity with shadow_exact_grammar.py)
// ---------------------------------------------------------------------------

// EXTENSION slot arities (fixed lexical order 0..31):
//   0..7   : pi, e, i, -1, 1, 2, x, y                                  -> arity 0
//   8..27  : exp, ln, inv, half, minus, sqrt, sqr, sigma, sin, cos,
//            tan, arcsin, arccos, arctan, sinh, cosh, tanh,
//            arsinh, arcosh, artanh                                     -> arity 1
//   28..31 : log_x(y), pow, avg, hypot                                  -> arity 2
__device__ __forceinline__ int extension_slot_arity(uint32_t slot) {
  if (slot < 8u) return 0;
  if (slot < 28u) return 1;
  return 2;
}

__device__ __forceinline__ int parse_integer_block(const uint8_t* s, int pos,
                                                   int n) {
  int j = pos;
  while (j < n && (s[j] == SYM_D || s[j] == SYM_T)) {
    ++j;
  }
  if (j >= n || s[j] != SYM_B) {
    return -1;
  }
  return j + 1;
}

// Parse one expression tag at s[pos..n-1]. On success writes arity and returns
// next index; on failure returns -1.
__device__ __forceinline__ int parse_expression_header(const uint8_t* s,
                                                       int pos, int n,
                                                       int& arity_out) {
  if (pos >= n) return -1;
  uint8_t first = s[pos];
  if (first == SYM_B) {
    // Arithmetic tags: BD, BT, BB, BR (all 4 valid, all arity 2).
    if (pos + 1 >= n) return -1;
    arity_out = 2;
    return pos + 2;
  }
  if (first == SYM_R) {
    // Extension tags: R followed by 5 D/T symbols.
    if (pos + 5 >= n) return -1;
    uint32_t slot = 0u;
    #pragma unroll
    for (int k = 1; k <= 5; ++k) {
      uint8_t sym = s[pos + k];
      if (sym > SYM_T) return -1;  // Must be D (0) or T (1).
      slot = (slot << 1u) | static_cast<uint32_t>(sym);
    }
    arity_out = extension_slot_arity(slot);
    return pos + 6;
  }
  return -1;
}

// Parse `need` sequential operands starting at `pos`. Returns true iff all
// operands parse cleanly and consume the entire string (pos == n).
__device__ __forceinline__ bool parse_operands_to_end(const uint8_t* s, int pos,
                                                      int n, int need) {
  while (need > 0) {
    if (pos >= n) return false;
    if (s[pos] == SYM_R) {
      if (pos + 1 < n && s[pos + 1] == SYM_R) {
        // Nested expression: RR E
        int arity = 0;
        pos = parse_expression_header(s, pos + 2, n, arity);
        if (pos < 0) return false;
        need = need - 1 + arity;
      } else {
        // Fractional operand: R N N
        pos = parse_integer_block(s, pos + 1, n);
        if (pos < 0) return false;
        pos = parse_integer_block(s, pos, n);
        if (pos < 0) return false;
        --need;
      }
    } else {
      // Integer block operand: N = (D|T)* B
      pos = parse_integer_block(s, pos, n);
      if (pos < 0) return false;
      --need;
    }
  }
  return pos == n;
}

__device__ __forceinline__ bool parse_expression_exact(const uint8_t* s,
                                                       int n) {
  int arity = 0;
  int pos = parse_expression_header(s, 0, n, arity);
  if (pos < 0) return false;
  return parse_operands_to_end(s, pos, n, arity);
}

__device__ __forceinline__ bool parse_operand_exact(const uint8_t* s, int n) {
  return parse_operands_to_end(s, 0, n, 1);
}

// ---------------------------------------------------------------------------
// Kernel 1: Exhaustive 4^n depth sweep with shared-memory Pascal cell histogram
// ---------------------------------------------------------------------------

// Lookup table in constant memory: (d * 17 + t) * 17 + b -> cell index [0..num_cells-1]
__constant__ int16_t c_cell_lut[LUT_STRIDE * LUT_STRIDE * LUT_STRIDE];

__global__ void sweep_depth_kernel(
    int depth, uint64_t total_words, int num_cells,
    unsigned long long* d_cell_valid, unsigned long long* d_cell_expr,
    unsigned long long* d_cell_oper, unsigned long long* d_cell_dual,
    unsigned long long* d_sample_valid, unsigned long long* d_sample_invalid) {
  __shared__ unsigned int s_valid[MAX_CELLS_D16];
  __shared__ unsigned int s_expr[MAX_CELLS_D16];
  __shared__ unsigned int s_oper[MAX_CELLS_D16];
  __shared__ unsigned int s_dual[MAX_CELLS_D16];

  for (int i = threadIdx.x; i < num_cells; i += blockDim.x) {
    s_valid[i] = 0u;
    s_expr[i] = 0u;
    s_oper[i] = 0u;
    s_dual[i] = 0u;
  }
  __syncthreads();

  const uint64_t tid =
      static_cast<uint64_t>(blockIdx.x) * blockDim.x + threadIdx.x;
  const uint64_t stride = static_cast<uint64_t>(gridDim.x) * blockDim.x;

  // Stratum width for deterministic sampling across [0, total_words).
  const uint64_t stratum_size =
      (total_words + SAMPLE_STRATA - 1ULL) / SAMPLE_STRATA;

  for (uint64_t idx = tid; idx < total_words; idx += stride) {
    uint8_t word[MAX_SWEEP_DEPTH];
    uint32_t d = 0u, t = 0u, b = 0u;
    uint64_t tmp = idx;
    // Most-significant 2 bits = position 0 (lexicographic D < T < B < R order).
    for (int pos = depth - 1; pos >= 0; --pos) {
      uint8_t sym = static_cast<uint8_t>(tmp & 3ULL);
      word[pos] = sym;
      tmp >>= 2;
      d += (sym == SYM_D);
      t += (sym == SYM_T);
      b += (sym == SYM_B);
    }

    const bool expr_ok = parse_expression_exact(word, depth);
    const bool oper_ok = parse_operand_exact(word, depth);
    const bool is_valid = expr_ok || oper_ok;

    const uint32_t stratum =
        static_cast<uint32_t>(idx / (stratum_size > 0ULL ? stratum_size : 1ULL));
    const uint32_t safe_stratum =
        (stratum < SAMPLE_STRATA) ? stratum : (SAMPLE_STRATA - 1u);

    if (is_valid) {
      int16_t cell_id = c_cell_lut[(d * LUT_STRIDE + t) * LUT_STRIDE + b];
      atomicAdd(&s_valid[cell_id], 1u);
      if (expr_ok) atomicAdd(&s_expr[cell_id], 1u);
      if (oper_ok) atomicAdd(&s_oper[cell_id], 1u);
      if (expr_ok && oper_ok) atomicAdd(&s_dual[cell_id], 1u);
      if (static_cast<unsigned long long>(idx) < d_sample_valid[safe_stratum]) {
        atomicMin(&d_sample_valid[safe_stratum],
                  static_cast<unsigned long long>(idx));
      }
    } else {
      if (static_cast<unsigned long long>(idx) <
          d_sample_invalid[safe_stratum]) {
        atomicMin(&d_sample_invalid[safe_stratum],
                  static_cast<unsigned long long>(idx));
      }
    }
  }

  __syncthreads();
  for (int i = threadIdx.x; i < num_cells; i += blockDim.x) {
    if (s_valid[i] > 0u) atomicAdd(&d_cell_valid[i], s_valid[i]);
    if (s_expr[i] > 0u) atomicAdd(&d_cell_expr[i], s_expr[i]);
    if (s_oper[i] > 0u) atomicAdd(&d_cell_oper[i], s_oper[i]);
    if (s_dual[i] > 0u) atomicAdd(&d_cell_dual[i], s_dual[i]);
  }
}

// ---------------------------------------------------------------------------
// Kernel 2: Exact full multinomial cell unranking & grammar sweep
// ---------------------------------------------------------------------------

struct ValidWireHit {
  uint64_t rank;
  uint64_t packed_word;  // 2 bits per symbol: pos 0 in bits [1:0], etc.
  uint32_t mode_mask;    // bit 0 = expression, bit 1 = operand
};

__global__ void sweep_cell_kernel(
    uint32_t d, uint32_t t, uint32_t b, uint32_t r, uint64_t total_mult,
    uint32_t max_hits, ValidWireHit* d_hits, uint32_t* d_valid_count,
    uint32_t* d_expr_count, uint32_t* d_oper_count, uint32_t* d_dual_count,
    unsigned long long* d_sample_invalid) {
  const uint32_t n = d + t + b + r;
  const uint64_t tid =
      static_cast<uint64_t>(blockIdx.x) * blockDim.x + threadIdx.x;
  const uint64_t stride = static_cast<uint64_t>(gridDim.x) * blockDim.x;
  const uint64_t stratum_size =
      (total_mult + SAMPLE_STRATA - 1ULL) / SAMPLE_STRATA;

  for (uint64_t rank = tid; rank < total_mult; rank += stride) {
    uint32_t counts[4] = {d, t, b, r};
    uint32_t remaining = n;
    unsigned __int128 cur_mult = static_cast<unsigned __int128>(total_mult);
    unsigned __int128 rem_rank = static_cast<unsigned __int128>(rank);

    uint8_t word[MAX_CELL_DEPTH];
    uint64_t packed = 0ULL;

    for (uint32_t pos = 0u; pos < n; ++pos) {
      for (uint32_t sym = 0u; sym < 4u; ++sym) {
        uint32_t c = counts[sym];
        if (c == 0u) continue;
        unsigned __int128 block = (cur_mult * c) / remaining;
        if (rem_rank < block) {
          word[pos] = static_cast<uint8_t>(sym);
          packed |= (static_cast<uint64_t>(sym) << (2u * pos));
          counts[sym] -= 1u;
          remaining -= 1u;
          cur_mult = block;
          break;
        } else {
          rem_rank -= block;
        }
      }
    }

    const bool expr_ok = parse_expression_exact(word, static_cast<int>(n));
    const bool oper_ok = parse_operand_exact(word, static_cast<int>(n));
    if (expr_ok || oper_ok) {
      uint32_t slot = atomicAdd(d_valid_count, 1u);
      if (expr_ok) atomicAdd(d_expr_count, 1u);
      if (oper_ok) atomicAdd(d_oper_count, 1u);
      if (expr_ok && oper_ok) atomicAdd(d_dual_count, 1u);
      if (slot < max_hits) {
        d_hits[slot].rank = rank;
        d_hits[slot].packed_word = packed;
        d_hits[slot].mode_mask =
            (expr_ok ? 1u : 0u) | (oper_ok ? 2u : 0u);
      }
    } else {
      const uint32_t stratum = static_cast<uint32_t>(
          rank / (stratum_size > 0ULL ? stratum_size : 1ULL));
      const uint32_t safe_stratum =
          (stratum < SAMPLE_STRATA) ? stratum : (SAMPLE_STRATA - 1u);
      atomicMin(&d_sample_invalid[safe_stratum],
                static_cast<unsigned long long>(rank));
    }
  }
}

// ---------------------------------------------------------------------------
// Host helpers
// ---------------------------------------------------------------------------

struct DeviceInfo {
  std::string name;
  int major = 0;
  int minor = 0;
  int sm_count = 0;
  size_t total_mem_bytes = 0;
};

DeviceInfo init_cuda_device() {
  int count = 0;
  CUDA_CHECK(cudaGetDeviceCount(&count));
  if (count <= 0) {
    std::fprintf(stderr, "No CUDA device available (fail-closed, 0 fallbacks).\n");
    std::exit(3);
  }
  CUDA_CHECK(cudaSetDevice(0));
  cudaDeviceProp prop{};
  CUDA_CHECK(cudaGetDeviceProperties(&prop, 0));
  DeviceInfo info;
  info.name = prop.name;
  info.major = prop.major;
  info.minor = prop.minor;
  info.sm_count = prop.multiProcessorCount;
  info.total_mem_bytes = prop.totalGlobalMem;
  return info;
}

unsigned __int128 exact_comb(uint32_t n, uint32_t k) {
  if (k > n) return 0;
  if (k > n - k) k = n - k;
  unsigned __int128 res = 1;
  for (uint32_t i = 1; i <= k; ++i) {
    res = (res * (n - k + i)) / i;
  }
  return res;
}

unsigned __int128 exact_multinomial(uint32_t d, uint32_t t, uint32_t b,
                                    uint32_t r) {
  unsigned __int128 m = 1;
  m *= exact_comb(d + t, t);
  m *= exact_comb(d + t + b, b);
  m *= exact_comb(d + t + b + r, r);
  return m;
}

std::string decode_lex_index(uint64_t idx, int depth) {
  std::string s(depth, 'D');
  uint64_t tmp = idx;
  for (int pos = depth - 1; pos >= 0; --pos) {
    s[pos] = SYM_CHARS[tmp & 3ULL];
    tmp >>= 2;
  }
  return s;
}

std::string decode_packed_word(uint64_t packed, uint32_t n) {
  std::string s(n, 'D');
  for (uint32_t pos = 0u; pos < n; ++pos) {
    s[pos] = SYM_CHARS[(packed >> (2u * pos)) & 3ULL];
  }
  return s;
}

std::string unrank_host(uint32_t d, uint32_t t, uint32_t b, uint32_t r,
                        uint64_t total_mult, uint64_t rank) {
  uint32_t n = d + t + b + r;
  uint32_t counts[4] = {d, t, b, r};
  uint32_t remaining = n;
  unsigned __int128 cur_mult = total_mult;
  unsigned __int128 rem_rank = rank;
  std::string s(n, 'D');
  for (uint32_t pos = 0u; pos < n; ++pos) {
    for (uint32_t sym = 0u; sym < 4u; ++sym) {
      uint32_t c = counts[sym];
      if (c == 0u) continue;
      unsigned __int128 block = (cur_mult * c) / remaining;
      if (rem_rank < block) {
        s[pos] = SYM_CHARS[sym];
        counts[sym] -= 1u;
        remaining -= 1u;
        cur_mult = block;
        break;
      } else {
        rem_rank -= block;
      }
    }
  }
  return s;
}

int run_sweep_depths(int max_depth) {
  if (max_depth < 1 || max_depth > static_cast<int>(MAX_SWEEP_DEPTH)) {
    std::fprintf(stderr, "max_depth must be in [1, %u], got %d\n",
                 MAX_SWEEP_DEPTH, max_depth);
    return 1;
  }

  DeviceInfo dev = init_cuda_device();

  unsigned long long* d_cell_valid = nullptr;
  unsigned long long* d_cell_expr = nullptr;
  unsigned long long* d_cell_oper = nullptr;
  unsigned long long* d_cell_dual = nullptr;
  unsigned long long* d_sample_valid = nullptr;
  unsigned long long* d_sample_invalid = nullptr;

  CUDA_CHECK(cudaMalloc(&d_cell_valid, MAX_CELLS_D16 * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_cell_expr, MAX_CELLS_D16 * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_cell_oper, MAX_CELLS_D16 * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_cell_dual, MAX_CELLS_D16 * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_sample_valid, SAMPLE_STRATA * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_sample_invalid, SAMPLE_STRATA * sizeof(unsigned long long)));

  cudaEvent_t ev_start{}, ev_stop{};
  CUDA_CHECK(cudaEventCreate(&ev_start));
  CUDA_CHECK(cudaEventCreate(&ev_stop));

  uint64_t cumulative_words = 0ULL;
  uint64_t cumulative_valid = 0ULL;
  uint64_t cumulative_kernel_us = 0ULL;

  std::printf("{\n");
  std::printf("  \"command\": \"sweep-depths\",\n");
  std::printf("  \"device_name\": \"%s\",\n", dev.name.c_str());
  std::printf("  \"compute_capability\": \"%d.%d\",\n", dev.major, dev.minor);
  std::printf("  \"sm_count\": %d,\n", dev.sm_count);
  std::printf("  \"gpu_fallbacks\": 0,\n");
  std::printf("  \"max_depth\": %d,\n", max_depth);
  std::printf("  \"depths\": [\n");

  for (int depth = 1; depth <= max_depth; ++depth) {
    struct CellCoord {
      uint32_t d, t, b, r;
    };
    std::vector<CellCoord> cells;
    int16_t h_lut[LUT_STRIDE * LUT_STRIDE * LUT_STRIDE];
    std::memset(h_lut, -1, sizeof(h_lut));

    for (int d = depth; d >= 0; --d) {
      for (int t = depth - d; t >= 0; --t) {
        for (int b = depth - d - t; b >= 0; --b) {
          int r = depth - d - t - b;
          int16_t cid = static_cast<int16_t>(cells.size());
          h_lut[(d * static_cast<int>(LUT_STRIDE) + t) *
                    static_cast<int>(LUT_STRIDE) +
                b] = cid;
          cells.push_back({static_cast<uint32_t>(d), static_cast<uint32_t>(t),
                           static_cast<uint32_t>(b), static_cast<uint32_t>(r)});
        }
      }
    }
    const int num_cells = static_cast<int>(cells.size());
    CUDA_CHECK(cudaMemcpyToSymbol(c_cell_lut, h_lut, sizeof(h_lut)));

    CUDA_CHECK(cudaMemset(d_cell_valid, 0, num_cells * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_cell_expr, 0, num_cells * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_cell_oper, 0, num_cells * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_cell_dual, 0, num_cells * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_sample_valid, 0xFF, SAMPLE_STRATA * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_sample_invalid, 0xFF, SAMPLE_STRATA * sizeof(unsigned long long)));

    const uint64_t total_words = 1ULL << (2 * depth);
    const int threads = 256;
    const uint64_t max_blocks = static_cast<uint64_t>(dev.sm_count) * 64ULL;
    const uint64_t needed_blocks = (total_words + threads - 1ULL) / threads;
    const int blocks = static_cast<int>(
        needed_blocks < max_blocks ? needed_blocks : max_blocks);

    CUDA_CHECK(cudaEventRecord(ev_start));
    sweep_depth_kernel<<<blocks, threads>>>(
        depth, total_words, num_cells, d_cell_valid, d_cell_expr, d_cell_oper,
        d_cell_dual, d_sample_valid, d_sample_invalid);
    CUDA_CHECK(cudaGetLastError());
    CUDA_CHECK(cudaEventRecord(ev_stop));
    CUDA_CHECK(cudaEventSynchronize(ev_stop));

    float elapsed_ms = 0.0f;
    CUDA_CHECK(cudaEventElapsedTime(&elapsed_ms, ev_start, ev_stop));
    uint64_t elapsed_us = static_cast<uint64_t>(elapsed_ms * 1000.0f + 0.5f);
    if (elapsed_us == 0ULL) elapsed_us = 1ULL;

    std::vector<unsigned long long> h_valid(num_cells);
    std::vector<unsigned long long> h_expr(num_cells);
    std::vector<unsigned long long> h_oper(num_cells);
    std::vector<unsigned long long> h_dual(num_cells);
    std::vector<unsigned long long> h_sv(SAMPLE_STRATA);
    std::vector<unsigned long long> h_si(SAMPLE_STRATA);

    CUDA_CHECK(cudaMemcpy(h_valid.data(), d_cell_valid,
                          num_cells * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(h_expr.data(), d_cell_expr,
                          num_cells * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(h_oper.data(), d_cell_oper,
                          num_cells * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(h_dual.data(), d_cell_dual,
                          num_cells * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(h_sv.data(), d_sample_valid,
                          SAMPLE_STRATA * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(h_si.data(), d_sample_invalid,
                          SAMPLE_STRATA * sizeof(unsigned long long),
                          cudaMemcpyDeviceToHost));

    uint64_t depth_valid = 0ULL;
    uint64_t depth_expr = 0ULL;
    uint64_t depth_oper = 0ULL;
    uint64_t depth_dual = 0ULL;
    int non_empty_cells = 0;
    for (int i = 0; i < num_cells; ++i) {
      depth_valid += h_valid[i];
      depth_expr += h_expr[i];
      depth_oper += h_oper[i];
      depth_dual += h_dual[i];
      if (h_valid[i] > 0ULL) ++non_empty_cells;
    }
    uint64_t depth_excluded = total_words - depth_valid;
    uint64_t wps = static_cast<uint64_t>(
        (static_cast<unsigned __int128>(total_words) * 1000000ULL) /
        elapsed_us);

    cumulative_words += total_words;
    cumulative_valid += depth_valid;
    cumulative_kernel_us += elapsed_us;

    std::printf("    {\n");
    std::printf("      \"depth\": %d,\n", depth);
    std::printf("      \"cells\": %d,\n", num_cells);
    std::printf("      \"cells_with_valid\": %d,\n", non_empty_cells);
    std::printf("      \"unrestricted\": %llu,\n",
                static_cast<unsigned long long>(total_words));
    std::printf("      \"valid_wires\": %llu,\n",
                static_cast<unsigned long long>(depth_valid));
    std::printf("      \"expression_valid_wires\": %llu,\n",
                static_cast<unsigned long long>(depth_expr));
    std::printf("      \"operand_valid_wires\": %llu,\n",
                static_cast<unsigned long long>(depth_oper));
    std::printf("      \"dual_mode_wires\": %llu,\n",
                static_cast<unsigned long long>(depth_dual));
    std::printf("      \"excluded_wires\": %llu,\n",
                static_cast<unsigned long long>(depth_excluded));
    std::printf("      \"kernel_elapsed_us\": %llu,\n",
                static_cast<unsigned long long>(elapsed_us));
    std::printf("      \"wires_per_second\": %llu,\n",
                static_cast<unsigned long long>(wps));

    // Sample valid wires (deterministic min-per-stratum).
    std::printf("      \"sample_valid_wires\": [");
    bool first = true;
    for (uint32_t s = 0u; s < SAMPLE_STRATA; ++s) {
      if (h_sv[s] != ~0ULL) {
        if (!first) std::printf(", ");
        first = false;
        std::string w = decode_lex_index(h_sv[s], depth);
        std::printf("{\"lex_index\": %llu, \"wire\": \"%s\"}", h_sv[s],
                    w.c_str());
      }
    }
    std::printf("],\n");

    // Sample invalid wires (deterministic min-per-stratum for negative control).
    std::printf("      \"sample_invalid_wires\": [");
    first = true;
    for (uint32_t s = 0u; s < SAMPLE_STRATA; ++s) {
      if (h_si[s] != ~0ULL) {
        if (!first) std::printf(", ");
        first = false;
        std::string w = decode_lex_index(h_si[s], depth);
        std::printf("{\"lex_index\": %llu, \"wire\": \"%s\"}", h_si[s],
                    w.c_str());
      }
    }
    std::printf("],\n");

    // Non-empty Pascal cells for this depth.
    std::printf("      \"non_empty_cells\": [");
    first = true;
    for (int i = 0; i < num_cells; ++i) {
      if (h_valid[i] > 0ULL) {
        if (!first) std::printf(", ");
        first = false;
        std::printf("{\"coord\": [%u, %u, %u, %u], \"valid\": %llu, \"expr\": %llu, \"oper\": %llu, \"dual\": %llu}",
                    cells[i].d, cells[i].t, cells[i].b, cells[i].r,
                    h_valid[i], h_expr[i], h_oper[i], h_dual[i]);
      }
    }
    std::printf("]\n");
    std::printf("    }%s\n", (depth < max_depth ? "," : ""));
  }

  uint64_t cum_wps = static_cast<uint64_t>(
      (static_cast<unsigned __int128>(cumulative_words) * 1000000ULL) /
      (cumulative_kernel_us > 0ULL ? cumulative_kernel_us : 1ULL));
  std::printf("  ],\n");
  std::printf("  \"cumulative_words\": %llu,\n",
              static_cast<unsigned long long>(cumulative_words));
  std::printf("  \"cumulative_valid_wires\": %llu,\n",
              static_cast<unsigned long long>(cumulative_valid));
  std::printf("  \"cumulative_kernel_elapsed_us\": %llu,\n",
              static_cast<unsigned long long>(cumulative_kernel_us));
  std::printf("  \"cumulative_wires_per_second\": %llu\n",
              static_cast<unsigned long long>(cum_wps));
  std::printf("}\n");

  CUDA_CHECK(cudaEventDestroy(ev_start));
  CUDA_CHECK(cudaEventDestroy(ev_stop));
  CUDA_CHECK(cudaFree(d_cell_valid));
  CUDA_CHECK(cudaFree(d_cell_expr));
  CUDA_CHECK(cudaFree(d_cell_oper));
  CUDA_CHECK(cudaFree(d_cell_dual));
  CUDA_CHECK(cudaFree(d_sample_valid));
  CUDA_CHECK(cudaFree(d_sample_invalid));
  return 0;
}

int run_sweep_cell(uint32_t d, uint32_t t, uint32_t b, uint32_t r) {
  const uint32_t n = d + t + b + r;
  if (n < 1u || n > MAX_CELL_DEPTH) {
    std::fprintf(stderr, "Cell depth d+t+b+r must be in [1, %u], got %u\n",
                 MAX_CELL_DEPTH, n);
    return 1;
  }

  unsigned __int128 mult128 = exact_multinomial(d, t, b, r);
  if (mult128 > static_cast<unsigned __int128>(UINT64_MAX)) {
    std::fprintf(stderr, "Multinomial exceeds 64-bit rank space.\n");
    return 1;
  }
  const uint64_t total_mult = static_cast<uint64_t>(mult128);

  DeviceInfo dev = init_cuda_device();

  // Cap hit buffer at min(total_mult, 4,000,000) so cells like (3,1,8,4)
  // (3,603,600 orderings) can NEVER overflow.
  const uint32_t max_hits =
      (total_mult <= 4000000ULL) ? static_cast<uint32_t>(total_mult) : 4000000u;

  ValidWireHit* d_hits = nullptr;
  uint32_t* d_valid_count = nullptr;
  uint32_t* d_expr_count = nullptr;
  uint32_t* d_oper_count = nullptr;
  uint32_t* d_dual_count = nullptr;
  unsigned long long* d_sample_invalid = nullptr;

  CUDA_CHECK(cudaMalloc(&d_hits, static_cast<size_t>(max_hits) * sizeof(ValidWireHit)));
  CUDA_CHECK(cudaMalloc(&d_valid_count, sizeof(uint32_t)));
  CUDA_CHECK(cudaMalloc(&d_expr_count, sizeof(uint32_t)));
  CUDA_CHECK(cudaMalloc(&d_oper_count, sizeof(uint32_t)));
  CUDA_CHECK(cudaMalloc(&d_dual_count, sizeof(uint32_t)));
  CUDA_CHECK(cudaMalloc(&d_sample_invalid, SAMPLE_STRATA * sizeof(unsigned long long)));

  CUDA_CHECK(cudaMemset(d_valid_count, 0, sizeof(uint32_t)));
  CUDA_CHECK(cudaMemset(d_expr_count, 0, sizeof(uint32_t)));
  CUDA_CHECK(cudaMemset(d_oper_count, 0, sizeof(uint32_t)));
  CUDA_CHECK(cudaMemset(d_dual_count, 0, sizeof(uint32_t)));
  CUDA_CHECK(cudaMemset(d_sample_invalid, 0xFF, SAMPLE_STRATA * sizeof(unsigned long long)));

  cudaEvent_t ev_start{}, ev_stop{};
  CUDA_CHECK(cudaEventCreate(&ev_start));
  CUDA_CHECK(cudaEventCreate(&ev_stop));

  const int threads = 256;
  const uint64_t max_blocks = static_cast<uint64_t>(dev.sm_count) * 64ULL;
  const uint64_t needed_blocks = (total_mult + threads - 1ULL) / threads;
  const int blocks = static_cast<int>(
      needed_blocks < max_blocks ? needed_blocks : max_blocks);

  CUDA_CHECK(cudaEventRecord(ev_start));
  sweep_cell_kernel<<<blocks, threads>>>(
      d, t, b, r, total_mult, max_hits, d_hits, d_valid_count, d_expr_count,
      d_oper_count, d_dual_count, d_sample_invalid);
  CUDA_CHECK(cudaGetLastError());
  CUDA_CHECK(cudaEventRecord(ev_stop));
  CUDA_CHECK(cudaEventSynchronize(ev_stop));

  float elapsed_ms = 0.0f;
  CUDA_CHECK(cudaEventElapsedTime(&elapsed_ms, ev_start, ev_stop));
  uint64_t elapsed_us = static_cast<uint64_t>(elapsed_ms * 1000.0f + 0.5f);
  if (elapsed_us == 0ULL) elapsed_us = 1ULL;

  uint32_t h_valid_count = 0u, h_expr_count = 0u, h_oper_count = 0u, h_dual_count = 0u;
  CUDA_CHECK(cudaMemcpy(&h_valid_count, d_valid_count, sizeof(uint32_t), cudaMemcpyDeviceToHost));
  CUDA_CHECK(cudaMemcpy(&h_expr_count, d_expr_count, sizeof(uint32_t), cudaMemcpyDeviceToHost));
  CUDA_CHECK(cudaMemcpy(&h_oper_count, d_oper_count, sizeof(uint32_t), cudaMemcpyDeviceToHost));
  CUDA_CHECK(cudaMemcpy(&h_dual_count, d_dual_count, sizeof(uint32_t), cudaMemcpyDeviceToHost));

  const bool truncated = (h_valid_count > max_hits);
  const uint32_t copy_count = truncated ? max_hits : h_valid_count;
  std::vector<ValidWireHit> h_hits(copy_count);
  if (copy_count > 0u) {
    CUDA_CHECK(cudaMemcpy(h_hits.data(), d_hits,
                          static_cast<size_t>(copy_count) * sizeof(ValidWireHit),
                          cudaMemcpyDeviceToHost));
  }

  std::vector<unsigned long long> h_si(SAMPLE_STRATA);
  CUDA_CHECK(cudaMemcpy(h_si.data(), d_sample_invalid,
                        SAMPLE_STRATA * sizeof(unsigned long long),
                        cudaMemcpyDeviceToHost));

  // Deterministic canonical rank ordering.
  std::sort(h_hits.begin(), h_hits.end(),
            [](const ValidWireHit& a, const ValidWireHit& b) {
              return a.rank < b.rank;
            });

  const uint64_t excluded = total_mult - static_cast<uint64_t>(h_valid_count);
  const uint64_t wps = (total_mult * 1000000ULL) / elapsed_us;

  std::printf("{\n");
  std::printf("  \"command\": \"sweep-cell\",\n");
  std::printf("  \"device_name\": \"%s\",\n", dev.name.c_str());
  std::printf("  \"compute_capability\": \"%d.%d\",\n", dev.major, dev.minor);
  std::printf("  \"sm_count\": %d,\n", dev.sm_count);
  std::printf("  \"gpu_fallbacks\": 0,\n");
  std::printf("  \"coord\": [%u, %u, %u, %u],\n", d, t, b, r);
  std::printf("  \"depth\": %u,\n", n);
  std::printf("  \"total_raw_orderings\": %llu,\n",
              static_cast<unsigned long long>(total_mult));
  std::printf("  \"valid_count\": %u,\n", h_valid_count);
  std::printf("  \"expression_valid_count\": %u,\n", h_expr_count);
  std::printf("  \"operand_valid_count\": %u,\n", h_oper_count);
  std::printf("  \"dual_mode_count\": %u,\n", h_dual_count);
  std::printf("  \"excluded_count\": %llu,\n",
              static_cast<unsigned long long>(excluded));
  std::printf("  \"truncated\": %s,\n", truncated ? "true" : "false");
  std::printf("  \"kernel_elapsed_us\": %llu,\n",
              static_cast<unsigned long long>(elapsed_us));
  std::printf("  \"wires_per_second\": %llu,\n",
              static_cast<unsigned long long>(wps));

  std::printf("  \"valid_wires\": [\n");
  for (uint32_t i = 0u; i < copy_count; ++i) {
    std::string w = decode_packed_word(h_hits[i].packed_word, n);
    std::printf("    {\"rank\": %llu, \"wire\": \"%s\", \"mode_mask\": %u}%s\n",
                static_cast<unsigned long long>(h_hits[i].rank), w.c_str(),
                h_hits[i].mode_mask, (i + 1u < copy_count ? "," : ""));
  }
  std::printf("  ],\n");

  std::printf("  \"sample_invalid_wires\": [");
  bool first = true;
  for (uint32_t s = 0u; s < SAMPLE_STRATA; ++s) {
    if (h_si[s] != ~0ULL) {
      if (!first) std::printf(", ");
      first = false;
      std::string w = unrank_host(d, t, b, r, total_mult, h_si[s]);
      std::printf("{\"rank\": %llu, \"wire\": \"%s\"}", h_si[s], w.c_str());
    }
  }
  std::printf("]\n");
  std::printf("}\n");

  CUDA_CHECK(cudaEventDestroy(ev_start));
  CUDA_CHECK(cudaEventDestroy(ev_stop));
  CUDA_CHECK(cudaFree(d_hits));
  CUDA_CHECK(cudaFree(d_valid_count));
  CUDA_CHECK(cudaFree(d_expr_count));
  CUDA_CHECK(cudaFree(d_oper_count));
  CUDA_CHECK(cudaFree(d_dual_count));
  CUDA_CHECK(cudaFree(d_sample_invalid));
  return 0;
}


// ---------------------------------------------------------------------------
// SHADOWS-109: Exhaustive census depths 1..20 with prefix-automaton classes.
// ---------------------------------------------------------------------------
// Prefix automaton: deterministic LL(1) walk of the frozen grammar over a
// prefix. Return codes: PFX_DEAD (some symbol violates the grammar; no
// completion exists), PFX_ALIVE (input exhausted mid-parse; a completion
// exists because every partial state can be closed by D/B symbols),
// PFX_COMPLETE (full parse consumes the word exactly). Trailing symbols after
// a complete parse are DEAD because the grammar is prefix-free in each mode.

constexpr uint32_t CENSUS_MAX_DEPTH = 20;
constexpr uint32_t CENSUS_LUT_STRIDE = CENSUS_MAX_DEPTH + 1u;  // 21
constexpr uint32_t CENSUS_MAX_CELLS = 1771;  // C(23, 3)
constexpr uint32_t CENSUS_STRATA = 1024;
constexpr int PFX_DEAD = 0;
constexpr int PFX_ALIVE = 1;
constexpr int PFX_COMPLETE = 2;
constexpr int P_TRUNC = -2;
constexpr int P_DEAD = -1;

__constant__ int16_t c_census_lut[CENSUS_LUT_STRIDE * CENSUS_LUT_STRIDE *
                                  CENSUS_LUT_STRIDE];

__device__ __forceinline__ int pfx_integer_block(const uint8_t* s, int pos,
                                                 int n) {
  int j = pos;
  while (j < n && s[j] <= SYM_T) ++j;
  if (j >= n) return P_TRUNC;
  if (s[j] != SYM_B) return P_DEAD;
  return j + 1;
}

__device__ __forceinline__ int pfx_header(const uint8_t* s, int pos, int n,
                                          int& arity) {
  if (pos >= n) return P_TRUNC;
  const uint8_t first = s[pos];
  if (first == SYM_B) {
    if (pos + 1 >= n) return P_TRUNC;
    arity = 2;
    return pos + 2;
  }
  if (first == SYM_R) {
    uint32_t slot = 0u;
    for (int k = 1; k <= 5; ++k) {
      if (pos + k >= n) return P_TRUNC;
      const uint8_t sym = s[pos + k];
      if (sym > SYM_T) return P_DEAD;
      slot = (slot << 1u) | static_cast<uint32_t>(sym);
    }
    arity = extension_slot_arity(slot);
    return pos + 6;
  }
  return P_DEAD;
}

__device__ __forceinline__ int pfx_operands(const uint8_t* s, int pos, int n,
                                            int need) {
  while (need > 0) {
    if (pos >= n) return PFX_ALIVE;
    if (s[pos] == SYM_R) {
      if (pos + 1 >= n) return PFX_ALIVE;
      if (s[pos + 1] == SYM_R) {
        int arity = 0;
        pos = pfx_header(s, pos + 2, n, arity);
        if (pos == P_TRUNC) return PFX_ALIVE;
        if (pos < 0) return PFX_DEAD;
        need = need - 1 + arity;
      } else {
        pos = pfx_integer_block(s, pos + 1, n);
        if (pos == P_TRUNC) return PFX_ALIVE;
        if (pos < 0) return PFX_DEAD;
        pos = pfx_integer_block(s, pos, n);
        if (pos == P_TRUNC) return PFX_ALIVE;
        if (pos < 0) return PFX_DEAD;
        --need;
      }
    } else {
      pos = pfx_integer_block(s, pos, n);
      if (pos == P_TRUNC) return PFX_ALIVE;
      if (pos < 0) return PFX_DEAD;
      --need;
    }
  }
  return (pos == n) ? PFX_COMPLETE : PFX_DEAD;
}

__device__ __forceinline__ int pfx_expression(const uint8_t* s, int n) {
  int arity = 0;
  const int pos = pfx_header(s, 0, n, arity);
  if (pos == P_TRUNC) return PFX_ALIVE;
  if (pos < 0) return PFX_DEAD;
  return pfx_operands(s, pos, n, arity);
}

__global__ void census_depth_kernel(
    int depth, uint64_t base, uint64_t chunk_words, uint64_t total_words,
    int num_cells, unsigned long long* d_cell_valid,
    unsigned long long* d_cell_expr, unsigned long long* d_cell_oper,
    unsigned long long* d_cell_dual, unsigned long long* d_cell_ext,
    unsigned long long* d_totals,  // [0]=extendible [1]=return_infeasible
                                   // [2]=expr_alive [3]=oper_alive
                                   // [4]=words_processed
    unsigned long long* d_samples) {  // 3 * CENSUS_STRATA: valid, alive-not-valid, dead
  __shared__ unsigned int s_valid[CENSUS_MAX_CELLS];
  __shared__ unsigned int s_expr[CENSUS_MAX_CELLS];
  __shared__ unsigned int s_oper[CENSUS_MAX_CELLS];
  __shared__ unsigned int s_dual[CENSUS_MAX_CELLS];
  __shared__ unsigned int s_ext[CENSUS_MAX_CELLS];
  for (int i = threadIdx.x; i < num_cells; i += blockDim.x) {
    s_valid[i] = 0u; s_expr[i] = 0u; s_oper[i] = 0u; s_dual[i] = 0u; s_ext[i] = 0u;
  }
  __syncthreads();

  const uint64_t tid = static_cast<uint64_t>(blockIdx.x) * blockDim.x + threadIdx.x;
  const uint64_t stride = static_cast<uint64_t>(gridDim.x) * blockDim.x;
  const uint64_t stratum_size = (total_words + CENSUS_STRATA - 1ULL) / CENSUS_STRATA;
  unsigned long long l_ext = 0ULL, l_rinf = 0ULL, l_ea = 0ULL, l_oa = 0ULL, l_n = 0ULL;

  for (uint64_t off = tid; off < chunk_words; off += stride) {
    const uint64_t idx = base + off;
    uint8_t word[CENSUS_MAX_DEPTH];
    uint32_t d = 0u, t = 0u, b = 0u;
    uint64_t tmp = idx;
    for (int pos = depth - 1; pos >= 0; --pos) {
      const uint8_t sym = static_cast<uint8_t>(tmp & 3ULL);
      word[pos] = sym;
      tmp >>= 2;
      d += (sym == SYM_D); t += (sym == SYM_T); b += (sym == SYM_B);
    }
    const uint32_t r = static_cast<uint32_t>(depth) - d - t - b;
    const int es = pfx_expression(word, depth);
    const int os = pfx_operands(word, 0, depth, 1);
    const bool expr_ok = (es == PFX_COMPLETE);
    const bool oper_ok = (os == PFX_COMPLETE);
    const bool is_valid = expr_ok || oper_ok;
    const bool ext = (es != PFX_DEAD) || (os != PFX_DEAD);
    ++l_n;
    if (ext) ++l_ext;
    if (es != PFX_DEAD) ++l_ea;
    if (os != PFX_DEAD) ++l_oa;
    if (r > d + t) ++l_rinf;
    const int cell_id = c_census_lut[(d * CENSUS_LUT_STRIDE + t) * CENSUS_LUT_STRIDE + b];
    if (ext) atomicAdd(&s_ext[cell_id], 1u);
    const uint32_t stratum = static_cast<uint32_t>(idx / stratum_size);
    const uint32_t ss = stratum < CENSUS_STRATA ? stratum : CENSUS_STRATA - 1u;
    int cls;
    if (is_valid) {
      atomicAdd(&s_valid[cell_id], 1u);
      if (expr_ok) atomicAdd(&s_expr[cell_id], 1u);
      if (oper_ok) atomicAdd(&s_oper[cell_id], 1u);
      if (expr_ok && oper_ok) atomicAdd(&s_dual[cell_id], 1u);
      cls = 0;
    } else {
      cls = ext ? 1 : 2;
    }
    unsigned long long* slot = &d_samples[cls * CENSUS_STRATA + ss];
    if (static_cast<unsigned long long>(idx) < *slot) {
      atomicMin(slot, static_cast<unsigned long long>(idx));
    }
  }
  // Warp-reduce thread-local totals then one atomic per warp.
  for (int o = 16; o > 0; o >>= 1) {
    l_ext += __shfl_down_sync(0xffffffffu, l_ext, o);
    l_rinf += __shfl_down_sync(0xffffffffu, l_rinf, o);
    l_ea += __shfl_down_sync(0xffffffffu, l_ea, o);
    l_oa += __shfl_down_sync(0xffffffffu, l_oa, o);
    l_n += __shfl_down_sync(0xffffffffu, l_n, o);
  }
  if ((threadIdx.x & 31u) == 0u) {
    atomicAdd(&d_totals[0], l_ext);
    atomicAdd(&d_totals[1], l_rinf);
    atomicAdd(&d_totals[2], l_ea);
    atomicAdd(&d_totals[3], l_oa);
    atomicAdd(&d_totals[4], l_n);
  }
  __syncthreads();
  for (int i = threadIdx.x; i < num_cells; i += blockDim.x) {
    if (s_valid[i]) atomicAdd(&d_cell_valid[i], static_cast<unsigned long long>(s_valid[i]));
    if (s_expr[i]) atomicAdd(&d_cell_expr[i], static_cast<unsigned long long>(s_expr[i]));
    if (s_oper[i]) atomicAdd(&d_cell_oper[i], static_cast<unsigned long long>(s_oper[i]));
    if (s_dual[i]) atomicAdd(&d_cell_dual[i], static_cast<unsigned long long>(s_dual[i]));
    if (s_ext[i]) atomicAdd(&d_cell_ext[i], static_cast<unsigned long long>(s_ext[i]));
  }
}

std::string u128_to_string(unsigned __int128 v) {
  if (v == 0) return "0";
  std::string s;
  while (v > 0) { s.push_back(static_cast<char>('0' + static_cast<int>(v % 10))); v /= 10; }
  std::reverse(s.begin(), s.end());
  return s;
}

// census-depths <min_depth> <max_depth> <per_depth_budget_seconds>
// Chunked multi-launch: each launch covers at most 2^CHUNK_LOG2 words so a
// single kernel stays well below TDR-like watchdog limits (~0.5 s at d16
// throughput). Stops early (honest stopping depth) when a depth's measured
// GPU time exceeds the budget.
int run_census_depths(int min_depth, int max_depth, uint64_t budget_s) {
  if (min_depth < 1 || max_depth > static_cast<int>(CENSUS_MAX_DEPTH) || min_depth > max_depth) {
    std::fprintf(stderr, "depth range must satisfy 1 <= min <= max <= %u\n", CENSUS_MAX_DEPTH);
    return 1;
  }
  DeviceInfo dev = init_cuda_device();
  unsigned long long *d_cv, *d_ce, *d_co, *d_cd, *d_cx, *d_tot, *d_smp;
  const size_t cb = CENSUS_MAX_CELLS * sizeof(unsigned long long);
  CUDA_CHECK(cudaMalloc(&d_cv, cb)); CUDA_CHECK(cudaMalloc(&d_ce, cb));
  CUDA_CHECK(cudaMalloc(&d_co, cb)); CUDA_CHECK(cudaMalloc(&d_cd, cb));
  CUDA_CHECK(cudaMalloc(&d_cx, cb));
  CUDA_CHECK(cudaMalloc(&d_tot, 8 * sizeof(unsigned long long)));
  CUDA_CHECK(cudaMalloc(&d_smp, 3 * CENSUS_STRATA * sizeof(unsigned long long)));
  cudaEvent_t e0{}, e1{};
  CUDA_CHECK(cudaEventCreate(&e0)); CUDA_CHECK(cudaEventCreate(&e1));
  const uint64_t CHUNK_LOG2 = 32;
  const int threads = 256;
  const uint64_t blocks_cap = static_cast<uint64_t>(dev.sm_count) * 32ULL;

  std::printf("{\n  \"command\": \"census-depths\",\n");
  std::printf("  \"device_name\": \"%s\",\n  \"compute_capability\": \"%d.%d\",\n", dev.name.c_str(), dev.major, dev.minor);
  std::printf("  \"sm_count\": %d,\n  \"gpu_fallbacks\": 0,\n", dev.sm_count);
  std::printf("  \"chunk_words_max\": %llu,\n", 1ULL << CHUNK_LOG2);
  std::printf("  \"per_depth_budget_s\": %llu,\n", static_cast<unsigned long long>(budget_s));
  std::printf("  \"depths\": [\n");
  bool first_depth = true;
  int stop_depth = max_depth;
  std::string stop_reason = "completed_requested_range";
  for (int depth = min_depth; depth <= max_depth; ++depth) {
    struct CellCoord { uint32_t d, t, b, r; };
    std::vector<CellCoord> cells;
    std::vector<int16_t> lut(CENSUS_LUT_STRIDE * CENSUS_LUT_STRIDE * CENSUS_LUT_STRIDE, -1);
    for (int d = depth; d >= 0; --d)
      for (int t = depth - d; t >= 0; --t)
        for (int b = depth - d - t; b >= 0; --b) {
          lut[(d * CENSUS_LUT_STRIDE + t) * CENSUS_LUT_STRIDE + b] = static_cast<int16_t>(cells.size());
          cells.push_back({(uint32_t)d, (uint32_t)t, (uint32_t)b, (uint32_t)(depth - d - t - b)});
        }
    const int nc = static_cast<int>(cells.size());
    CUDA_CHECK(cudaMemcpyToSymbol(c_census_lut, lut.data(), lut.size() * sizeof(int16_t)));
    CUDA_CHECK(cudaMemset(d_cv, 0, cb)); CUDA_CHECK(cudaMemset(d_ce, 0, cb));
    CUDA_CHECK(cudaMemset(d_co, 0, cb)); CUDA_CHECK(cudaMemset(d_cd, 0, cb));
    CUDA_CHECK(cudaMemset(d_cx, 0, cb));
    CUDA_CHECK(cudaMemset(d_tot, 0, 8 * sizeof(unsigned long long)));
    CUDA_CHECK(cudaMemset(d_smp, 0xFF, 3 * CENSUS_STRATA * sizeof(unsigned long long)));
    const uint64_t total = 1ULL << (2 * depth);
    const uint64_t chunk = total < (1ULL << CHUNK_LOG2) ? total : (1ULL << CHUNK_LOG2);
    uint64_t launches = 0, kernel_us = 0, max_launch_us = 0;
    bool over_budget = false;
    for (uint64_t base = 0; base < total; base += chunk) {
      const uint64_t need = (chunk + threads - 1) / threads;
      const int blocks = static_cast<int>(need < blocks_cap ? need : blocks_cap);
      CUDA_CHECK(cudaEventRecord(e0));
      census_depth_kernel<<<blocks, threads>>>(depth, base, chunk, total, nc, d_cv, d_ce, d_co, d_cd, d_cx, d_tot, d_smp);
      CUDA_CHECK(cudaGetLastError());
      CUDA_CHECK(cudaEventRecord(e1));
      CUDA_CHECK(cudaEventSynchronize(e1));
      float ms = 0.0f;
      CUDA_CHECK(cudaEventElapsedTime(&ms, e0, e1));
      uint64_t us = static_cast<uint64_t>(ms * 1000.0f + 0.5f);
      if (us == 0) us = 1;
      kernel_us += us;
      if (us > max_launch_us) max_launch_us = us;
      ++launches;
      if (kernel_us > budget_s * 1000000ULL && base + chunk < total) { over_budget = true; break; }
    }
    if (over_budget) {
      stop_depth = depth - 1;
      std::fprintf(stderr, "depth %d exceeded budget after %llu launches\n", depth, (unsigned long long)launches);
      char buf[160];
      std::snprintf(buf, sizeof(buf), "depth_%d_exceeded_budget_%llus_after_%llu_launches_%lluus", depth,
                    (unsigned long long)budget_s, (unsigned long long)launches, (unsigned long long)kernel_us);
      stop_reason = buf;
      break;
    }
    std::vector<unsigned long long> hv(nc), he(nc), ho(nc), hd(nc), hx(nc), ht(8), hs(3 * CENSUS_STRATA);
    CUDA_CHECK(cudaMemcpy(hv.data(), d_cv, nc * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(he.data(), d_ce, nc * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(ho.data(), d_co, nc * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(hd.data(), d_cd, nc * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(hx.data(), d_cx, nc * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(ht.data(), d_tot, 8 * 8, cudaMemcpyDeviceToHost));
    CUDA_CHECK(cudaMemcpy(hs.data(), d_smp, 3 * CENSUS_STRATA * 8, cudaMemcpyDeviceToHost));
    unsigned long long sv = 0, se = 0, so = 0, sd = 0, sx = 0;
    for (int i = 0; i < nc; ++i) { sv += hv[i]; se += he[i]; so += ho[i]; sd += hd[i]; sx += hx[i]; }
    const uint64_t wps = static_cast<uint64_t>((static_cast<unsigned __int128>(total) * 1000000ULL) / kernel_us);
    std::printf("%s    {\n", first_depth ? "" : ",\n");
    first_depth = false;
    std::printf("      \"depth\": %d, \"cells\": %d, \"unrestricted\": \"%llu\", \"words_processed\": \"%llu\",\n", depth, nc,
                (unsigned long long)total, ht[4]);
    std::printf("      \"valid\": \"%llu\", \"expr\": \"%llu\", \"oper\": \"%llu\", \"dual\": \"%llu\",\n", sv, se, so, sd);
    std::printf("      \"extendible\": \"%llu\", \"extendible_cell_sum\": \"%llu\", \"expr_alive\": \"%llu\", \"oper_alive\": \"%llu\", \"return_infeasible\": \"%llu\",\n",
                ht[0], sx, ht[2], ht[3], ht[1]);
    std::printf("      \"launches\": %llu, \"kernel_us\": %llu, \"max_launch_us\": %llu, \"wires_per_second\": %llu,\n",
                (unsigned long long)launches, (unsigned long long)kernel_us, (unsigned long long)max_launch_us, (unsigned long long)wps);
    const char* names[3] = {"sample_valid", "sample_alive_invalid", "sample_dead"};
    for (int c = 0; c < 3; ++c) {
      std::printf("      \"%s\": [", names[c]);
      bool f = true;
      for (uint32_t s = 0; s < CENSUS_STRATA; ++s) {
        const unsigned long long v = hs[c * CENSUS_STRATA + s];
        if (v == ~0ULL) continue;
        std::printf("%s\"%s\"", f ? "" : ",", decode_lex_index(v, depth).c_str());
        f = false;
      }
      std::printf("],\n");
    }
    std::printf("      \"cell_rows\": [");
    for (int i = 0; i < nc; ++i) {
      std::printf("%s[%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu]", i ? "," : "", cells[i].d, cells[i].t, cells[i].b, cells[i].r,
                  hv[i], he[i], ho[i], hd[i], hx[i]);
    }
    std::printf("]\n    }");
    std::fflush(stdout);
    std::fprintf(stderr, "depth %d done: %llu us, %llu launches\n", depth, (unsigned long long)kernel_us, (unsigned long long)launches);
  }
  std::printf("\n  ],\n  \"stop_depth\": %d,\n  \"stop_reason\": \"%s\"\n}\n", stop_depth, stop_reason.c_str());
  cudaFree(d_cv); cudaFree(d_ce); cudaFree(d_co); cudaFree(d_cd); cudaFree(d_cx); cudaFree(d_tot); cudaFree(d_smp);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr,
                 "Usage:\n"
                 "  %s sweep-depths <max_depth>\n"
                 "  %s sweep-cell <d> <t> <b> <r>\n",
                 argv[0], argv[0]);
    return 1;
  }

  std::string cmd = argv[1];
  if (cmd == "sweep-depths") {
    if (argc != 3) {
      std::fprintf(stderr, "Usage: %s sweep-depths <max_depth>\n", argv[0]);
      return 1;
    }
    int max_depth = std::atoi(argv[2]);
    return run_sweep_depths(max_depth);
  }
  if (cmd == "census-depths") {
    if (argc != 5) {
      std::fprintf(stderr, "Usage: %s census-depths <min> <max> <budget_s>\n", argv[0]);
      return 1;
    }
    return run_census_depths(std::atoi(argv[2]), std::atoi(argv[3]),
                             static_cast<uint64_t>(std::strtoull(argv[4], nullptr, 10)));
  }
  if (cmd == "sweep-cell") {
    if (argc != 6) {
      std::fprintf(stderr, "Usage: %s sweep-cell <d> <t> <b> <r>\n", argv[0]);
      return 1;
    }
    int d = std::atoi(argv[2]);
    int t = std::atoi(argv[3]);
    int b = std::atoi(argv[4]);
    int r = std::atoi(argv[5]);
    if (d < 0 || t < 0 || b < 0 || r < 0) {
      std::fprintf(stderr, "Cell coordinates must be non-negative.\n");
      return 1;
    }
    return run_sweep_cell(static_cast<uint32_t>(d), static_cast<uint32_t>(t),
                          static_cast<uint32_t>(b), static_cast<uint32_t>(r));
  }

  std::fprintf(stderr, "Unknown subcommand: %s\n", cmd.c_str());
  return 1;
}
