#include "internal.h"
#include <stdio.h>
#include <stdlib.h>

// WP04-1 / WP04-3 Provenance-Bound CUDA Lowering Emitter (`bin/cprime --lower cuda`)
// Emits self-contained CUDA C++ bound to cprime-relational-ir-2.0.0 and
// runtime/cuda/cprime_exact_math.cuh + cprime_device_relspace.cuh with:
//   - canonical_cprime_bound = true
//   - zero-relspace short-circuit (Gate 4E-M)
//   - Class 3 GPU payload sharing (--opt-share)
//   - General function calls, arguments, multi-slot returns (struct/enum/TerminalStatus)
//   - Public relspace, declarative rule, and closed-nested tx lowering (WP04-3)

static int program_uses_table_io(const Program *p) {
    for (int f = 0; f < p->n; f++) {
        for (int i = 0; i < p->data[f].code.n; i++) {
            const Inst *ins = &p->data[f].code.data[i];
            if (ins->op == BUILTIN &&
                (!strcmp(ins->name, "receive") || !strcmp(ins->name, "cell") ||
                 !strcmp(ins->name, "writecell") || !strcmp(ins->name, "clearcells")))
                return 1;
        }
    }
    return 0;
}

static void emit_gpu_fn_proto(FILE *out, int id, int uses_rel) {
    if (uses_rel) {
        fprintf(out, "__device__ inline int cprime_dev_fn_%d(CpDevRelRuntime *rt, CpPrintBuf *pbuf, CpDevStats *stats, CpDevVal *ret_out, const CpDevVal *args, uint32_t fbits, int record_out, int tid);\n", id);
    } else {
        fprintf(out, "__device__ inline int cprime_dev_fn_%d(CpDevNode *hist, uint32_t *n_nodes, uint32_t *ev_clk, CpPrintBuf *pbuf, CpDevStats *stats, CpDevVal *ret_out, const CpDevVal *args, uint32_t fbits, int record_out, int tid);\n", id);
    }
}

static int label_referenced(const Function *f, int lbl) {
    for (int i = 0; i < f->code.n; i++) {
        const Inst *ins = &f->code.data[i];
        if ((ins->op == JUMP || ins->op == BRANCH_FALSE) && ins->x == lbl) return 1;
    }
    return 0;
}

static int collect_rule_footprint(const Function *f, int fp_sp[16], int fp_arg[16]) {
    if (!f->is_rule || f->values.n <= 0 || f->values.n > 512) return 0;
    int s_const[512], s_arg[512];
    for (int i = 0; i < f->values.n; i++) { s_const[i] = -1; s_arg[i] = -1; }
    int n_fp = 0;
    for (int i = 0; i < f->code.n; i++) {
        const Inst *ins = &f->code.data[i];
        if (ins->op == CONSTANT) s_const[ins->dest] = atoi(ins->name);
        else if (ins->op == ARGUMENT) s_arg[ins->dest] = ins->x;
        else if (ins->op == SAVE) { s_const[ins->dest] = s_const[ins->x]; s_arg[ins->dest] = s_arg[ins->x]; }
        else if (ins->op == BUILTIN) {
            if (!strcmp(ins->name, "rs_new_site") || !strcmp(ins->name, "rs_bond_create")) return 0; // dynamic alloc -> conservative global lock
            if (!strcmp(ins->name, "rs_get") || !strcmp(ins->name, "rs_set") ||
                !strcmp(ins->name, "rs_has_foreign_hold") || !strcmp(ins->name, "rs_bond_discharge") ||
                !strcmp(ins->name, "rs_attr_get")) {
                int sp = s_const[ins->args.data[0]];
                int ag = s_arg[ins->args.data[1]];
                if (sp >= 0 && ag >= 0 && n_fp < 16) {
                    int dup = 0;
                    for (int k = 0; k < n_fp; k++) if (fp_sp[k] == sp && fp_arg[k] == ag) dup = 1;
                    if (!dup) { fp_sp[n_fp] = sp; fp_arg[n_fp] = ag; n_fp++; }
                }
            }
        }
    }
    return n_fp;
}

static void emit_gpu_fn(FILE *out, int id, const Function *f, const Program *p, int uses_rel) {
    int nv = f->values.n > 0 ? f->values.n : 1;
    int fp_sp[16], fp_arg[16];
    int n_fp = (uses_rel && p->cuda_footprint_lock) ? collect_rule_footprint(f, fp_sp, fp_arg) : 0;
    if (uses_rel) {
        fprintf(out, "__device__ inline int cprime_dev_fn_%d(CpDevRelRuntime *rt, CpPrintBuf *pbuf, CpDevStats *stats, CpDevVal *ret_out, const CpDevVal *args, uint32_t fbits, int record_out, int tid) {\n", id);
    } else {
        fprintf(out, "__device__ inline int cprime_dev_fn_%d(CpDevNode *hist, uint32_t *n_nodes, uint32_t *ev_clk, CpPrintBuf *pbuf, CpDevStats *stats, CpDevVal *ret_out, const CpDevVal *args, uint32_t fbits, int record_out, int tid) {\n", id);
    }
    fprintf(out, "    CpDevVal v[%d] = {};\n", nv);
    if (n_fp > 0) {
        if (p->cuda_adaptive) fprintf(out, "    uint32_t _fp_keys[16] = {}; int _fp_n = 0; int _fp_held = 0; uint8_t _fp_dom = 0;\n");
        else fprintf(out, "    uint32_t _fp_keys[16] = {}; int _fp_n = 0; int _fp_held = 0;\n");
    }
    if (uses_rel) {
        fprintf(out, "    (void)v; (void)rt; (void)pbuf; (void)stats; (void)ret_out; (void)args; (void)fbits; (void)record_out; (void)tid;\n");
    } else {
        fprintf(out, "    (void)v; (void)hist; (void)n_nodes; (void)ev_clk; (void)pbuf; (void)stats; (void)ret_out; (void)args; (void)fbits; (void)record_out; (void)tid;\n");
    }

    const char *h_arr = uses_rel ? "rt->hist" : "hist";
    const char *h_cnt = uses_rel ? "&rt->n_nodes" : "n_nodes";
    const char *h_clk = uses_rel ? "&rt->ev_clk" : "ev_clk";
    const char *h_cap = uses_rel ? "4096U" : "256U";

    for (int i = 0; i < f->code.n; i++) {
        const Inst *ins = &f->code.data[i];
        switch (ins->op) {
        case LABEL:
            if (label_referenced(f, ins->x))
                fprintf(out, "L_%d_%d:\n", id, ins->x);
            break;
        case JUMP:
            fprintf(out, "    goto L_%d_%d;\n", id, ins->x);
            break;
        case BRANCH_FALSE:
            fprintf(out, "    if (!v[%d].b) goto L_%d_%d;\n", ins->dest, id, ins->x);
            break;
        case OPEN:
        case CLOSE:
            break;
        case ARGUMENT:
            fprintf(out, "    v[%d] = args[%d];\n", ins->dest, ins->x);
            break;
        case SAVE:
            fprintf(out, "    v[%d] = v[%d];\n", ins->dest, ins->x);
            break;
        case BOOLEAN:
            fprintf(out, "    v[%d].b = %d;\n", ins->dest, ins->x);
            break;
        case CONSTANT:
            fprintf(out, "    { v[%d].r = {}; v[%d].r.num = cp_i256_from_i64(%sLL); v[%d].r.den = cp_i256_from_i64(1); "
                         "v[%d].r.node_id = cp_dev_intern_rt(%s, %s, %s, v[%d].r.num, v[%d].r.den, 1, 0, 0); "
                         "v[%d].r.event_id = ++(*%s); stats->realization_events++; }\n",
                    ins->dest, ins->dest, ins->name, ins->dest,
                    ins->dest, h_arr, h_cnt, h_cap, ins->dest, ins->dest, ins->dest, h_clk);
            break;
        case BUILTIN: {
            int d = ins->dest;
            if (!strcmp(ins->name, "add") || !strcmp(ins->name, "sub") ||
                !strcmp(ins->name, "mul") || !strcmp(ins->name, "div")) {
                int a0 = ins->args.data[0], a1 = ins->args.data[1];
                int op_code = !strcmp(ins->name, "add") ? 2 : (!strcmp(ins->name, "sub") ? 3 : (!strcmp(ins->name, "mul") ? 4 : 5));
                if (ins->opt_kind == OPT_IDENTITY_ELIDE || ins->opt_kind == OPT_SHARED_PAYLOAD) {
                    fprintf(out, "    { v[%d].r.num = v[%d].r.num; v[%d].r.den = v[%d].r.den; v[%d].r.ws_base_den = v[%d].r.ws_base_den; v[%d].r.ws_pow_k = v[%d].r.ws_pow_k; stats->phys_elided_ops++;\n",
                            d, ins->opt_src, d, ins->opt_src, d, ins->opt_src, d, ins->opt_src);
                } else if (p->opt_ws_factor && (!strcmp(ins->name, "add") || !strcmp(ins->name, "sub"))) {
                    fprintf(out, "    { CpStatus _st = cp_ratio_addsub_ws(v[%d].r, v[%d].r, %d, fbits, v[%d].r); stats->phys_arith_ops++; if (_st != CP_OK) { %s return (int)_st; }\n",
                            a0, a1, !strcmp(ins->name, "sub") ? 1 : 0, d,
                            (n_fp > 0) ? (p->cuda_adaptive ? "if (_fp_held) { cp_dev_adaptive_unlock(rt, rt->footprint_mode, _fp_dom, _fp_keys, _fp_n); _fp_held = 0; }"
                                                           : "if (_fp_held) { cp_dev_fp_unlock_set(rt, _fp_keys, _fp_n); _fp_held = 0; }") : "");
                } else {
                    fprintf(out, "    { CpStatus _st = cp_ratio_%s(v[%d].r, v[%d].r, fbits, v[%d].r); stats->phys_arith_ops++; if (_st != CP_OK) { %s return (int)_st; }\n",
                            ins->name, a0, a1, d,
                            (n_fp > 0) ? (p->cuda_adaptive ? "if (_fp_held) { cp_dev_adaptive_unlock(rt, rt->footprint_mode, _fp_dom, _fp_keys, _fp_n); _fp_held = 0; }"
                                                           : "if (_fp_held) { cp_dev_fp_unlock_set(rt, _fp_keys, _fp_n); _fp_held = 0; }") : "");
                }
                fprintf(out, "      v[%d].r.origin0_node = v[%d].r.node_id; v[%d].r.origin1_node = v[%d].r.node_id;\n", d, a0, d, a1);
                fprintf(out, "      v[%d].r.origin0_ev = v[%d].r.event_id; v[%d].r.origin1_ev = v[%d].r.event_id;\n", d, a0, d, a1);
                fprintf(out, "      v[%d].r.node_id = cp_dev_intern_rt(%s, %s, %s, v[%d].r.num, v[%d].r.den, %d, v[%d].r.node_id, v[%d].r.node_id);\n",
                        d, h_arr, h_cnt, h_cap, d, d, op_code, a0, a1);
                fprintf(out, "      v[%d].r.event_id = ++(*%s); stats->realization_events++; }\n", d, h_clk);
            } else if (!strcmp(ins->name, "neg")) {
                int a0 = ins->args.data[0];
                fprintf(out, "    { v[%d].r = v[%d].r; v[%d].r.num = cp_i256_neg(v[%d].r.num); stats->phys_arith_ops++; "
                             "v[%d].r.node_id = cp_dev_intern_rt(%s, %s, %s, v[%d].r.num, v[%d].r.den, 6, v[%d].r.node_id, 0); "
                             "v[%d].r.event_id = ++(*%s); stats->realization_events++; }\n",
                        d, a0, d, a0, d, h_arr, h_cnt, h_cap, d, d, a0, d, h_clk);
            } else if (!strcmp(ins->name, "not")) {
                fprintf(out, "    v[%d].b = !v[%d].b;\n", d, ins->args.data[0]);
            } else if (!strcmp(ins->name, "eq") || !strcmp(ins->name, "value_equal")) {
                fprintf(out, "    v[%d].b = %s(v[%d].r, v[%d].r) ? 1 : 0;\n",
                        d, p->opt_ws_factor ? "cp_ratio_value_eq_ws" : "cp_ratio_value_eq", ins->args.data[0], ins->args.data[1]);
            } else if (!strcmp(ins->name, "ne")) {
                fprintf(out, "    v[%d].b = %s(v[%d].r, v[%d].r) ? 0 : 1;\n",
                        d, p->opt_ws_factor ? "cp_ratio_value_eq_ws" : "cp_ratio_value_eq", ins->args.data[0], ins->args.data[1]);
            } else if (!strcmp(ins->name, "representation_equal")) {
                fprintf(out, "    v[%d].b = %s(v[%d].r, v[%d].r) ? 1 : 0;\n",
                        d, p->opt_ws_factor ? "cp_ratio_repr_eq_ws" : "cp_ratio_repr_eq", ins->args.data[0], ins->args.data[1]);
            } else if (!strcmp(ins->name, "construction_equal")) {
                fprintf(out, "    v[%d].b = (v[%d].r.node_id == v[%d].r.node_id) ? 1 : 0;\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (!strcmp(ins->name, "event_equal")) {
                fprintf(out, "    v[%d].b = (v[%d].r.event_id == v[%d].r.event_id) ? 1 : 0;\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (!strcmp(ins->name, "event_id")) {
                int a0 = ins->args.data[0];
                fprintf(out, "    { v[%d].r = cp_dev_make_i64((int64_t)v[%d].r.event_id); }\n", d, a0);
            } else if (!strcmp(ins->name, "history_size")) {
                fprintf(out, "    { v[%d].r = cp_dev_make_i64((int64_t)(*%s)); }\n", d, h_cnt);
            } else if (!strcmp(ins->name, "lt")) {
                int a0 = ins->args.data[0], a1 = ins->args.data[1];
                fprintf(out, "    { CpDevRatio _diff = {}; cp_ratio_sub(v[%d].r, v[%d].r, 0, _diff); "
                             "v[%d].b = (!cp_i256_is_zero(_diff.num) && (_diff.num.neg ^ _diff.den.neg)) ? 1 : 0; }\n",
                        a0, a1, d);
            } else if (!strcmp(ins->name, "pick")) {
                int c = ins->args.data[0], a0 = ins->args.data[1], a1 = ins->args.data[2];
                fprintf(out, "    v[%d] = v[%d].b ? v[%d] : v[%d];\n", d, c, a0, a1);
            } else if (!strcmp(ins->name, "origin")) {
                int a0 = ins->args.data[0], a1 = ins->args.data[1];
                fprintf(out, "    { uint32_t _oid = (v[%d].r.num.lo[0] == 0) ? v[%d].r.origin0_node : v[%d].r.origin1_node;\n"
                             "      uint32_t _oev = (v[%d].r.num.lo[0] == 0) ? v[%d].r.origin0_ev : v[%d].r.origin1_ev;\n"
                             "      v[%d].r = {}; v[%d].r.num = %s[_oid].num; v[%d].r.den = %s[_oid].den; "
                             "v[%d].r.node_id = _oid; v[%d].r.event_id = _oev; }\n",
                        a1, a0, a0, a1, a0, a0, d, d, h_arr, d, h_arr, d, d);
            } else if (!strcmp(ins->name, "numerator")) {
                int a0 = ins->args.data[0];
                fprintf(out, "    { CpDevRatio _m = {}; cp_ws_materialize(v[%d].r, _m); v[%d].r = {}; v[%d].r.num = _m.num; v[%d].r.den = cp_i256_from_i64(1); "
                             "v[%d].r.node_id = cp_dev_intern_rt(%s, %s, %s, v[%d].r.num, v[%d].r.den, 7, v[%d].r.node_id, 0); "
                             "v[%d].r.event_id = ++(*%s); stats->realization_events++; }\n",
                        a0, d, d, d, d, h_arr, h_cnt, h_cap, d, d, a0, d, h_clk);
            } else if (!strcmp(ins->name, "denominator")) {
                int a0 = ins->args.data[0];
                fprintf(out, "    { CpDevRatio _m = {}; cp_ws_materialize(v[%d].r, _m); v[%d].r = {}; v[%d].r.num = _m.den; v[%d].r.den = cp_i256_from_i64(1); "
                             "v[%d].r.node_id = cp_dev_intern_rt(%s, %s, %s, v[%d].r.num, v[%d].r.den, 8, v[%d].r.node_id, 0); "
                             "v[%d].r.event_id = ++(*%s); stats->realization_events++; }\n",
                        a0, d, d, d, d, h_arr, h_cnt, h_cap, d, d, a0, d, h_clk);
            } else if (!strcmp(ins->name, "arg")) {
                if (uses_rel && ins->args.n > 0) {
                    fprintf(out, "    v[%d].r = cp_dev_make_i64(cp_dev_scalar(v[%d].r) == 1 ? (int64_t)rt->round_id : (int64_t)tid);\n", d, ins->args.data[0]);
                } else {
                    fprintf(out, "    v[%d].r = cp_dev_make_i64((int64_t)tid);\n", d);
                }
            } else if (!strcmp(ins->name, "floor")) {
                fprintf(out, "    v[%d].r = cp_dev_floor(v[%d].r);\n", d, ins->args.data[0]);
            } else if (uses_rel && !strcmp(ins->name, "receive")) {
                fprintf(out, "    v[%d].r = cp_dev_receive(rt);\n", d);
            } else if (uses_rel && !strcmp(ins->name, "cell")) {
                fprintf(out, "    v[%d].r = cp_dev_cell_get(rt, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (uses_rel && !strcmp(ins->name, "writecell")) {
                fprintf(out, "    v[%d].r = cp_dev_cell_set(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else if (uses_rel && !strcmp(ins->name, "tx_push")) {
                if (n_fp > 0) {
                    fputs("    { _fp_n = 0; ", out);
                    for (int k = 0; k < n_fp; k++)
                        fprintf(out, "_fp_keys[_fp_n++] = cp_dev_fp_key(cp_dev_make_i64(%d), args[%d].r); ", fp_sp[k], fp_arg[k]);
                    if (p->cuda_adaptive) {
                        fprintf(out, "_fp_dom = cp_dev_adaptive_domain(rt, _fp_keys, _fp_n); cp_dev_adaptive_lock(rt, rt->footprint_mode, _fp_dom, _fp_keys, _fp_n); _fp_held = 1; v[%d].r = cp_dev_make_i64(1); }\n", d);
                    } else {
                        fprintf(out, "_fp_n = cp_dev_fp_lock_set(rt, _fp_keys, _fp_n); _fp_held = 1; v[%d].r = cp_dev_make_i64(1); }\n", d);
                    }
                } else {
                    fprintf(out, "    v[%d].r = cp_dev_tx_push(rt, tid);\n", d);
                }
            } else if (uses_rel && !strcmp(ins->name, "tx_commit")) {
                if (n_fp > 0) {
                    if (p->cuda_adaptive) {
                        fprintf(out, "    { if (_fp_held) { cp_dev_adaptive_unlock(rt, rt->footprint_mode, _fp_dom, _fp_keys, _fp_n); _fp_held = 0; } v[%d].r = cp_dev_make_i64(1); }\n", d);
                    } else {
                        fprintf(out, "    { if (_fp_held) { cp_dev_fp_unlock_set(rt, _fp_keys, _fp_n); _fp_held = 0; } v[%d].r = cp_dev_make_i64(1); }\n", d);
                    }
                } else {
                    fprintf(out, "    v[%d].r = cp_dev_tx_commit(rt);\n", d);
                }
            } else if (uses_rel && !strcmp(ins->name, "tx_rollback")) {
                if (n_fp > 0) {
                    if (p->cuda_adaptive) {
                        fprintf(out, "    { if (_fp_held) { cp_dev_adaptive_unlock(rt, rt->footprint_mode, _fp_dom, _fp_keys, _fp_n); _fp_held = 0; } v[%d].r = cp_dev_make_i64(0); }\n", d);
                    } else {
                        fprintf(out, "    { if (_fp_held) { cp_dev_fp_unlock_set(rt, _fp_keys, _fp_n); _fp_held = 0; } v[%d].r = cp_dev_make_i64(0); }\n", d);
                    }
                } else {
                    fprintf(out, "    v[%d].r = cp_dev_tx_rollback(rt);\n", d);
                }
            } else if (uses_rel && !strcmp(ins->name, "rs_new_site")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_new_site(rt, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (uses_rel && !strcmp(ins->name, "rs_get")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_get(rt, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (uses_rel && !strcmp(ins->name, "rs_set")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_set(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else if (uses_rel && !strcmp(ins->name, "rs_bond_create")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_bond_create(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else if (uses_rel && !strcmp(ins->name, "rs_has_foreign_hold")) {
                fprintf(out, "    v[%d].b = cp_dev_rs_has_foreign_hold(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else if (uses_rel && !strcmp(ins->name, "rs_bond_discharge")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_bond_discharge(rt, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1]);
            } else if (uses_rel && !strcmp(ins->name, "rs_attr_get")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_attr_get(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else if (uses_rel && !strcmp(ins->name, "rs_attr_put")) {
                fprintf(out, "    v[%d].r = cp_dev_rs_attr_put(rt, v[%d].r, v[%d].r, v[%d].r);\n", d, ins->args.data[0], ins->args.data[1], ins->args.data[2]);
            } else {
                fail("--lower cuda: unsupported builtin '%s' (fail-closed)", ins->name);
            }
            break;
        }
        case CALL: {
            int na = ins->args.n;
            fprintf(out, "    { CpDevVal _ca[%d]; ", na > 0 ? na : 1);
            for (int j = 0; j < na; j++) fprintf(out, "_ca[%d] = v[%d]; ", j, ins->args.data[j]);
            if (na == 0) fputs("(void)_ca; ", out);
            if (uses_rel) {
                fprintf(out, "int _rc = cprime_dev_fn_%d(rt, pbuf, stats, &v[%d], _ca, fbits, record_out, tid); if (_rc != 0) return _rc; }\n",
                        ins->x, ins->dest);
            } else {
                fprintf(out, "int _rc = cprime_dev_fn_%d(hist, n_nodes, ev_clk, pbuf, stats, &v[%d], _ca, fbits, record_out, tid); if (_rc != 0) return _rc; }\n",
                        ins->x, ins->dest);
            }
            break;
        }
        case PRINT:
            if (uses_rel) {
                if (f->values.data[ins->x] == BOOL) {
                    fprintf(out, "    if (record_out) { if (rt->dyn_pbuf) { if (rt->dyn_pbuf_n < rt->dyn_pbuf_cap) rt->dyn_pbuf[rt->dyn_pbuf_n++] = {1, v[%d].b, cp_i256_zero(), cp_i256_from_i64(1)}; } else { int _pi = atomicAdd(&pbuf->n, 1); if (_pi < 256) pbuf->items[_pi] = {1, v[%d].b, cp_i256_zero(), cp_i256_from_i64(1)}; } }\n", ins->x, ins->x);
                } else {
                    fprintf(out, "    if (record_out) { if (rt->dyn_pbuf) { if (rt->dyn_pbuf_n < rt->dyn_pbuf_cap) rt->dyn_pbuf[rt->dyn_pbuf_n++] = {0, 0, v[%d].r.num, v[%d].r.den}; } else { int _pi = atomicAdd(&pbuf->n, 1); if (_pi < 256) pbuf->items[_pi] = {0, 0, v[%d].r.num, v[%d].r.den}; } }\n", ins->x, ins->x, ins->x, ins->x);
                }
            } else {
                if (f->values.data[ins->x] == BOOL) {
                    fprintf(out, "    if (record_out) { int _pi = atomicAdd(&pbuf->n, 1); if (_pi < 256) pbuf->items[_pi] = {1, v[%d].b, cp_i256_zero(), cp_i256_from_i64(1)}; }\n", ins->x);
                } else {
                    fprintf(out, "    if (record_out) { int _pi = atomicAdd(&pbuf->n, 1); if (_pi < 256) pbuf->items[_pi] = {0, 0, v[%d].r.num, v[%d].r.den}; }\n", ins->x, ins->x);
                }
            }
            break;
        case RETURN_VALUE:
            fprintf(out, "    if (ret_out) ret_out[%d] = v[%d];\n", ins->y, ins->x);
            break;
        case EXIT_STATUS:
            break;
        case FINISH:
            fputs("    return 0;\n", out);
            break;
        }
    }
    fputs("    return 0;\n}\n\n", out);
}

void write_cuda(FILE *out, const Program *p) {
    int uses_table_io = program_uses_table_io(p);
    int uses_rel = (p->relspaces.n > 0 || uses_table_io) ? 1 : 0;

    // Canonical provenance header (Gate 4E-A, G10-01)
    fputs("// CPRIME-CUDA-PROVENANCE-2.0.0\n", out);
    fputs("// canonical_cprime_bound = true\n", out);
    fputs("// ir_format = cprime-relational-ir-2.0.0\n", out);
    int shared_rel = (p->relspaces.n > 0 && p->cuda_shared_relspace) ? 1 : 0;
    fprintf(out, "// uses_relspace = %s\n", (p->relspaces.n > 0) ? "true" : "false");
    fprintf(out, "// uses_table_io = %s\n", uses_table_io ? "true" : "false");
    fprintf(out, "// shared_relspace = %s\n", shared_rel ? "true" : "false");
    fprintf(out, "// opt_share = %s\n", p->opt_share ? "true" : "false");
    fprintf(out, "// opt_ws_factor = %s\n", p->opt_ws_factor ? "true" : "false");
    fprintf(out, "// cuda_footprint_lock = %s\n", p->cuda_footprint_lock ? "true" : "false");
    fprintf(out, "// cuda_adaptive = %s\n", p->cuda_adaptive ? "true" : "false");
    fprintf(out, "// ir_immediates = %s\n", p->ir_immediates ? "true" : "false");
    fprintf(out, "// fraction_bits = %lu\n", p->fraction_bits);
    fputs("// cpu_fallbacks_allowed = 0\n\n", out);

    fputs("#include \"runtime/cuda/cprime_device_adaptive.cuh\"\n", out);
    fputs("#include <cstdio>\n#include <cstdlib>\n#include <cstring>\n#include <vector>\n#include <cuda_runtime.h>\n\n", out);

    // Forward declarations for arbitrary call graphs
    for (int i = 0; i < p->n; i++) emit_gpu_fn_proto(out, i, uses_rel);
    fputs("\n", out);

    // Emit all functions
    for (int i = p->n - 1; i >= 0; i--) emit_gpu_fn(out, i, &p->data[i], p, uses_rel);

    if (uses_rel && shared_rel) {
        fputs("__global__ void cprime_gpu_kernel(CpDevRelRuntime *rt_shared, CpPrintBuf *pbuf, CpDevStats *stats_arr, int *rc_arr, uint32_t fbits, int n_threads) {\n"
              "    int tid = blockIdx.x * blockDim.x + threadIdx.x;\n"
              "    if (tid >= n_threads) return;\n"
              "    CpDevStats st = {0, 0, 0, 0};\n"
              "    CpDevVal ret = {};\n"
              "    int rc = cprime_dev_fn_0(rt_shared, pbuf, &st, &ret, nullptr, fbits, 1, tid);\n"
              "    stats_arr[tid] = st;\n"
              "    if (rc != 0) atomicExch(rc_arr, rc);\n"
              "}\n\n", out);
    } else if (uses_rel && uses_table_io) {
        fputs("__global__ void cprime_gpu_kernel(CpDevRelRuntime *rt_arr, CpPrintBuf *pbuf, CpDevStats *stats_arr, int *rc_arr, uint32_t fbits, int n_threads) {\n"
              "    int tid = blockIdx.x * blockDim.x + threadIdx.x;\n"
              "    if (tid >= n_threads) return;\n"
              "    CpDevStats st = {0, 0, 0, 0};\n"
              "    CpDevVal ret = {};\n"
              "    int rc = cprime_dev_fn_0(&rt_arr[tid], pbuf, &st, &ret, nullptr, fbits, 1, tid);\n"
              "    stats_arr[tid] = st;\n"
              "    rc_arr[tid] = rc;\n"
              "}\n\n", out);
    } else if (uses_rel) {
        fputs("__global__ void cprime_gpu_kernel(CpDevRelRuntime *rt_arr, CpPrintBuf *pbuf, CpDevStats *stats_arr, int *rc_arr, uint32_t fbits, int n_threads) {\n"
              "    int tid = blockIdx.x * blockDim.x + threadIdx.x;\n"
              "    if (tid >= n_threads) return;\n"
              "    CpDevStats st = {0, 0, 0, 0};\n"
              "    CpDevVal ret = {};\n"
              "    int rc = cprime_dev_fn_0(&rt_arr[tid], pbuf, &st, &ret, nullptr, fbits, tid == 0 ? 1 : 0, tid);\n"
              "    stats_arr[tid] = st;\n"
              "    if (tid == 0) *rc_arr = rc;\n"
              "}\n\n", out);
    } else {
        fputs("__global__ void cprime_gpu_kernel(CpPrintBuf *pbuf, CpDevStats *stats_arr, int *rc_arr, uint32_t fbits, int n_threads) {\n"
              "    int tid = blockIdx.x * blockDim.x + threadIdx.x;\n"
              "    if (tid >= n_threads) return;\n"
              "    CpDevNode hist[256];\n"
              "    uint32_t n_nodes = 0, ev_clk = 0;\n"
              "    CpDevStats st = {0, 0, 0, 0};\n"
              "    CpDevVal ret = {};\n"
              "    int rc = cprime_dev_fn_0(hist, &n_nodes, &ev_clk, pbuf, &st, &ret, nullptr, fbits, tid == 0 ? 1 : 0, tid);\n"
              "    stats_arr[tid] = st;\n"
              "    if (tid == 0) *rc_arr = rc;\n"
              "}\n\n", out);
    }

    fputs("static void print_i256_dec(const CpInt256 &v) {\n"
          "    if (v.neg && !cp_i256_is_zero(v)) putchar('-');\n"
          "    if (v.lo[1] == 0 && v.lo[2] == 0 && v.lo[3] == 0) { printf(\"%llu\", (unsigned long long)v.lo[0]); return; }\n"
          "    uint64_t tmp[4] = {v.lo[0], v.lo[1], v.lo[2], v.lo[3]};\n"
          "    char digits[128]; int nd = 0;\n"
          "    while ((tmp[0] | tmp[1] | tmp[2] | tmp[3]) != 0ULL) {\n"
          "        unsigned __int128 rem = 0;\n"
          "        for (int i = 3; i >= 0; --i) {\n"
          "            unsigned __int128 cur = (rem << 64) | tmp[i];\n"
          "            tmp[i] = (uint64_t)(cur / 10ULL);\n"
          "            rem = cur % 10ULL;\n"
          "        }\n"
          "        digits[nd++] = (char)('0' + (int)rem);\n"
          "    }\n"
          "    for (int i = nd - 1; i >= 0; --i) putchar(digits[i]);\n"
          "}\n\n", out);

    fputs("int main(int argc, char **argv) {\n", out);
    if (uses_table_io) {
        fprintf(out,
          "    if (argc > 1 && !strcmp(argv[1], \"--batch-stdin\")) {\n"
          "        std::vector<std::vector<int64_t>> jobs;\n"
          "        char *line = nullptr; size_t cap = 0; ssize_t len = 0;\n"
          "        while ((len = getline(&line, &cap, stdin)) != -1) {\n"
          "            std::vector<int64_t> row;\n"
          "            char *p = line;\n"
          "            while (*p) {\n"
          "                while (*p == ' ' || *p == '\\t' || *p == '\\n' || *p == '\\r') ++p;\n"
          "                if (!*p) break;\n"
          "                char *end = nullptr; long long v = strtoll(p, &end, 10);\n"
          "                if (end == p) break;\n"
          "                row.push_back((int64_t)v); p = end;\n"
          "            }\n"
          "            if (!row.empty()) jobs.push_back(std::move(row));\n"
          "        }\n"
          "        free(line);\n"
          "        const int WAVE = 32, CELL_CAP = 8192, OUT_CAP = 131072, IN_CAP = 2048;\n"
          "        CpDevRelRuntime *d_rt = nullptr; CpDevCell *d_cells = nullptr;\n"
          "        CpPrintItem *d_out = nullptr; int64_t *d_in = nullptr;\n"
          "        CpDevStats *d_stats = nullptr; int *d_rc = nullptr; CpPrintBuf *d_pbuf = nullptr;\n"
          "        cudaMalloc(&d_rt, WAVE * sizeof(CpDevRelRuntime));\n"
          "        cudaMalloc(&d_cells, (size_t)WAVE * CELL_CAP * sizeof(CpDevCell));\n"
          "        cudaMalloc(&d_out, (size_t)WAVE * OUT_CAP * sizeof(CpPrintItem));\n"
          "        cudaMalloc(&d_in, (size_t)WAVE * IN_CAP * sizeof(int64_t));\n"
          "        cudaMalloc(&d_stats, WAVE * sizeof(CpDevStats));\n"
          "        cudaMalloc(&d_rc, WAVE * sizeof(int));\n"
          "        cudaMalloc(&d_pbuf, sizeof(CpPrintBuf));\n"
          "        std::vector<CpPrintItem> h_out(OUT_CAP);\n"
          "        std::vector<CpDevRelRuntime> h_rt(WAVE);\n"
          "        std::vector<CpDevStats> h_stats(WAVE);\n"
          "        std::vector<int> h_rc(WAVE);\n"
          "        double total_kernel_ms = 0.0; uint64_t total_arith = 0, total_fallbacks = 0;\n"
          "        cudaEvent_t ev0, ev1; cudaEventCreate(&ev0); cudaEventCreate(&ev1);\n"
          "        for (size_t base = 0; base < jobs.size(); base += WAVE) {\n"
          "            int batch = (int)((base + WAVE <= jobs.size()) ? WAVE : (jobs.size() - base));\n"
          "            cudaMemset(d_cells, 0, (size_t)batch * CELL_CAP * sizeof(CpDevCell));\n"
          "            for (int i = 0; i < batch; ++i) {\n"
          "                memset(&h_rt[i], 0, sizeof(CpDevRelRuntime));\n"
          "                int n_in = (int)jobs[base + i].size();\n"
          "                cudaMemcpy(d_in + (size_t)i * IN_CAP, jobs[base + i].data(), (size_t)n_in * sizeof(int64_t), cudaMemcpyHostToDevice);\n"
          "                h_rt[i].in_buf = d_in + (size_t)i * IN_CAP; h_rt[i].in_len = n_in;\n"
          "                h_rt[i].cells = d_cells + (size_t)i * CELL_CAP; h_rt[i].cell_cap = CELL_CAP;\n"
          "                h_rt[i].dyn_pbuf = d_out + (size_t)i * OUT_CAP; h_rt[i].dyn_pbuf_cap = OUT_CAP;\n"
          "            }\n"
          "            cudaMemcpy(d_rt, h_rt.data(), (size_t)batch * sizeof(CpDevRelRuntime), cudaMemcpyHostToDevice);\n"
          "            cudaEventRecord(ev0);\n"
          "            cprime_gpu_kernel<<<batch, 1>>>(d_rt, d_pbuf, d_stats, d_rc, %luU, batch);\n"
          "            cudaEventRecord(ev1); cudaEventSynchronize(ev1);\n"
          "            float kms = 0.0f; cudaEventElapsedTime(&kms, ev0, ev1); total_kernel_ms += kms;\n"
          "            cudaMemcpy(h_rt.data(), d_rt, (size_t)batch * sizeof(CpDevRelRuntime), cudaMemcpyDeviceToHost);\n"
          "            cudaMemcpy(h_stats.data(), d_stats, (size_t)batch * sizeof(CpDevStats), cudaMemcpyDeviceToHost);\n"
          "            cudaMemcpy(h_rc.data(), d_rc, (size_t)batch * sizeof(int), cudaMemcpyDeviceToHost);\n"
          "            for (int i = 0; i < batch; ++i) {\n"
          "                if (h_rc[i] != 0) { fprintf(stderr, \"GPU_JOB_TRAP job=%%zu rc=%%d\\n\", base + i, h_rc[i]); return 2; }\n"
          "                total_arith += h_stats[i].phys_arith_ops; total_fallbacks += h_stats[i].cpu_fallbacks;\n"
          "                int n_out = h_rt[i].dyn_pbuf_n;\n"
          "                if (n_out > 0) cudaMemcpy(h_out.data(), d_out + (size_t)i * OUT_CAP, (size_t)n_out * sizeof(CpPrintItem), cudaMemcpyDeviceToHost);\n"
          "                for (int k = 0; k < n_out; ++k) {\n"
          "                    if (h_out[k].is_bool) puts(h_out[k].bval ? \"true\" : \"false\");\n"
          "                    else {\n"
          "                        print_i256_dec(h_out[k].num);\n"
          "                        if (!(h_out[k].den.neg == 0 && h_out[k].den.lo[0] == 1 && (h_out[k].den.lo[1] | h_out[k].den.lo[2] | h_out[k].den.lo[3]) == 0)) {\n"
          "                            putchar('/'); print_i256_dec(h_out[k].den);\n"
          "                        }\n"
          "                        putchar('\\n');\n"
          "                    }\n"
          "                }\n"
          "            }\n"
          "        }\n"
          "        fprintf(stderr, \"GPU_BATCH_STATS jobs=%%zu total_kernel_ms=%%.2f arith_ops=%%llu cpu_fallbacks=%%llu\\n\", jobs.size(), total_kernel_ms, (unsigned long long)total_arith, (unsigned long long)total_fallbacks);\n"
          "        cudaFree(d_rt); cudaFree(d_cells); cudaFree(d_out); cudaFree(d_in); cudaFree(d_stats); cudaFree(d_rc); cudaFree(d_pbuf);\n"
          "        return 0;\n"
          "    }\n", p->fraction_bits);
    }
    fprintf(out,
          "    int n_threads = (argc > 1) ? atoi(argv[1]) : 1;\n"
          "    if (n_threads < 1) n_threads = 1;\n"
          "    int blk_override = (argc > 2) ? atoi(argv[2]) : 0;\n"
          "    int n_rounds = (argc > 3) ? atoi(argv[3]) : 1;\n"
          "    if (n_rounds < 1) n_rounds = 1;\n"
          "    uint32_t hub_min_inc = (argc > 4 && atoi(argv[4]) > 0) ? (uint32_t)atoi(argv[4]) : 16U;\n"
          "    const char *env_hub = getenv(\"CPRIME_ADAPTIVE_HUB_MIN_INC\");\n"
          "    if (env_hub && atoi(env_hub) > 0) hub_min_inc = (uint32_t)atoi(env_hub);\n"
          "    (void)n_rounds; (void)hub_min_inc;\n"
          "    CpPrintBuf *d_pbuf = nullptr, h_pbuf = {};\n"
          "    CpDevStats *d_stats = nullptr;\n"
          "    int *d_rc = nullptr, h_rc = 0;\n"
          "    cudaMalloc(&d_pbuf, sizeof(CpPrintBuf));\n"
          "    cudaMemset(d_pbuf, 0, sizeof(CpPrintBuf));\n"
          "    cudaMalloc(&d_stats, (size_t)n_threads * sizeof(CpDevStats));\n"
          "    cudaMalloc(&d_rc, sizeof(int));\n"
          "    cudaMemset(d_rc, 0, sizeof(int));\n");
    if (uses_rel && shared_rel) {
        fputs("    CpDevRelRuntime *d_rt = nullptr;\n"
              "    cudaMalloc(&d_rt, sizeof(CpDevRelRuntime));\n"
              "    cudaMemset(d_rt, 0, sizeof(CpDevRelRuntime));\n"
              "    int _sm = 1, _lo = -1, _fm = 1; cudaMemcpy(&d_rt->shared_mode, &_sm, sizeof(int), cudaMemcpyHostToDevice);\n"
              "    cudaMemcpy(&d_rt->lock_owner, &_lo, sizeof(int), cudaMemcpyHostToDevice);\n"
              "    cudaMemcpy(&d_rt->footprint_mode, &_fm, sizeof(int), cudaMemcpyHostToDevice);\n", out);
    } else if (uses_rel) {
        fputs("    CpDevRelRuntime *d_rt = nullptr;\n"
              "    cudaMalloc(&d_rt, (size_t)n_threads * sizeof(CpDevRelRuntime));\n"
              "    cudaMemset(d_rt, 0, (size_t)n_threads * sizeof(CpDevRelRuntime));\n", out);
    }
    fprintf(out,
          "    int blk = (blk_override > 0) ? blk_override : ((n_threads < 256) ? n_threads : 256);\n"
          "    int grd = (n_threads + blk - 1) / blk;\n"
          "    cudaEvent_t ev0, ev1; cudaEventCreate(&ev0); cudaEventCreate(&ev1);\n"
          "    float kernel_ms = 0.0f;\n");
    if (uses_rel && shared_rel && p->cuda_adaptive) {
        fprintf(out,
          "    CpAdaptiveState _adp; _adp.init(hub_min_inc);\n"
          "    uint32_t _h_inc[256] = {};\n"
          "    for (int _rnd = 0; _rnd < n_rounds; ++_rnd) {\n"
          "        cudaMemcpy(&d_rt->round_id, &_rnd, sizeof(int), cudaMemcpyHostToDevice);\n"
          "        cudaMemcpy(&d_rt->footprint_mode, &_adp.cur_strat, sizeof(int), cudaMemcpyHostToDevice);\n"
          "        cudaMemcpy(d_rt->key_domain, _adp.key_domain, 256 * sizeof(uint8_t), cudaMemcpyHostToDevice);\n"
          "        cudaMemset(d_rt->key_incidence, 0, 256 * sizeof(uint32_t));\n"
          "        cudaEventRecord(ev0);\n"
          "        cprime_gpu_kernel<<<grd, blk>>>(d_rt, d_pbuf, d_stats, d_rc, %luU, n_threads);\n"
          "        cudaEventRecord(ev1);\n"
          "        cudaEventSynchronize(ev1);\n"
          "        float _rms = 0.0f; cudaEventElapsedTime(&_rms, ev0, ev1);\n"
          "        kernel_ms += _rms;\n"
          "        cudaMemcpy(_h_inc, d_rt->key_incidence, 256 * sizeof(uint32_t), cudaMemcpyDeviceToHost);\n"
          "        _adp.classify_and_select(_h_inc, (int64_t)(_rms * 1000000.0f));\n"
          "    }\n"
          "    uint32_t _g_lks = 0, _f_lks = 0, _h_lks = 0;\n"
          "    cudaMemcpy(&_g_lks, &d_rt->adaptive_global_locks, sizeof(uint32_t), cudaMemcpyDeviceToHost);\n"
          "    cudaMemcpy(&_f_lks, &d_rt->adaptive_fp_locks, sizeof(uint32_t), cudaMemcpyDeviceToHost);\n"
          "    cudaMemcpy(&_h_lks, &d_rt->adaptive_hub_locks, sizeof(uint32_t), cudaMemcpyDeviceToHost);\n",
          p->fraction_bits);
    } else if (uses_rel) {
        fprintf(out,
          "    for (int _rnd = 0; _rnd < n_rounds; ++_rnd) {\n"
          "        if (%d) cudaMemcpy(&d_rt->round_id, &_rnd, sizeof(int), cudaMemcpyHostToDevice);\n"
          "        cudaEventRecord(ev0);\n"
          "        cprime_gpu_kernel<<<grd, blk>>>(d_rt, d_pbuf, d_stats, d_rc, %luU, n_threads);\n"
          "        cudaEventRecord(ev1);\n"
          "        cudaEventSynchronize(ev1);\n"
          "        float _rms = 0.0f; cudaEventElapsedTime(&_rms, ev0, ev1); kernel_ms += _rms;\n"
          "    }\n",
          shared_rel ? 1 : 0, p->fraction_bits);
    } else {
        fprintf(out,
          "    cudaEventRecord(ev0);\n"
          "    cprime_gpu_kernel<<<grd, blk>>>(d_pbuf, d_stats, d_rc, %luU, n_threads);\n"
          "    cudaEventRecord(ev1);\n"
          "    cudaEventSynchronize(ev1);\n"
          "    cudaEventElapsedTime(&kernel_ms, ev0, ev1);\n",
          p->fraction_bits);
    }
    fputs("    cudaMemcpy(&h_pbuf, d_pbuf, sizeof(CpPrintBuf), cudaMemcpyDeviceToHost);\n"
          "    cudaMemcpy(&h_rc, d_rc, sizeof(int), cudaMemcpyDeviceToHost);\n"
          "    CpDevStats h_st0 = {};\n"
          "    cudaMemcpy(&h_st0, d_stats, sizeof(CpDevStats), cudaMemcpyDeviceToHost);\n", out);
    if (uses_rel) fputs("    cudaFree(d_rt);\n", out);
    fputs("    cudaFree(d_pbuf); cudaFree(d_stats); cudaFree(d_rc);\n"
          "    if (h_rc != 0) { fprintf(stderr, \"GPU_TRAP code=%d\\n\", h_rc); return 2; }\n"
          "    for (int i = 0; i < h_pbuf.n; ++i) {\n"
          "        if (h_pbuf.items[i].is_bool) puts(h_pbuf.items[i].bval ? \"true\" : \"false\");\n"
          "        else {\n"
          "            print_i256_dec(h_pbuf.items[i].num);\n"
          "            if (!(h_pbuf.items[i].den.neg == 0 && h_pbuf.items[i].den.lo[0] == 1 && "
          "(h_pbuf.items[i].den.lo[1] | h_pbuf.items[i].den.lo[2] | h_pbuf.items[i].den.lo[3]) == 0)) {\n"
          "                putchar('/'); print_i256_dec(h_pbuf.items[i].den);\n"
          "            }\n"
          "            putchar('\\n');\n"
          "        }\n"
          "    }\n"
          "    fprintf(stderr, \"GPU_STATS threads=%d kernel_us=%d arith_ops=%llu elided_ops=%llu events=%llu cpu_fallbacks=%llu\\n\",\n"
          "            n_threads, (int)(kernel_ms * 1000.0f), (unsigned long long)h_st0.phys_arith_ops,\n"
          "            (unsigned long long)h_st0.phys_elided_ops, (unsigned long long)h_st0.realization_events,\n"
          "            (unsigned long long)h_st0.cpu_fallbacks);\n", out);
    if (uses_rel && shared_rel && p->cuda_adaptive) {
        fputs("    fprintf(stderr, \"ADAPTIVE_STATS rounds=%d strat=%d switches=%u reclass=%u hub_sites=%u global_locks=%u fp_locks=%u hub_locks=%u\\n\",\n"
              "            n_rounds, _adp.cur_strat, _adp.switches, _adp.reclassifications, _adp.hub_sites_detected,\n"
              "            _g_lks, _f_lks, _h_lks);\n", out);
    }
    fputs("    return 0;\n}\n", out);
}
