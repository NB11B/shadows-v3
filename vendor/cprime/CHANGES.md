# C′ Compiler Extensions & Exact Proof Port (`CHANGES.md`)

**Date:** 2027-01-01 EST  
**Base compiler:** `NB11B/shadows-v3/vendor/cprime` at commit `bdbf1ef686df4575f523f60a792e307684b9f6b9` (local copy only; nothing committed or pushed).  
**Build flags:** `-std=c11 -O2 -Wall -Wextra -Werror` (clean build, zero warnings).

---

## 1. Design: Arbitrary-Precision Exact Rationals in C′

### Representation & Why GMP
- C′'s `cp_ratio` (`src/cprime_exact.h`) already pairs an inline 64-bit `long small` fast path with a GMP `mpq_srcptr big` fallback, and `main.c` already links every compiled x86-64 executable against `-l:libgmp.so.10 -l:libc.so.6` via `ld`.
- The small-integer bottleneck was in **storage and stream I/O**:
  1. `table` (`cell`/`writecell`) was `static long (*table)[32]`, rejecting any non-inline `ratio` (any fraction or any integer outside `[LONG_MIN, LONG_MAX]`) with `EXPECTED_INLINE_INTEGER`.
  2. `receive` used a 64-byte `strtol` buffer, rejecting fractions and integers > 19 digits.
- **Chosen design:** Reuse the already-linked GMP (`libgmp.so.10`) by replacing `long` cells with `CellVal { long small; mpq_ptr big; }`:
  - Small integers stay inline (`big == NULL`) with zero heap allocation.
  - Any fraction or integer outside `[LONG_MIN, LONG_MAX]` promotes automatically to a heap-allocated `mpq_t` owned by the cell, and demotes back to inline `small` whenever a canonical integer fits in `long`.
  - Reads (`rt_cell`, `rt_rget`) copy `big` into the caller's `cp_region`, preserving C′'s region/ownership invariants (`borrows = 0`).
  - Overflow never silently wraps: arithmetic promotes via `__builtin_*_overflow` + `x64.c` `jo` slow-paths, and cell/index bounds fail closed.
  - Standalone x86-64 ELF linking (`as --64` + `ld -pie ... -l:libgmp.so.10 -l:libc.so.6`) is completely unchanged.

### DTBR Transactions & `CPRIME_VERIFY_UNDO`
- `src/transaction.h` was updated so `Undo` stores `CellVal old` (deep-cloned via `cell_clone`) and `tx.oracle` stores `CellVal (*oracle)[32]`.
- Rollback restores exact `CellVal`s and frees overwritten `big` pointers; `CPRIME_VERIFY_UNDO=1` verifies element-by-element exact equality (`cell_eq_cell`) across `0..tx.watermark-1` and zero-ness across `tx.watermark..high-1`.

### Minimal General-Purpose Language Additions
1. **Dynamic 1D exact-rational array (`rget`, `rset`, `rclear`)**: bump-allocated 1D `CellVal` buffer with O(1) arena reset `rclear(mark)` between certificates.
2. **Canonical reduced accessors (`rnum`, `rden`)**: return exact reduced numerator/denominator of `ratio` in both retained and `--legacy-reduced` modes (without altering `retained_only` `denominator`).
3. **Arbitrary-precision stream & file I/O**: upgraded `receive` to arbitrary-size exact rationals; added `argc`, `arg_byte`, `open_file`, `close_file`, `read_byte`, `unread_byte`, `read_ratio`, `put_byte`, `eput_byte`, `print_raw`, `eprint_raw`, `halt`.
4. **Syntax ergonomics in `src/frontend.c`**: added `>`, `<=`, `>=` (desugared to `lt` / `!lt`) and `else if` chaining.

---

## 2. Files Touched in the Compiler

```
src/frontend.c           + 38 / -  8
src/ownership.c          + 17 / -  0
src/runtime.c            +263 / - 13
src/transaction.h        + 43 / - 25
TOTAL                +361 / - 46
```

- **`src/runtime.c`**: `CellVal` big-rational cell table (`cell`/`writecell`/`clearcells`), 1D `rbuf` (`rget`/`rset`/`rclear`), `rnum`/`rden`, arbitrary-precision `receive`, file/CLI/byte I/O builtins, and `storage_cleanup`.
- **`src/transaction.h`**: `CellVal`-aware `Undo`, `tx.oracle`, `begin_tx`, `rollback_tx`, `publish_tx`, and `CPRIME_VERIFY_UNDO` verification.
- **`src/frontend.c`**: registered new builtins in `builtins[]`, added `<=`/`>=` tokens and `>`/`<=`/`>=` operators, and added `else if` support.
- **`src/ownership.c`**: registered new builtins in `primitives[]` (all `borrows = 0`).

---

## 3. Tests & Proof Port

- **Existing samples (all unchanged, identical output):**
  - `smoke.cprime` (`9/18`, `5`, `0`)
  - `hypergeom_proofs.cprime` (diff against `hypergeom_proofs.out`: identical)
  - `hypergeom_tampered.cprime` (diff against `hypergeom_tampered.out`: identical)
  - `analytic_core.cprime` (compiles and runs cleanly)
  - `proofs/test_dtbr_undo.cprime` under `--atomic-dtbr` + `CPRIME_VERIFY_UNDO=1` (`rc=20`, `UNDO_VERIFIED`)
- **Big-rational regression test (`proofs/test_bigratio.cprime`):**
  - `100! / 99! = 100` stored in `cell` and read back exact
  - `LONG_MAX + 1` overflow promotion in arithmetic, `cell`, and `rbuf`
  - Product of two 200+ digit rationals (result: 420-digit numerator, 415-digit denominator) stored in `cell`/`rbuf` and verified exact against Python `fractions.Fraction`
  - Harmonic sum `H_60` stored across `rbuf` and verified exact
- **Part 1 — Modular ODEs (`proofs/check_modular.cprime`):** 9/9 PROVED in 0.77 s; stdout byte-for-byte identical to C11+GMP `check_modular.log`.
- **Part 2 — Operator-word certificates (`proofs/check_certs.cprime`):** 1,415/1,415 checked in 3m 40s (`MATCH=189, DIFF=18, WORD_ONLY=1208, FAILED=0`); stdout byte-for-byte identical to C11+GMP `check_certs.log`.
- **Tamper suite (`proofs/run_tamper_tests_cprime.py`):** 17/17 REJECTED AS EXPECTED (including identical exact stderr residuals on all 6 modular tamper tests T01–T06).
