#ifndef CPR_INTERNAL_H
#define CPR_INTERNAL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef enum { INVALID, RATIO, BOOL, MEASURE } Type;

// Observation & preservation contract lattice (S07-10, S07-11, C09-07..09)
enum {
    OBS_VALUE = 1u,
    OBS_REP   = 2u,
    OBS_CONST = 4u,
    OBS_EVENT = 8u,
    OBS_RES   = 16u,
    OBS_ALL   = 31u
};

// High-level canonical semantic types (WP03-1)
#define CPR_MAX_BASE_UNITS 16
#define CPR_MAX_FIELDS     32
#define CPR_MAX_VARIANTS   32

typedef enum {
    TK_VOID = 0,
    TK_RATIO,
    TK_BOOL,
    TK_MEASURE,
    TK_CONSTRUCTION_ID,
    TK_REALIZATION_ID,
    TK_OPAQUE,
    TK_QUANTITY,
    TK_STRUCT,
    TK_ENUM
} TypeKind;

enum {
    TID_VOID = 0,
    TID_RATIO = 1,
    TID_BOOL = 2,
    TID_MEASURE = 3,
    TID_CONSTRUCTION_ID = 4,
    TID_REALIZATION_ID = 5
};

typedef struct {
    int exp[CPR_MAX_BASE_UNITS];
    int64_t scale_num;
    int64_t scale_den;
} UnitSpec;

typedef struct {
    char *name;
    UnitSpec spec;
} UnitDef;

typedef struct {
    char *name;
    int type_id;
    int slot_offset;
    int n_slots;
} StructField;

typedef struct {
    char *name;
    bool has_payload;
    int payload_tid;
    int slot_offset;
    int n_slots;
} EnumVariant;

typedef struct {
    TypeKind kind;
    char *name;
    int n_slots;
    Type *leaf_types;     // length n_slots, each RATIO/BOOL/MEASURE
    // TK_OPAQUE:
    int owner_module;
    int underlying_tid;
    // TK_QUANTITY:
    int base_tid;         // TID_RATIO or TID_MEASURE
    UnitSpec unit;
    // TK_STRUCT:
    int n_fields;
    StructField *fields;
    // TK_ENUM:
    int n_variants;
    EnumVariant *variants;
} SemType;

typedef struct { SemType *data; int n, cap; } SemTypes;
typedef struct { UnitDef *data; int n, cap; int base_count; } UnitTable;
typedef struct {
    char *name;
    int space_id;
} RelSpaceDef;
typedef struct { RelSpaceDef *data; int n, cap; } RelSpaces;

enum {
    RULE_DEP_SITE_BALANCE = 1u,
    RULE_DEP_FOREIGN_HOLD = 2u
};

typedef struct { char *text; unsigned line, column; } Token;
typedef struct { Token *data; int n, cap; } Tokens;
typedef struct { int *data; int n, cap; } Ints;
typedef struct { Type *data; int n, cap; } Types;
typedef struct { char *name; Type type; } Param;
typedef struct { Param *data; int n, cap; } Params;
typedef struct { char *name; int type_id; int base_param; int n_slots; } SemParam;
typedef struct { SemParam *data; int n, cap; } SemParams;

typedef enum {
    LABEL, JUMP, BRANCH_FALSE, OPEN, CLOSE, ARGUMENT, SAVE, CONSTANT,
    BOOLEAN, BUILTIN, CALL, PRINT, RETURN_VALUE, FINISH, EXIT_STATUS
} Op;
typedef enum {
    OPT_NONE = 0,
    OPT_IMM_RIGHT,
    OPT_IMM_LEFT,
    OPT_IDENTITY_ELIDE,
    OPT_SHARED_PAYLOAD
} OptKind;

typedef struct {
    Op op;
    int dest, region, x, y;
    char *name;
    Ints args;
    bool bookkeeping;
    OptKind opt_kind;
    int opt_src;
    long opt_imm;
} Inst;
typedef struct { Inst *data; int n, cap; } Code;
typedef struct {
    char *name;
    Type result;
    int result_tid;
    int result_slots;
    Type *result_leaf_types;
    int caps, start, body, end;
    Params params;
    SemParams sem_params;
    Types values;
    int regions, labels;
    Code code;
    bool module, atomic, is_rule;
    int module_id, rule_space_id, rule_guard_pos, rule_guard_end;
    unsigned rule_decl_reads, rule_decl_neg_guards;
    unsigned obs_in, pres_out, demand;
    bool obs_explicit, pres_explicit;
} Function;
typedef struct {
    Function *data;
    int n, cap, main_id;
    bool transaction, guarded, legacy, ir_immediates, opt_share, cuda_shared_relspace, opt_ws_factor, cuda_footprint_lock, cuda_adaptive;
    unsigned long fraction_bits;
    SemTypes sem_types;
    UnitTable units;
    RelSpaces relspaces;
    int module_count;
} Program;

void *allocate(size_t bytes);
void *grow(void *data, int *cap, size_t size);
#define PUSH(v,item) do { if((v).n==(v).cap) (v).data=grow((v).data,&(v).cap,sizeof *(v).data); (v).data[(v).n++]=(item); } while(0)
_Noreturn void fail(const char *format,...) __attribute__((format(printf,1,2)));
extern const char *source_name;
extern const char *const type_names[];
Program compile_module(const char *prelude,const char *source);
Program compile(const char *source);
typedef struct { const char *name; unsigned effect; bool guarded; } Transition;
const Transition *transition(const char *name);
bool raw_table_builtin(const char *name);
bool retained_only(const char *name);
void describe_language(FILE *out,const Program *p);
static inline bool status_call(const Program *p,const Function *f,const Inst *ins){
    if(!p->guarded || f->module_id==1 || ins->op!=CALL || p->data[ins->x].module_id!=1)return false;
    return transition(ins->name)->guarded;
}
void assembly(FILE *out,const Program *p,bool optimize);
void validate_native(const Program *program);
void check_contracts(Program *p);
void optimize_program(Program *p);
void language_info(FILE *out,const Program *p);
void write_ir(FILE *out,const Program *p);
void write_math_ir(FILE *out,const Program *p,bool with_phys);
void write_cuda(FILE *out,const Program *p);
#endif
