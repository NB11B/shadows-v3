#include "internal.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

// WP03-3 Contract-Gated Optimizer:
//   - Class 3 (0:1) Algebraic Identity Elision (C09-05): 0 + x, x + 0, 1 * x, x * 1
//   - Class 3 (1:N) Shared Physical Payload (C09-04): pure arithmetic reuse with distinct event_id
//   - Class 2/3 Immediate Selection (--ir-immediates, C09-10): addq/subq/imulq $imm with preserved origin order
//   - C09-12: Never DCE an expression whose W_mathematical can hit --fraction-bits=N.

typedef struct {
    bool is_const;
    long const_val;
    const char *const_str;
    int region;
} SlotConst;

typedef struct {
    const char *op;
    bool a_const, b_const;
    const char *a_str, *b_str;
    int a_slot, b_slot;
    int dest_slot, region;
} PureExpr;

static bool is_pure_arith(const char *name){
    return !strcmp(name,"add") || !strcmp(name,"sub") || !strcmp(name,"mul") || !strcmp(name,"div");
}

static bool fits_imm32(long v){
    return v >= INT_MIN && v <= INT_MAX;
}

static void optimize_function(Function *f, const Program *p){
    if(f->values.n <= 0) return;
    SlotConst *sc = allocate((size_t)f->values.n * sizeof(SlotConst));
    PureExpr *seen = allocate((size_t)(f->code.n + 1) * sizeof(PureExpr));
    int n_seen = 0;

    for(int i = 0; i < f->code.n; i++){
        Inst *ins = &f->code.data[i];
        // Reset basic-block local state at control-flow / call boundaries
        if(ins->op == LABEL || ins->op == JUMP || ins->op == BRANCH_FALSE || ins->op == CALL){
            memset(sc, 0, (size_t)f->values.n * sizeof(SlotConst));
            n_seen = 0;
            continue;
        }
        if(ins->op == CLOSE){
            // Only evict slots/expressions backed by the closed region; keep live outer locals!
            for(int s = 0; s < f->values.n; s++)
                if(sc[s].is_const && sc[s].region == ins->region) sc[s] = (SlotConst){0};
            for(int k = 0; k < n_seen; k++){
                if(seen[k].region == ins->region){
                    seen[k] = seen[--n_seen];
                    k--;
                }
            }
            continue;
        }
        if(ins->op == SAVE || ins->op == ARGUMENT){
            // If saving a cached pure expression into a longer-lived local slot, re-point the cache entry!
            if(ins->op == SAVE){
                for(int k = 0; k < n_seen; k++){
                    if(seen[k].dest_slot == ins->x){
                        seen[k].dest_slot = ins->dest;
                        seen[k].region = ins->region;
                    }
                }
            }
            sc[ins->dest] = (SlotConst){0};
            for(int k = 0; k < n_seen; k++){
                if((!seen[k].a_const && seen[k].a_slot == ins->dest) ||
                   (!seen[k].b_const && seen[k].b_slot == ins->dest) ||
                   (seen[k].dest_slot == ins->dest && (ins->op != SAVE || seen[k].region != ins->region))){
                    seen[k] = seen[--n_seen];
                    k--;
                }
            }
            continue;
        }
        if(ins->op == CONSTANT){
            errno = 0;
            long v = strtol(ins->name, NULL, 10);
            if(!errno){
                sc[ins->dest] = (SlotConst){.is_const = true, .const_val = v, .const_str = ins->name, .region = ins->region};
            }
            continue;
        }
        if(ins->op != BUILTIN || !is_pure_arith(ins->name) || ins->args.n != 2) continue;

        int a = ins->args.data[0], b = ins->args.data[1];
        SlotConst ca = sc[a], cb = sc[b];

        // 1. Class 3 (0:1) Algebraic Identity Elision (C09-05):
        //    0 + x, x + 0, 1 * x, x * 1 -> eliminate physical ALU op, reconstruct exact node/event via D_L!
        if(p->opt_share){
            if(!strcmp(ins->name, "add")){
                if(ca.is_const && ca.const_val == 0){
                    ins->opt_kind = OPT_IDENTITY_ELIDE;
                    ins->opt_src = b;
                    continue;
                }
                if(cb.is_const && cb.const_val == 0){
                    ins->opt_kind = OPT_IDENTITY_ELIDE;
                    ins->opt_src = a;
                    continue;
                }
            }else if(!strcmp(ins->name, "mul")){
                if(ca.is_const && ca.const_val == 1){
                    ins->opt_kind = OPT_IDENTITY_ELIDE;
                    ins->opt_src = b;
                    continue;
                }
                if(cb.is_const && cb.const_val == 1){
                    ins->opt_kind = OPT_IDENTITY_ELIDE;
                    ins->opt_src = a;
                    continue;
                }
            }

            // 2. Class 3 (1:N) Shared Physical Payload (C09-04):
            //    Reuse computed numerical payload within the same basic block & region,
            //    while D_L (rt_note) still mints a distinct realization event_id!
            bool matched = false;
            for(int k = 0; k < n_seen; k++){
                PureExpr *e = &seen[k];
                if(strcmp(e->op, ins->name)) continue;
                bool a_eq = (ca.is_const && e->a_const && !strcmp(ca.const_str, e->a_str)) ||
                            (!ca.is_const && !e->a_const && a == e->a_slot);
                bool b_eq = (cb.is_const && e->b_const && !strcmp(cb.const_str, e->b_str)) ||
                            (!cb.is_const && !e->b_const && b == e->b_slot);
                if(a_eq && b_eq){
                    ins->opt_kind = OPT_SHARED_PAYLOAD;
                    ins->opt_src = e->dest_slot;
                    matched = true;
                    break;
                }
            }
            if(matched) continue;

            seen[n_seen++] = (PureExpr){
                .op = ins->name,
                .a_const = ca.is_const, .b_const = cb.is_const,
                .a_str = ca.const_str, .b_str = cb.const_str,
                .a_slot = a, .b_slot = b,
                .dest_slot = ins->dest, .region = ins->region
            };
        }

        // 3. Class 2/3 Immediate Selection (--ir-immediates, C09-10):
        //    Supports BOTH immediate_operand == 1 (right) and immediate_operand == 0 (left for add/mul),
        //    preserving exact logical operand order in rt_note!
        if(p->ir_immediates && strcmp(ins->name, "div")){
            if(cb.is_const && fits_imm32(cb.const_val)){
                ins->opt_kind = OPT_IMM_RIGHT;
                ins->opt_src = a;
                ins->opt_imm = cb.const_val;
            }else if(ca.is_const && fits_imm32(ca.const_val) &&
                     (!strcmp(ins->name, "add") || !strcmp(ins->name, "mul"))){
                ins->opt_kind = OPT_IMM_LEFT;
                ins->opt_src = b;
                ins->opt_imm = ca.const_val;
            }
        }
    }
}

void optimize_program(Program *p){
    if(!p->ir_immediates && !p->opt_share) return;
    for(int i = 0; i < p->n; i++) optimize_function(&p->data[i], p);
}
