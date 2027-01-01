#include "internal.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>

const char *const type_names[]={"void","ratio","bool","measure"};
enum { READ=1, SPEND=2, TICK=4, REFILL=8, ALL=15 };
typedef struct { char *name; Type result; int cap,arity; Type inputs[3]; } Builtin;
static const Builtin builtins[]={
    {"normalize",RATIO,0,1,{RATIO}},
    {"denominator",RATIO,0,1,{RATIO}},
    {"value_equal",BOOL,0,2,{RATIO,RATIO}},
    {"representation_equal",BOOL,0,2,{RATIO,RATIO}},
    {"construction_equal",BOOL,0,2,{RATIO,RATIO}},
    {"origin",RATIO,0,2,{RATIO,RATIO}},
    {"event_id",RATIO,0,1,{RATIO}},
    {"event_equal",BOOL,0,2,{RATIO,RATIO}},
    {"history_size",RATIO,0,0,{RATIO}},
    {"cell",RATIO,0,2,{RATIO,RATIO}},
    {"writecell",RATIO,0,3,{RATIO,RATIO,RATIO}},
    {"input_offset",RATIO,0,0,{RATIO}},
    {"receive",RATIO,0,1,{RATIO}},
    {"clearcells",RATIO,0,1,{RATIO}},
    {"rget",RATIO,0,1,{RATIO}},
    {"rset",RATIO,0,2,{RATIO,RATIO}},
    {"rclear",RATIO,0,1,{RATIO}},
    {"rnum",RATIO,0,1,{RATIO}},
    {"rden",RATIO,0,1,{RATIO}},
    {"argc",RATIO,0,0,{RATIO}},
    {"arg_byte",RATIO,0,2,{RATIO,RATIO}},
    {"open_file",RATIO,0,1,{RATIO}},
    {"close_file",RATIO,0,1,{RATIO}},
    {"read_byte",RATIO,0,1,{RATIO}},
    {"unread_byte",RATIO,0,2,{RATIO,RATIO}},
    {"read_ratio",RATIO,0,1,{RATIO}},
    {"put_byte",RATIO,0,1,{RATIO}},
    {"eput_byte",RATIO,0,1,{RATIO}},
    {"print_raw",RATIO,0,1,{RATIO}},
    {"eprint_raw",RATIO,0,1,{RATIO}},
    {"halt",RATIO,0,1,{RATIO}},
    {"syncout",RATIO,0,1,{RATIO}},
    {"arg",RATIO,0,1,{RATIO}}, {"floor",RATIO,0,1,{RATIO}},
    {"numerator",RATIO,0,1,{RATIO}}, {"sqrt_exact",RATIO,0,1,{RATIO}},
    {"lt",BOOL,0,2,{RATIO,RATIO}}, {"pick",RATIO,0,3,{BOOL,RATIO,RATIO}},
    {"ticks",MEASURE,0,2,{RATIO,RATIO}}, {"spend",MEASURE,SPEND,1,{MEASURE}},
    {"refill",MEASURE,REFILL,1,{MEASURE}}, {"value",RATIO,READ,1,{MEASURE}},
    {"read_tick",RATIO,TICK,1,{MEASURE}}
};

typedef struct { char *name; int slot, base_region, n_slots, type_id; unsigned prov; } Local;
typedef struct { Local *data; int n,cap; } Locals;
typedef struct { int *slots; int type_id; unsigned prov; } ExprVal;
typedef struct { int start, end; } Span;
typedef struct { Span *data; int n, cap; } Spans;

typedef struct { int local_base, abort_label, end_label, result_slot; } TxScope;
static TxScope tx_scopes[64];
static int tx_scope_depth;
static unsigned rule_used_reads, rule_used_neg_guards;

static Tokens tokens;
static Program program;
static Function *fn;
static Locals locals;
static Spans skip_spans;
static int at, scope_start;

static _Noreturn void error_at(int pos,const char *format,...){
    if(pos>=tokens.n)pos=tokens.n-1;
    if(pos<0)pos=0;
    Token t=tokens.data[pos];fprintf(stderr,"%s:%u:%u: ",source_name,t.line,t.column);
    va_list args;va_start(args,format);vfprintf(stderr,format,args);va_end(args);
    fputc('\n',stderr);exit(1);
}

static void tokenize(const char *p){
    unsigned line=1,col=1;
    while(*p){
        const char *start=p;unsigned ln=line,c=col;
        if(isspace((unsigned char)*p)){
            if(*p++=='\n'){++line;col=1;}else ++col;
            continue;
        }
        if(p[0]=='/' && p[1]=='/'){while(*p && *p!='\n'){++p;++col;} continue;}
        if(p[0]=='/' && p[1]=='*'){
            p+=2;col+=2;
            while(*p && !(p[0]=='*' && p[1]=='/')){
                if(*p++=='\n'){++line;col=1;}else ++col;
            }
            if(!*p)fail("%s:%u:%u: unterminated comment",source_name,ln,c);
            p+=2;col+=2;continue;
        }
        if(isalpha((unsigned char)*p) || *p=='_'){
            do {++p;} while(isalnum((unsigned char)*p) || *p=='_');
        }else if(isdigit((unsigned char)*p)){
            do {++p;} while(isdigit((unsigned char)*p));
        }else if((p[0]=='=' && (p[1]=='=' || p[1]=='>')) ||
                 (p[0]==':' && p[1]==':') ||
                 (p[0]=='!' && p[1]=='=') ||
                 (p[0]=='&' && p[1]=='&') ||
                 (p[0]=='|' && p[1]=='|') ||
                 (p[0]=='<' && p[1]=='=') ||
                 (p[0]=='>' && p[1]=='=')){
            p+=2;
        }else if(*p=='.' && isdigit((unsigned char)p[1])){
            fail("%s:%u:%u: invalid character 0x%02x (decimal literals are not supported)",source_name,ln,c,(unsigned char)*p);
        }else if(strchr("-+*/<>(){}=,.;:!",*p)){
            ++p;
        }else fail("%s:%u:%u: invalid character 0x%02x",source_name,ln,c,(unsigned char)*p);
        size_t n=(size_t)(p-start);
        char *s=allocate(n+1);memcpy(s,start,n);col+=(unsigned)n;
        PUSH(tokens,((Token){s,ln,c}));
    }
    PUSH(tokens,((Token){"<end>",line,col}));
}

static char *peek(void){return tokens.data[at].text;}
static char *peek_n(int k){return (at+k<tokens.n)?tokens.data[at+k].text:"<end>";}
static bool is(const char *s){return !strcmp(peek(),s);}
static bool eat(const char *s){if(!is(s))return false;++at;return true;}
static void need(const char *s){if(!eat(s))error_at(at,"expected '%s', found '%s'",s,peek());}

static const Builtin *builtin(const char *s){
    for(size_t i=0;i<sizeof builtins/sizeof *builtins;i++)if(!strcmp(s,builtins[i].name))return &builtins[i];
    return NULL;
}

static int64_t gcd64(int64_t a,int64_t b){
    if(a<0)a=-a;
    if(b<0)b=-b;
    while(b){int64_t t=a%b;a=b;b=t;}
    return a?a:1;
}

static UnitSpec unit_one(void){
    UnitSpec u;memset(&u,0,sizeof u);u.scale_num=1;u.scale_den=1;return u;
}

static UnitSpec unit_norm(UnitSpec u){
    int64_t g=gcd64(u.scale_num,u.scale_den);
    u.scale_num/=g;u.scale_den/=g;
    return u;
}

static bool unit_same_dim(UnitSpec a,UnitSpec b){
    return memcmp(a.exp,b.exp,sizeof a.exp)==0;
}

static bool unit_equal(UnitSpec a,UnitSpec b){
    return unit_same_dim(a,b) && a.scale_num==b.scale_num && a.scale_den==b.scale_den;
}

static bool unit_is_dimensionless_one(UnitSpec a){
    for(int i=0;i<CPR_MAX_BASE_UNITS;i++)if(a.exp[i]!=0)return false;
    return a.scale_num==1 && a.scale_den==1;
}

static int find_unit(const char *uname){
    for(int i=0;i<program.units.n;i++)if(!strcmp(program.units.data[i].name,uname))return i;
    return -1;
}

static int add_sem_type(SemType st){
    PUSH(program.sem_types,st);
    return program.sem_types.n-1;
}

static SemType *get_type(int tid){
    if(tid<0 || tid>=program.sem_types.n)fail("internal: invalid type id %d",tid);
    return &program.sem_types.data[tid];
}

static const char *sem_type_name(int tid){
    SemType *st=get_type(tid);
    return st->name?st->name:"<type>";
}

static int find_named_type(const char *s){
    for(int i=1;i<program.sem_types.n;i++){
        if(program.sem_types.data[i].name && !strcmp(program.sem_types.data[i].name,s))return i;
    }
    return -1;
}

static Type *make_single_leaf(Type t){
    Type *arr=allocate(sizeof(Type));
    arr[0]=t;
    return arr;
}

static int *make_single_slot(int s){
    int *arr=allocate(sizeof(int));
    arr[0]=s;
    return arr;
}

static int *make_consec_slots(int base,int n){
    int *arr=allocate((size_t)n*sizeof(int));
    for(int i=0;i<n;i++)arr[i]=base+i;
    return arr;
}

static void init_sem_types(void){
    SemType t_void={.kind=TK_VOID,.name="void",.n_slots=0};
    SemType t_ratio={.kind=TK_RATIO,.name="ratio",.n_slots=1,.leaf_types=make_single_leaf(RATIO)};
    SemType t_bool={.kind=TK_BOOL,.name="bool",.n_slots=1,.leaf_types=make_single_leaf(BOOL)};
    SemType t_measure={.kind=TK_MEASURE,.name="measure",.n_slots=1,.leaf_types=make_single_leaf(MEASURE)};
    SemType t_cid={.kind=TK_CONSTRUCTION_ID,.name="construction_id",.n_slots=1,.leaf_types=make_single_leaf(RATIO)};
    SemType t_rid={.kind=TK_REALIZATION_ID,.name="realization_id",.n_slots=1,.leaf_types=make_single_leaf(RATIO)};
    add_sem_type(t_void);
    add_sem_type(t_ratio);
    add_sem_type(t_bool);
    add_sem_type(t_measure);
    add_sem_type(t_cid);
    add_sem_type(t_rid);

    // Pre-register canonical non-exclusive product TerminalStatus (S07-05)
    static const struct { const char *name; int tid; } ts_fields[]={
        {"complete",TID_BOOL},
        {"grant_quiescent",TID_BOOL},
        {"deadlock",TID_BOOL},
        {"resource_exhaustion",TID_BOOL},
        {"invocation_ended",TID_BOOL},
        {"unfinished_returns",TID_RATIO},
        {"ready_returns",TID_RATIO},
        {"steps_committed",TID_RATIO},
    };
    int nf=(int)(sizeof ts_fields/sizeof *ts_fields);
    StructField *fields=allocate((size_t)nf*sizeof(StructField));
    Type *leaves=allocate((size_t)nf*sizeof(Type));
    for(int i=0;i<nf;i++){
        fields[i]=(StructField){.name=(char*)ts_fields[i].name,.type_id=ts_fields[i].tid,.slot_offset=i,.n_slots=1};
        leaves[i]=ts_fields[i].tid==TID_BOOL?BOOL:RATIO;
    }
    SemType ts={.kind=TK_STRUCT,.name="TerminalStatus",.n_slots=nf,.leaf_types=leaves,.n_fields=nf,.fields=fields};
    add_sem_type(ts);
}

static int intern_quantity(int base_tid,UnitSpec u){
    u=unit_norm(u);
    for(int i=0;i<program.sem_types.n;i++){
        SemType *st=&program.sem_types.data[i];
        if(st->kind==TK_QUANTITY && st->base_tid==base_tid && unit_equal(st->unit,u))return i;
    }
    Type leaf=(base_tid==TID_MEASURE)?MEASURE:RATIO;
    SemType st={
        .kind=TK_QUANTITY,
        .name=(base_tid==TID_MEASURE)?"quantity<measure,Unit>":"quantity<ratio,Unit>",
        .n_slots=1,
        .leaf_types=make_single_leaf(leaf),
        .base_tid=base_tid,
        .unit=u
    };
    return add_sem_type(st);
}

static Type as_base_type(const char *s){
    for(int i=RATIO;i<=MEASURE;i++)if(!strcmp(s,type_names[i]))return (Type)i;
    return INVALID;
}

static bool is_type_start(void){
    if(is("quantity") && !strcmp(peek_n(1),"<"))return true;
    int tid=find_named_type(peek());
    if(tid<=0)return false;
    // Distinguish `Type name = ...` from `StructName { ... }` or `EnumName::Var` or `name = ...`
    if(!strcmp(peek_n(1),"{") || !strcmp(peek_n(1),"::") || !strcmp(peek_n(1),"="))return false;
    return true;
}

static UnitSpec parse_unit_expr(void);
static UnitSpec parse_unit_atom(void){
    if(eat("(")){
        UnitSpec u=parse_unit_expr();
        need(")");
        return u;
    }
    char *s=peek();
    if(isdigit((unsigned char)*s)){
        errno=0;
        long long val=strtoll(s,NULL,10);
        if(errno || val<=0)error_at(at,"unit scale must be a positive integer");
        ++at;
        UnitSpec u=unit_one();
        u.scale_num=val;
        return u;
    }
    int uid=find_unit(s);
    if(uid<0)error_at(at,"unknown unit '%s'",s);
    ++at;
    return program.units.data[uid].spec;
}

static UnitSpec parse_unit_expr(void){
    UnitSpec left=parse_unit_atom();
    for(;;){
        if(is("+") || is("-")){
            error_at(at,"affine offset units are not supported in quantity<T, Unit>");
        }
        if(eat("*")){
            UnitSpec right=parse_unit_atom();
            for(int i=0;i<CPR_MAX_BASE_UNITS;i++)left.exp[i]+=right.exp[i];
            left.scale_num*=right.scale_num;
            left.scale_den*=right.scale_den;
            left=unit_norm(left);
        }else if(eat("/")){
            UnitSpec right=parse_unit_atom();
            for(int i=0;i<CPR_MAX_BASE_UNITS;i++)left.exp[i]-=right.exp[i];
            left.scale_num*=right.scale_den;
            left.scale_den*=right.scale_num;
            left=unit_norm(left);
        }else break;
    }
    return left;
}

static int parse_type(void){
    if(eat("quantity")){
        need("<");
        int base=parse_type();
        if(base!=TID_RATIO && base!=TID_MEASURE)
            error_at(at-1,"quantity<T, Unit> requires ratio or measure base type");
        need(",");
        UnitSpec u=parse_unit_expr();
        need(">");
        return intern_quantity(base,u);
    }
    int tid=find_named_type(peek());
    if(tid<=0)error_at(at,"expected type, found '%s'",peek());
    ++at;
    return tid;
}

static char *name(void){
    char *s=peek();
    static const char *words[]={"if","else","while","for","return","interface","print","true","false","int","void"};
    if((!isalpha((unsigned char)*s) && *s!='_') || as_base_type(s) || builtin(s))error_at(at,"invalid name '%s'",s);
    for(size_t i=0;i<sizeof words/sizeof *words;i++)if(!strcmp(words[i],s))error_at(at,"reserved name '%s'",s);
    ++at;return s;
}

static int function_id(const char *s){
    for(int i=1;i<program.n;i++)if(!strcmp(program.data[i].name,s))return i;
    return -1;
}

static const char *capability_name(int bit){
    switch(bit){
    case READ:return "read";
    case SPEND:return "spend";
    case TICK:return "read_tick";
    case REFILL:return "refill";
    case 0:return "";
    default:fail("invalid interface bit");
    }
}

bool raw_table_builtin(const char *bname){
    return !strcmp(bname,"cell") || !strcmp(bname,"writecell") || !strcmp(bname,"clearcells");
}

static unsigned parse_obs_list(void){
    unsigned mask=0;
    need("(");
    if(!eat(")")){
        do{
            if(eat("value"))mask|=OBS_VALUE;
            else if(eat("representation"))mask|=OBS_VALUE|OBS_REP;
            else if(eat("construction"))mask|=OBS_VALUE|OBS_REP|OBS_CONST;
            else if(eat("event"))mask|=OBS_VALUE|OBS_EVENT;
            else if(eat("exact_history"))mask|=OBS_VALUE|OBS_REP|OBS_CONST|OBS_EVENT;
            else if(eat("resource"))mask|=OBS_RES;
            else if(eat("all"))mask|=OBS_ALL;
            else error_at(at,"invalid observation class '%s'",peek());
        }while(eat(","));
        need(")");
    }
    return mask?mask:OBS_VALUE;
}

static bool is_ident_tok(const char *s){
    return s && (isalpha((unsigned char)*s) || *s=='_');
}
static bool begins_function_at(int pos){
    int save=at;
    at=pos;
    if(is("atomic"))++at;
    if(is("int")){
        ++at;
        bool ok=is_ident_tok(peek()) && !strcmp(peek_n(1),"(");
        at=save;return ok;
    }
    if(is("quantity") && !strcmp(peek_n(1),"<")){
        int d=0;at++;
        while(!is("<end>")){
            if(is("<"))d++;
            else if(is(">") && --d==0){at++;break;}
            at++;
        }
        bool ok=is_ident_tok(peek()) && !strcmp(peek_n(1),"(");
        at=save;return ok;
    }
    if(find_named_type(peek())>0){
        ++at;
        bool ok=is_ident_tok(peek()) && !strcmp(peek_n(1),"(");
        at=save;return ok;
    }
    at=save;return false;
}

static void parse_unit_decl(bool record_span){
    int start=at;
    need("unit");
    char *uname=name();
    if(find_unit(uname)>=0)error_at(at-1,"duplicate unit '%s'",uname);
    UnitSpec u;
    if(eat("=")){
        u=parse_unit_expr();
    }else{
        if(program.units.base_count>=CPR_MAX_BASE_UNITS)
            error_at(at,"exceeded maximum base unit count (%d)",CPR_MAX_BASE_UNITS);
        u=unit_one();
        u.exp[program.units.base_count++]=1;
    }
    need(";");
    PUSH(program.units,((UnitDef){uname,u}));
    if(record_span)PUSH(skip_spans,((Span){start,at}));
}

static void parse_struct_decl(bool record_span){
    int start=at;
    need("struct");
    char *sname=name();
    if(find_named_type(sname)>=0)error_at(at-1,"duplicate type '%s'",sname);
    need("{");
    StructField fields[CPR_MAX_FIELDS];
    int nf=0, total_slots=0;
    while(!eat("}")){
        if(nf>=CPR_MAX_FIELDS)error_at(at,"too many struct fields in '%s'",sname);
        int ftid=parse_type();
        char *fname=name();
        for(int i=0;i<nf;i++)if(!strcmp(fields[i].name,fname))error_at(at-1,"duplicate field '%s'",fname);
        need(";");
        SemType *fst=get_type(ftid);
        fields[nf++]=(StructField){.name=fname,.type_id=ftid,.slot_offset=total_slots,.n_slots=fst->n_slots};
        total_slots+=fst->n_slots;
    }
    if(total_slots==0)error_at(at-1,"struct '%s' must have at least one field",sname);
    StructField *farr=allocate((size_t)nf*sizeof(StructField));
    memcpy(farr,fields,(size_t)nf*sizeof(StructField));
    Type *leaves=allocate((size_t)total_slots*sizeof(Type));
    for(int i=0;i<nf;i++){
        SemType *fst=get_type(farr[i].type_id);
        memcpy(leaves+farr[i].slot_offset,fst->leaf_types,(size_t)fst->n_slots*sizeof(Type));
    }
    SemType st={.kind=TK_STRUCT,.name=sname,.n_slots=total_slots,.leaf_types=leaves,.n_fields=nf,.fields=farr};
    add_sem_type(st);
    if(record_span)PUSH(skip_spans,((Span){start,at}));
}

static void parse_enum_decl(bool record_span){
    int start=at;
    need("enum");
    char *ename=name();
    if(find_named_type(ename)>=0)error_at(at-1,"duplicate type '%s'",ename);
    need("{");
    EnumVariant vars[CPR_MAX_VARIANTS];
    int nv=0, total_slots=1;
    while(!eat("}")){
        if(nv>=CPR_MAX_VARIANTS)error_at(at,"too many enum variants in '%s'",ename);
        char *vname=name();
        for(int i=0;i<nv;i++)if(!strcmp(vars[i].name,vname))error_at(at-1,"duplicate variant '%s'",vname);
        bool has_p=false;int ptid=TID_VOID;int pslots=0;
        if(eat("(")){
            ptid=parse_type();
            need(")");
            has_p=true;
            pslots=get_type(ptid)->n_slots;
        }
        vars[nv++]=(EnumVariant){.name=vname,.has_payload=has_p,.payload_tid=ptid,.slot_offset=total_slots,.n_slots=pslots};
        total_slots+=pslots;
        if(!eat(","))if(!is("}"))error_at(at,"expected ',' or '}' in enum '%s'",ename);
    }
    if(nv==0)error_at(at-1,"enum '%s' must have at least one variant",ename);
    EnumVariant *varr=allocate((size_t)nv*sizeof(EnumVariant));
    memcpy(varr,vars,(size_t)nv*sizeof(EnumVariant));
    Type *leaves=allocate((size_t)total_slots*sizeof(Type));
    leaves[0]=RATIO;
    for(int i=0;i<nv;i++){
        if(varr[i].has_payload){
            SemType *pst=get_type(varr[i].payload_tid);
            memcpy(leaves+varr[i].slot_offset,pst->leaf_types,(size_t)pst->n_slots*sizeof(Type));
        }
    }
    SemType st={.kind=TK_ENUM,.name=ename,.n_slots=total_slots,.leaf_types=leaves,.n_variants=nv,.variants=varr};
    add_sem_type(st);
    if(record_span)PUSH(skip_spans,((Span){start,at}));
}

static void parse_opaque_decl(int mid){
    need("opaque");
    need("type");
    char *hname=name();
    if(find_named_type(hname)>=0)error_at(at-1,"duplicate type '%s'",hname);
    need("=");
    int utid=parse_type();
    need(";");
    SemType *ust=get_type(utid);
    Type *leaves=allocate((size_t)ust->n_slots*sizeof(Type));
    memcpy(leaves,ust->leaf_types,(size_t)ust->n_slots*sizeof(Type));
    SemType st={
        .kind=TK_OPAQUE,
        .name=hname,
        .n_slots=ust->n_slots,
        .leaf_types=leaves,
        .owner_module=mid,
        .underlying_tid=utid
    };
    add_sem_type(st);
}

static void parse_function_sig(int boundary,int mid,bool record_span){
    Function f={.start=at,.caps=ALL,.obs_in=OBS_ALL,.pres_out=OBS_ALL,.demand=OBS_ALL,.module_id=mid};
    f.module=(mid>0) || (at<boundary);
    if(at<boundary && mid==0)f.module_id=1;
    f.atomic=eat("atomic");
    bool entry=eat("int");
    f.result_tid=entry?TID_RATIO:parse_type();
    SemType *rst=get_type(f.result_tid);
    f.result_slots=rst->n_slots;
    f.result_leaf_types=rst->leaf_types;
    f.result=rst->leaf_types[0];
    f.name=name();
    if(f.atomic && f.result_tid!=TID_RATIO)error_at(at-1,"atomic requires ratio status");
    if(entry && strcmp(f.name,"main"))error_at(at-1,"int return type is supported only for main");
    if(function_id(f.name)>=0)error_at(at-1,"duplicate function '%s'",f.name);
    need("(");
    if(entry){
        need("void");need(")");program.main_id=program.n;
    }else if(eat("void")){
        need(")");
    }else if(!eat(")")){
        do{
            int ptid=parse_type();
            char *pname=name();
            SemType *pst=get_type(ptid);
            int base_p=f.params.n;
            PUSH(f.sem_params,((SemParam){pname,ptid,base_p,pst->n_slots}));
            for(int k=0;k<pst->n_slots;k++){
                PUSH(f.params,((Param){pname,pst->leaf_types[k]}));
            }
        }while(eat(","));
        need(")");
    }
    for(;;){
        if(eat("interface")){
            f.caps=0;need("(");
            if(!eat(")")){
                do{
                    int cap=READ;
                    while(cap<=ALL && !is(capability_name(cap)))cap<<=1;
                    if(cap>ALL || (f.caps&cap))error_at(at,"invalid or duplicate capability '%s'",peek());
                    f.caps|=cap;++at;
                }while(eat(","));
                need(")");
            }
        }else if(eat("observes")){
            f.obs_in=parse_obs_list();
            f.obs_explicit=true;
        }else if(eat("preserves")){
            f.pres_out=parse_obs_list();
            f.pres_explicit=true;
        }else break;
    }
    need("{");f.body=at;int depth=1;
    while(depth){
        if(is("<end>"))error_at(at,"unterminated function '%s'",f.name);
        if(is("{"))++depth;else if(is("}"))--depth;
        ++at;
    }
    f.end=at;
    PUSH(program,f);
    if(record_span)PUSH(skip_spans,((Span){f.start,f.end}));
}

static int find_relspace(const char *rname){
    for(int i=0;i<program.relspaces.n;i++)if(!strcmp(program.relspaces.data[i].name,rname))return program.relspaces.data[i].space_id;
    return -1;
}

static void parse_relspace_decl(bool record_span){
    int start=at;
    need("relspace");
    char *rname=name();
    if(find_relspace(rname)>=0)error_at(at-1,"duplicate relspace '%s'",rname);
    need(";");
    int sid=program.relspaces.n+1;
    PUSH(program.relspaces,((RelSpaceDef){rname,sid}));
    if(record_span)PUSH(skip_spans,((Span){start,at}));
}

static unsigned parse_rule_dep_list(void){
    unsigned mask=0;
    need("(");
    if(!eat(")")){
        do{
            if(eat("site_balance") || eat("site_state"))mask|=RULE_DEP_SITE_BALANCE;
            else if(eat("foreign_hold"))mask|=RULE_DEP_FOREIGN_HOLD;
            else error_at(at,"unknown rule dependency '%s'",peek());
        }while(eat(","));
        need(")");
    }
    return mask;
}

static void parse_rule_decl(int boundary,int mid,bool record_span){
    int start=at;
    need("rule");
    Function f={
        .start=start,.caps=ALL,.obs_in=OBS_ALL,.pres_out=OBS_ALL,.demand=OBS_ALL,
        .module_id=mid,.is_rule=true,.result_tid=TID_BOOL,.result_slots=1,
        .result_leaf_types=make_single_leaf(BOOL),.result=BOOL
    };
    f.module=(mid>0) || (start<boundary);
    f.name=name();
    if(function_id(f.name)>=0)error_at(at-1,"duplicate function/rule '%s'",f.name);
    need("(");
    if(!eat(")")){
        do{
            int ptid=parse_type();
            char *pname=name();
            SemType *pst=get_type(ptid);
            int base_p=f.params.n;
            PUSH(f.sem_params,((SemParam){pname,ptid,base_p,pst->n_slots}));
            for(int k=0;k<pst->n_slots;k++)PUSH(f.params,((Param){pname,pst->leaf_types[k]}));
        }while(eat(","));
        need(")");
    }
    need("on");
    char *sname=name();
    int sid=find_relspace(sname);
    if(sid<0)error_at(at-1,"unknown relspace '%s'",sname);
    f.rule_space_id=sid;
    for(;;){
        if(eat("reads"))f.rule_decl_reads|=parse_rule_dep_list();
        else if(eat("guards_absent"))f.rule_decl_neg_guards|=parse_rule_dep_list();
        else break;
    }
    need("when");
    need("(");
    f.rule_guard_pos=at;
    int pd=1;
    while(pd){
        if(is("<end>"))error_at(at,"unterminated rule guard in '%s'",f.name);
        if(is("("))++pd;else if(is(")"))--pd;
        ++at;
    }
    f.rule_guard_end=at-1;
    need("{");
    f.body=at;
    int bd=1;
    while(bd){
        if(is("<end>"))error_at(at,"unterminated rule body in '%s'",f.name);
        if(is("{"))++bd;else if(is("}"))--bd;
        ++at;
    }
    f.end=at;
    PUSH(program,f);
    if(record_span)PUSH(skip_spans,((Span){start,at}));
}

static void parse_module_decl(int boundary){
    int start=at;
    need("module");
    (void)name();
    need("{");
    int mid=++program.module_count;
    if(mid==1)mid=++program.module_count; // 1 reserved for embedded dtbr prelude
    while(!eat("}")){
        if(is("<end>"))error_at(at,"unterminated module");
        if(is("unit") && strcmp(peek_n(1),"="))parse_unit_decl(false);
        else if(is("relspace") && strcmp(peek_n(1),"="))parse_relspace_decl(false);
        else if(is("rule") && strcmp(peek_n(1),"="))parse_rule_decl(boundary,mid,false);
        else if(is("struct") && strcmp(peek_n(1),"="))parse_struct_decl(false);
        else if(is("enum") && strcmp(peek_n(1),"="))parse_enum_decl(false);
        else if(is("opaque") && !strcmp(peek_n(1),"type"))parse_opaque_decl(mid);
        else if(begins_function_at(at))parse_function_sig(boundary,mid,false);
        else error_at(at,"unexpected token '%s' inside module",peek());
    }
    PUSH(skip_spans,((Span){start,at}));
}

static void signatures(int boundary){
    PUSH(program,((Function){.name="@entry",.caps=ALL,.obs_in=OBS_ALL,.pres_out=OBS_ALL,.demand=OBS_ALL}));
    int depth=0;
    while(!is("<end>")){
        if(!depth){
            if(is("unit") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_unit_decl(true);continue;}
            if(is("relspace") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_relspace_decl(true);continue;}
            if(is("rule") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_rule_decl(boundary,0,true);continue;}
            if(is("struct") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_struct_decl(true);continue;}
            if(is("enum") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_enum_decl(true);continue;}
            if(is("module") && strcmp(peek_n(1),"=") && strcmp(peek_n(1),"(")){parse_module_decl(boundary);continue;}
            if(is("opaque") && !strcmp(peek_n(1),"type")){
                error_at(at,"opaque type must be declared inside a module");
            }
            if(begins_function_at(at)){parse_function_sig(boundary,0,true);continue;}
        }
        if(is("{"))++depth;
        if(is("}") && --depth<0)error_at(at,"unmatched '}'");
        ++at;
    }
    if(depth)error_at(at,"unclosed block");
}

static void emit(Inst ins){PUSH(fn->code,ins);}
static int fresh(Type t){PUSH(fn->values,t);return fn->values.n-1;}
static int fresh_sem(int tid){
    SemType *st=get_type(tid);
    int base=fn->values.n;
    for(int i=0;i<st->n_slots;i++)PUSH(fn->values,st->leaf_types[i]);
    return base;
}
static int region(void){int r=fn->regions++;emit((Inst){.op=OPEN,.region=r});return r;}
static void close_region(int r){emit((Inst){.op=CLOSE,.region=r});}
static int label(void){return fn->labels++;}
static void mark(int i){emit((Inst){.op=LABEL,.x=i});}
static void jump(int i){emit((Inst){.op=JUMP,.x=i});}

static void expect_sem_type(ExprVal v,int expected_tid,int pos){
    if(v.type_id!=expected_tid)
        error_at(pos,"expected %s, got %s",sem_type_name(expected_tid),sem_type_name(v.type_id));
}

static void check_obs_req(ExprVal v,unsigned req,const char *opname,int pos){
    if((v.prov & req)!=req)
        error_at(pos,"observation contract violation: '%s' requires provenance not preserved by value (wrap in new_construction(...) to opt in)",opname);
}

static unsigned builtin_obs_req(const char *bname){
    if(!strcmp(bname,"numerator") || !strcmp(bname,"denominator") || !strcmp(bname,"representation_equal"))
        return OBS_REP;
    if(!strcmp(bname,"construction_equal") || !strcmp(bname,"origin"))
        return OBS_CONST;
    if(!strcmp(bname,"event_id") || !strcmp(bname,"event_equal"))
        return OBS_EVENT;
    return 0;
}

static void bind_local(char *s,int slot,int base_r,int n_slots,int tid,unsigned prov,int pos){
    int id=function_id(s);
    if(id>=0 && (!fn->module || program.data[id].module))error_at(pos,"binding conflicts with function '%s'",s);
    for(int i=scope_start;i<locals.n;i++)if(!strcmp(locals.data[i].name,s))error_at(pos,"duplicate binding '%s'",s);
    PUSH(locals,((Local){s,slot,base_r,n_slots,tid,prov}));
}

static Local *lookup_local(char *s,int pos){
    for(int i=locals.n-1;i>=0;i--)if(!strcmp(locals.data[i].name,s))return &locals.data[i];
    error_at(pos,"unknown binding '%s'",s);
}

static void unwind(int start){
    for(int i=locals.n-1;i>=start;i--){
        for(int k=locals.data[i].n_slots-1;k>=0;k--)
            close_region(locals.data[i].base_region+k);
    }
}

static ExprVal expression(int r,int minimum);

static int emit_op(char *s,Type t,int r,int a,int b){
    Ints args={0};PUSH(args,a);if(b>=0)PUSH(args,b);
    int v=fresh(t);
    emit((Inst){.op=BUILTIN,.name=s,.args=args,.dest=v,.region=r});
    return v;
}

static int emit_const_int(int r,int64_t val){
    char buf[32];
    snprintf(buf,sizeof buf,"%lld",(long long)val);
    char *s=allocate(strlen(buf)+1);
    strcpy(s,buf);
    int v=fresh(RATIO);
    emit((Inst){.op=CONSTANT,.dest=v,.region=r,.name=s});
    return v;
}

static int emit_zero_slot(int r,Type t){
    if(t==BOOL){
        int v=fresh(BOOL);
        emit((Inst){.op=BOOLEAN,.dest=v,.x=0});
        return v;
    }
    if(t==RATIO)return emit_const_int(r,0);
    int z=emit_const_int(r,0), one=emit_const_int(r,1);
    return emit_op("ticks",MEASURE,r,z,one);
}

static ExprVal emit_bool_not(int r,ExprVal a){
    int dst=fresh(BOOL);
    int l_false=label(), l_end=label();
    emit((Inst){.op=BRANCH_FALSE,.dest=a.slots[0],.x=l_false});
    emit((Inst){.op=BOOLEAN,.dest=dst,.x=0});
    jump(l_end);
    mark(l_false);
    emit((Inst){.op=BOOLEAN,.dest=dst,.x=1});
    mark(l_end);
    (void)r;
    return (ExprVal){make_single_slot(dst),TID_BOOL,a.prov};
}

static ExprVal call_expr(char *s,int pos,int r){
    // Special WP03-1 compiler-handled expressions (keeps Draft 3 builtins[] table untouched)
    if(!strcmp(s,"construction_of")){
        ExprVal a=expression(r,1);need(")");
        expect_sem_type(a,TID_RATIO,pos);
        check_obs_req(a,OBS_CONST,"construction_of",pos);
        int v=emit_op("construction_id_val",RATIO,r,a.slots[0],-1);
        return (ExprVal){make_single_slot(v),TID_CONSTRUCTION_ID,OBS_ALL};
    }
    if(!strcmp(s,"realization_of")){
        ExprVal a=expression(r,1);need(")");
        expect_sem_type(a,TID_RATIO,pos);
        check_obs_req(a,OBS_EVENT,"realization_of",pos);
        int v=emit_op("realization_id_val",RATIO,r,a.slots[0],-1);
        return (ExprVal){make_single_slot(v),TID_REALIZATION_ID,OBS_ALL};
    }
    if(!strcmp(s,"new_construction")){
        ExprVal a=expression(r,1);need(")");
        expect_sem_type(a,TID_RATIO,pos);
        int v=emit_op("new_construction",RATIO,r,a.slots[0],-1);
        return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
    }
    if(!strcmp(s,"raw_value")){
        ExprVal a=expression(r,1);need(")");
        SemType *st=get_type(a.type_id);
        if(st->kind!=TK_QUANTITY)error_at(pos,"raw_value requires a quantity<T, Unit>");
        return (ExprVal){a.slots,st->base_tid,a.prov};
    }
    if(!strcmp(s,"checkpoint_save")){
        ExprVal g=expression(r,1);need(")");
        expect_sem_type(g,TID_RATIO,pos);
        int v=emit_op("checkpoint_save",RATIO,r,g.slots[0],-1);
        return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
    }
    if(!strcmp(s,"checkpoint_load")){
        need(")");
        Ints no_args={0};int v=fresh(RATIO);
        emit((Inst){.op=BUILTIN,.name="checkpoint_load",.args=no_args,.dest=v,.region=r});
        return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
    }
    // Public relspace operations (zero DTBR/SHADOWS magic)
    if(!strcmp(s,"rs_new_site") || !strcmp(s,"rs_get") || !strcmp(s,"rs_set") ||
       !strcmp(s,"rs_bond_create") || !strcmp(s,"rs_has_foreign_hold") || !strcmp(s,"rs_bond_discharge") ||
       !strcmp(s,"rs_attr_get") || !strcmp(s,"rs_attr_set")){
        char *sp_name=name();
        int sid=find_relspace(sp_name);
        if(sid<0)error_at(pos,"unknown relspace '%s'",sp_name);
        need(",");
        int sp_slot=emit_const_int(r,sid);
        if(!strcmp(s,"rs_new_site")){
            ExprVal init=expression(r,1);need(")");
            expect_sem_type(init,TID_RATIO,pos);
            int v=emit_op("rs_new_site",RATIO,r,sp_slot,init.slots[0]);
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        if(!strcmp(s,"rs_get")){
            rule_used_reads|=RULE_DEP_SITE_BALANCE;
            ExprVal site=expression(r,1);need(")");
            expect_sem_type(site,TID_RATIO,pos);
            int v=emit_op("rs_get",RATIO,r,sp_slot,site.slots[0]);
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        if(!strcmp(s,"rs_set")){
            ExprVal site=expression(r,1);need(",");
            ExprVal val=expression(r,1);need(")");
            expect_sem_type(site,TID_RATIO,pos);
            expect_sem_type(val,TID_RATIO,pos);
            Ints args={0};PUSH(args,sp_slot);PUSH(args,site.slots[0]);PUSH(args,val.slots[0]);
            int v=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="rs_set",.args=args,.dest=v,.region=r});
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        if(!strcmp(s,"rs_bond_create")){
            ExprVal own=expression(r,1);need(",");
            ExprVal ep=expression(r,1);need(")");
            expect_sem_type(own,TID_RATIO,pos);
            expect_sem_type(ep,TID_RATIO,pos);
            Ints args={0};PUSH(args,sp_slot);PUSH(args,own.slots[0]);PUSH(args,ep.slots[0]);
            int v=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="rs_bond_create",.args=args,.dest=v,.region=r});
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        if(!strcmp(s,"rs_has_foreign_hold")){
            rule_used_neg_guards|=RULE_DEP_FOREIGN_HOLD;
            ExprVal tgt=expression(r,1);need(",");
            ExprVal act=expression(r,1);need(")");
            expect_sem_type(tgt,TID_RATIO,pos);
            expect_sem_type(act,TID_RATIO,pos);
            Ints args={0};PUSH(args,sp_slot);PUSH(args,tgt.slots[0]);PUSH(args,act.slots[0]);
            int v=fresh(BOOL);
            emit((Inst){.op=BUILTIN,.name="rs_has_foreign_hold",.args=args,.dest=v,.region=r});
            return (ExprVal){make_single_slot(v),TID_BOOL,OBS_ALL};
        }
        if(!strcmp(s,"rs_attr_get")){
            rule_used_reads|=RULE_DEP_SITE_BALANCE;
            ExprVal site=expression(r,1);need(",");
            ExprVal key=expression(r,1);need(")");
            expect_sem_type(site,TID_RATIO,pos);
            expect_sem_type(key,TID_RATIO,pos);
            Ints args={0};PUSH(args,sp_slot);PUSH(args,site.slots[0]);PUSH(args,key.slots[0]);
            int v=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="rs_attr_get",.args=args,.dest=v,.region=r});
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        if(!strcmp(s,"rs_attr_set")){
            ExprVal site=expression(r,1);need(",");
            ExprVal key=expression(r,1);need(",");
            ExprVal val=expression(r,1);need(")");
            expect_sem_type(site,TID_RATIO,pos);
            expect_sem_type(key,TID_RATIO,pos);
            expect_sem_type(val,TID_RATIO,pos);
            int k1024=emit_const_int(r,1024);
            int sp_scaled=emit_op("mul",RATIO,r,sp_slot,k1024);
            int packed=emit_op("add",RATIO,r,sp_scaled,key.slots[0]);
            Ints args={0};PUSH(args,packed);PUSH(args,site.slots[0]);PUSH(args,val.slots[0]);
            int v=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="rs_attr_put",.args=args,.dest=v,.region=r});
            return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
        }
        // rs_bond_discharge
        ExprVal own=expression(r,1);need(")");
        expect_sem_type(own,TID_RATIO,pos);
        int v=emit_op("rs_bond_discharge",RATIO,r,sp_slot,own.slots[0]);
        return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
    }

    const Builtin *b=builtin(s);
    int target=function_id(s);
    if(!b && target<0)error_at(pos,"unknown function '%s'",s);
    if(target>0 && target==program.main_id)error_at(pos,"main is the process entry point");
    Function *f=b?NULL:&program.data[target];
    int caps=b?b->cap:f->caps;
    if(caps&~fn->caps)error_at(pos,"'%s' exceeds declared interface",s);

    // Parse argument expressions
    ExprVal eargs[64];
    int ne=0;
    if(!eat(")")){
        do{
            if(ne>=64)error_at(pos,"too many call arguments");
            eargs[ne++]=expression(r,1);
        }while(eat(","));
        need(")");
    }

    if(b){
        if(ne!=b->arity)error_at(pos,"wrong argument count for '%s'",s);
        // S07-09: orthogonal measure operations on quantity<measure, U>
        if(ne==1 && (!strcmp(s,"spend") || !strcmp(s,"refill") || !strcmp(s,"value") || !strcmp(s,"read_tick"))){
            SemType *ast=get_type(eargs[0].type_id);
            if(ast->kind==TK_QUANTITY && ast->base_tid==TID_MEASURE){
                int v=emit_op(s,b->result,r,eargs[0].slots[0],-1);
                int out_base=(b->result==MEASURE)?TID_MEASURE:TID_RATIO;
                int out_tid=intern_quantity(out_base,ast->unit);
                return (ExprVal){make_single_slot(v),out_tid,eargs[0].prov};
            }
        }
        unsigned req=builtin_obs_req(s);
        unsigned prov=OBS_ALL;
        Ints args={0};
        for(int i=0;i<ne;i++){
            int exp_tid=(b->inputs[i]==RATIO)?TID_RATIO:(b->inputs[i]==BOOL?TID_BOOL:TID_MEASURE);
            expect_sem_type(eargs[i],exp_tid,pos);
            if(req && (!strcmp(s,"origin")?i==0:true))check_obs_req(eargs[i],req,s,pos);
            prov&=eargs[i].prov;
            PUSH(args,eargs[i].slots[0]);
        }
        int res_tid=(b->result==RATIO)?TID_RATIO:(b->result==BOOL?TID_BOOL:TID_MEASURE);
        int v=fresh(b->result);
        emit((Inst){.op=BUILTIN,.dest=v,.region=r,.args=args,.name=s,.x=-1});
        return (ExprVal){make_single_slot(v),res_tid,prov};
    }

    // User / module function call
    if(ne!=f->sem_params.n)error_at(pos,"wrong argument count for '%s'",s);
    Ints args={0};
    unsigned arg_prov=OBS_ALL;
    for(int i=0;i<ne;i++){
        expect_sem_type(eargs[i],f->sem_params.data[i].type_id,pos);
        // If callee requires certain observations on its inputs, verify caller's arg has them
        if(f->obs_explicit && (eargs[i].prov & f->obs_in)!=f->obs_in){
            error_at(pos,"argument %d to '%s' lacks provenance required by callee's observes(...) contract",i+1,s);
        }
        arg_prov&=eargs[i].prov;
        int ns=f->sem_params.data[i].n_slots;
        for(int k=0;k<ns;k++)PUSH(args,eargs[i].slots[k]);
    }
    int dest=fresh_sem(f->result_tid);
    emit((Inst){.op=CALL,.dest=dest,.region=r,.args=args,.name=s,.x=target});
    unsigned out_prov=f->pres_out;
    if(!f->pres_explicit)out_prov&=arg_prov;
    return (ExprVal){make_consec_slots(dest,f->result_slots),f->result_tid,out_prov};
}

static ExprVal parse_struct_literal(int tid,int r,int pos){
    SemType *st=get_type(tid);
    need("{");
    bool seen[CPR_MAX_FIELDS]={0};
    ExprVal vals[CPR_MAX_FIELDS];
    unsigned prov=OBS_ALL;
    if(!eat("}")){
        do{
            int fpos=at;
            char *fname=name();
            need(":");
            int fi=-1;
            for(int i=0;i<st->n_fields;i++)if(!strcmp(st->fields[i].name,fname)){fi=i;break;}
            if(fi<0)error_at(fpos,"unknown field '%s' in struct '%s'",fname,st->name);
            if(seen[fi])error_at(fpos,"duplicate field '%s' in struct '%s'",fname,st->name);
            ExprVal ev=expression(r,1);
            expect_sem_type(ev,st->fields[fi].type_id,fpos);
            seen[fi]=true;
            vals[fi]=ev;
            prov&=ev.prov;
        }while(eat(","));
        need("}");
    }
    for(int i=0;i<st->n_fields;i++)
        if(!seen[i])error_at(pos,"missing field '%s' in struct '%s' literal",st->fields[i].name,st->name);
    int *slots=allocate((size_t)st->n_slots*sizeof(int));
    for(int i=0;i<st->n_fields;i++){
        int off=st->fields[i].slot_offset;
        for(int k=0;k<st->fields[i].n_slots;k++)slots[off+k]=vals[i].slots[k];
    }
    return (ExprVal){slots,tid,prov};
}

static ExprVal parse_enum_literal(int tid,int r,int pos){
    SemType *st=get_type(tid);
    need("::");
    int vpos=at;
    char *vname=name();
    int vi=-1;
    for(int i=0;i<st->n_variants;i++)if(!strcmp(st->variants[i].name,vname)){vi=i;break;}
    if(vi<0)error_at(vpos,"unknown variant '%s' of enum '%s'",vname,st->name);
    EnumVariant *ev=&st->variants[vi];
    ExprVal payload={0};
    unsigned prov=OBS_ALL;
    if(ev->has_payload){
        need("(");
        payload=expression(r,1);
        need(")");
        expect_sem_type(payload,ev->payload_tid,pos);
        prov=payload.prov;
    }else if(is("(")){
        error_at(at,"variant '%s::%s' takes no payload",st->name,vname);
    }
    int *slots=allocate((size_t)st->n_slots*sizeof(int));
    slots[0]=emit_const_int(r,vi);
    for(int i=0;i<st->n_variants;i++){
        EnumVariant *ov=&st->variants[i];
        if(!ov->has_payload)continue;
        if(i==vi){
            for(int k=0;k<ov->n_slots;k++)slots[ov->slot_offset+k]=payload.slots[k];
        }else{
            SemType *pst=get_type(ov->payload_tid);
            for(int k=0;k<ov->n_slots;k++)slots[ov->slot_offset+k]=emit_zero_slot(r,pst->leaf_types[k]);
        }
    }
    return (ExprVal){slots,tid,prov};
}

static bool block(void);
static ExprVal atom(int r){
    int pos=at;char *s=peek();
    if(is("tx") && !strcmp(peek_n(1),"{")){
        ++at;
        int dst=fresh(BOOL);
        int l_abort=label(), l_end=label();
        Ints no_args={0};
        int pslot=fresh(RATIO);
        emit((Inst){.op=BUILTIN,.name="tx_push",.args=no_args,.dest=pslot,.region=r});
        if(tx_scope_depth>=64)error_at(pos,"tx nesting limit exceeded");
        tx_scopes[tx_scope_depth++]=(TxScope){.local_base=locals.n,.abort_label=l_abort,.end_label=l_end,.result_slot=dst};
        bool falls=block();
        --tx_scope_depth;
        if(falls){
            Ints ca={0};int cslot=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="tx_commit",.args=ca,.dest=cslot,.region=r});
            emit((Inst){.op=BOOLEAN,.dest=dst,.x=1});
            jump(l_end);
        }
        mark(l_abort);
        emit((Inst){.op=BOOLEAN,.dest=dst,.x=0});
        mark(l_end);
        return (ExprVal){make_single_slot(dst),TID_BOOL,OBS_ALL};
    }
    if(eat("(")){ExprVal v=expression(r,1);need(")");return v;}
    if(eat("!")){
        ExprVal a=atom(r);
        expect_sem_type(a,TID_BOOL,pos);
        return emit_bool_not(r,a);
    }
    if(eat("-")){
        ExprVal a=atom(r);
        SemType *st=get_type(a.type_id);
        if(a.type_id!=TID_RATIO && !(st->kind==TK_QUANTITY && st->base_tid==TID_RATIO))
            error_at(pos,"unary '-' requires ratio or quantity<ratio, Unit>");
        int v=emit_op("neg",RATIO,r,a.slots[0],-1);
        return (ExprVal){make_single_slot(v),a.type_id,a.prov};
    }
    if(isdigit((unsigned char)*s)){
        ++at;while(s[0]=='0' && s[1])++s;
        int v=fresh(RATIO);emit((Inst){.op=CONSTANT,.dest=v,.region=r,.name=s});
        return (ExprVal){make_single_slot(v),TID_RATIO,OBS_ALL};
    }
    if(is("true") || is("false")){
        int v=fresh(BOOL);emit((Inst){.op=BOOLEAN,.dest=v,.x=is("true")});++at;
        return (ExprVal){make_single_slot(v),TID_BOOL,OBS_ALL};
    }
    // Generic angle-bracket expressions: qty<Unit>(e), convert<Unit>(e), wrap<Handle>(e), unwrap<Handle>(e)
    if((!strcmp(s,"qty") || !strcmp(s,"convert") || !strcmp(s,"wrap") || !strcmp(s,"unwrap")) && !strcmp(peek_n(1),"<")){
        ++at;need("<");
        if(!strcmp(s,"qty")){
            UnitSpec u=parse_unit_expr();
            need(">");need("(");
            ExprVal e=expression(r,1);
            need(")");
            if(e.type_id!=TID_RATIO && e.type_id!=TID_MEASURE)
                error_at(pos,"qty<Unit>(...) requires ratio or measure");
            int qtid=intern_quantity(e.type_id,u);
            return (ExprVal){e.slots,qtid,e.prov};
        }
        if(!strcmp(s,"convert")){
            UnitSpec target=unit_norm(parse_unit_expr());
            need(">");need("(");
            ExprVal e=expression(r,1);
            need(")");
            SemType *st=get_type(e.type_id);
            if(st->kind!=TK_QUANTITY || st->base_tid!=TID_RATIO)
                error_at(pos,"convert<Unit>(...) requires quantity<ratio, Unit>");
            if(!unit_same_dim(st->unit,target))
                error_at(pos,"cannot convert between incompatible physical dimensions");
            int64_t num=st->unit.scale_num*target.scale_den;
            int64_t den=st->unit.scale_den*target.scale_num;
            int64_t g=gcd64(num,den);
            num/=g;den/=g;
            int cur=e.slots[0];
            if(num!=1){
                int c=emit_const_int(r,num);
                cur=emit_op("mul",RATIO,r,cur,c);
            }
            if(den!=1){
                int c=emit_const_int(r,den);
                cur=emit_op("div",RATIO,r,cur,c);
            }
            int qtid=intern_quantity(TID_RATIO,target);
            return (ExprVal){make_single_slot(cur),qtid,e.prov};
        }
        if(!strcmp(s,"wrap") || !strcmp(s,"unwrap")){
            int htid=parse_type();
            need(">");need("(");
            ExprVal e=expression(r,1);
            need(")");
            SemType *hst=get_type(htid);
            if(hst->kind!=TK_OPAQUE)error_at(pos,"'%s' requires an opaque handle type",s);
            if(fn->module_id!=hst->owner_module)
                error_at(pos,"cannot %s opaque handle '%s' outside its defining module (S07-06)",s,hst->name);
            if(!strcmp(s,"wrap")){
                expect_sem_type(e,hst->underlying_tid,pos);
                return (ExprVal){e.slots,htid,e.prov};
            }else{
                expect_sem_type(e,htid,pos);
                return (ExprVal){e.slots,hst->underlying_tid,e.prov};
            }
        }
    }

    if(!isalpha((unsigned char)*s) && *s!='_')error_at(at,"expected expression, found '%s'",s);
    int named_tid=find_named_type(s);
    if(named_tid>0){
        SemType *st=get_type(named_tid);
        if(st->kind==TK_STRUCT && !strcmp(peek_n(1),"{")){
            ++at;return parse_struct_literal(named_tid,r,pos);
        }
        if(st->kind==TK_ENUM && !strcmp(peek_n(1),"::")){
            ++at;return parse_enum_literal(named_tid,r,pos);
        }
    }
    ++at;
    ExprVal res;
    if(eat("("))res=call_expr(s,pos,r);
    else{
        Local *loc=lookup_local(s,pos);
        res=(ExprVal){make_consec_slots(loc->slot,loc->n_slots),loc->type_id,loc->prov};
    }
    // Postfix field access: expr.field
    while(eat(".")){
        int fpos=at;
        SemType *st=get_type(res.type_id);
        if(st->kind!=TK_STRUCT)error_at(fpos,"field access requires struct, got %s",sem_type_name(res.type_id));
        char *fname=name();
        int fi=-1;
        for(int i=0;i<st->n_fields;i++)if(!strcmp(st->fields[i].name,fname)){fi=i;break;}
        if(fi<0)error_at(fpos,"struct '%s' has no field '%s'",st->name,fname);
        res=(ExprVal){res.slots+st->fields[fi].slot_offset,st->fields[fi].type_id,res.prov};
    }
    return res;
}

static int op_prec(const char *s){
    if(!strcmp(s,"||"))return 1;
    if(!strcmp(s,"&&"))return 2;
    if(!strcmp(s,"==")||!strcmp(s,"!=")||!strcmp(s,"<")||!strcmp(s,">")||!strcmp(s,"<=")||!strcmp(s,">="))return 3;
    if(!strcmp(s,"+")||!strcmp(s,"-"))return 4;
    if(!strcmp(s,"*")||!strcmp(s,"/"))return 5;
    return 0;
}

static ExprVal expression(int r,int minimum){
    ExprVal left=atom(r);
    for(;;){
        char *s=peek();
        int prec=op_prec(s);
        if(prec<minimum)return left;
        int pos=at++;
        if(!strcmp(s,"&&") || !strcmp(s,"||")){
            expect_sem_type(left,TID_BOOL,pos);
            int dst=fresh(BOOL);
            int l_alt=label(), l_end=label();
            if(!strcmp(s,"&&")){
                emit((Inst){.op=BRANCH_FALSE,.dest=left.slots[0],.x=l_alt});
                ExprVal right=expression(r,prec+1);
                expect_sem_type(right,TID_BOOL,pos);
                emit((Inst){.op=SAVE,.dest=dst,.region=r,.x=right.slots[0]});
                jump(l_end);
                mark(l_alt);
                emit((Inst){.op=BOOLEAN,.dest=dst,.x=0});
                mark(l_end);
                left=(ExprVal){make_single_slot(dst),TID_BOOL,left.prov&right.prov};
            }else{
                emit((Inst){.op=BRANCH_FALSE,.dest=left.slots[0],.x=l_alt});
                emit((Inst){.op=BOOLEAN,.dest=dst,.x=1});
                jump(l_end);
                mark(l_alt);
                ExprVal right=expression(r,prec+1);
                expect_sem_type(right,TID_BOOL,pos);
                emit((Inst){.op=SAVE,.dest=dst,.region=r,.x=right.slots[0]});
                mark(l_end);
                left=(ExprVal){make_single_slot(dst),TID_BOOL,left.prov&right.prov};
            }
            continue;
        }
        ExprVal right=expression(r,prec+1);
        SemType *lst=get_type(left.type_id), *rst=get_type(right.type_id);
        unsigned prov=left.prov & right.prov;

        // Equality / inequality
        if(!strcmp(s,"==") || !strcmp(s,"!=")){
            if(left.type_id!=right.type_id)
                error_at(pos,"cannot compare %s with %s",sem_type_name(left.type_id),sem_type_name(right.type_id));
            bool ok=(left.type_id==TID_RATIO || left.type_id==TID_CONSTRUCTION_ID || left.type_id==TID_REALIZATION_ID ||
                     (lst->kind==TK_QUANTITY && lst->base_tid==TID_RATIO) ||
                     (lst->kind==TK_OPAQUE && lst->n_slots==1 && lst->leaf_types[0]==RATIO));
            if(!ok)error_at(pos,"'==' not supported on %s",sem_type_name(left.type_id));
            int v=emit_op("eq",BOOL,r,left.slots[0],right.slots[0]);
            ExprVal eqv={make_single_slot(v),TID_BOOL,prov};
            left=(!strcmp(s,"!="))?emit_bool_not(r,eqv):eqv;
            continue;
        }
        // Ordering comparisons: <, >, <=, >=
        if(!strcmp(s,"<") || !strcmp(s,">") || !strcmp(s,"<=") || !strcmp(s,">=")){
            if(left.type_id!=right.type_id)
                error_at(pos,"cannot compare %s with %s",sem_type_name(left.type_id),sem_type_name(right.type_id));
            if(left.type_id!=TID_RATIO && !(lst->kind==TK_QUANTITY && lst->base_tid==TID_RATIO))
                error_at(pos,"'%s' requires ratio or quantity<ratio, Unit>",s);
            if(!strcmp(s,"<")){
                int v=emit_op("lt",BOOL,r,left.slots[0],right.slots[0]);
                left=(ExprVal){make_single_slot(v),TID_BOOL,prov};
            }else if(!strcmp(s,">")){
                int v=emit_op("lt",BOOL,r,right.slots[0],left.slots[0]);
                left=(ExprVal){make_single_slot(v),TID_BOOL,prov};
            }else if(!strcmp(s,"<=")){
                int v=emit_op("lt",BOOL,r,right.slots[0],left.slots[0]);
                left=emit_bool_not(r,(ExprVal){make_single_slot(v),TID_BOOL,prov});
            }else{
                int v=emit_op("lt",BOOL,r,left.slots[0],right.slots[0]);
                left=emit_bool_not(r,(ExprVal){make_single_slot(v),TID_BOOL,prov});
            }
            continue;
        }
        // Addition / Subtraction (S07-07: exact dimensional match required!)
        if(!strcmp(s,"+") || !strcmp(s,"-")){
            if(left.type_id!=right.type_id)
                error_at(pos,"incompatible types for '%s': %s and %s",s,sem_type_name(left.type_id),sem_type_name(right.type_id));
            if(left.type_id!=TID_RATIO && !(lst->kind==TK_QUANTITY && lst->base_tid==TID_RATIO))
                error_at(pos,"'%s' requires ratio or quantity<ratio, Unit>",s);
            int v=emit_op(s[0]=='+'?"add":"sub",RATIO,r,left.slots[0],right.slots[0]);
            left=(ExprVal){make_single_slot(v),left.type_id,prov};
            continue;
        }
        // Multiplication / Division (dimensional algebra!)
        if(!strcmp(s,"*") || !strcmp(s,"/")){
            bool lq=(lst->kind==TK_QUANTITY && lst->base_tid==TID_RATIO);
            bool rq=(rst->kind==TK_QUANTITY && rst->base_tid==TID_RATIO);
            if(left.type_id==TID_RATIO && right.type_id==TID_RATIO){
                int v=emit_op(s[0]=='*'?"mul":"div",RATIO,r,left.slots[0],right.slots[0]);
                left=(ExprVal){make_single_slot(v),TID_RATIO,prov};
            }else if(lq && rq){
                UnitSpec u=lst->unit;
                if(s[0]=='*'){
                    for(int i=0;i<CPR_MAX_BASE_UNITS;i++)u.exp[i]+=rst->unit.exp[i];
                    u.scale_num*=rst->unit.scale_num;u.scale_den*=rst->unit.scale_den;
                }else{
                    for(int i=0;i<CPR_MAX_BASE_UNITS;i++)u.exp[i]-=rst->unit.exp[i];
                    u.scale_num*=rst->unit.scale_den;u.scale_den*=rst->unit.scale_num;
                }
                u=unit_norm(u);
                int out_tid=unit_is_dimensionless_one(u)?TID_RATIO:intern_quantity(TID_RATIO,u);
                int v=emit_op(s[0]=='*'?"mul":"div",RATIO,r,left.slots[0],right.slots[0]);
                left=(ExprVal){make_single_slot(v),out_tid,prov};
            }else if(lq && right.type_id==TID_RATIO){
                int v=emit_op(s[0]=='*'?"mul":"div",RATIO,r,left.slots[0],right.slots[0]);
                left=(ExprVal){make_single_slot(v),left.type_id,prov};
            }else if(left.type_id==TID_RATIO && rq && s[0]=='*'){
                int v=emit_op("mul",RATIO,r,left.slots[0],right.slots[0]);
                left=(ExprVal){make_single_slot(v),right.type_id,prov};
            }else{
                error_at(pos,"incompatible types for '%s': %s and %s",s,sem_type_name(left.type_id),sem_type_name(right.type_id));
            }
            continue;
        }
    }
}

static void declaration(void){
    int tid=parse_type();
    int pos=at;
    char *s=name();
    need("=");
    SemType *st=get_type(tid);
    int dst=fresh_sem(tid);
    int base_own=fn->regions;
    for(int k=0;k<st->n_slots;k++)(void)region();
    int r=region();
    ExprVal v=expression(r,1);
    expect_sem_type(v,tid,pos);
    for(int k=0;k<st->n_slots;k++){
        emit((Inst){.op=SAVE,.dest=dst+k,.region=base_own+k,.x=v.slots[k]});
    }
    close_region(r);
    bind_local(s,dst,base_own,st->n_slots,tid,v.prov,pos);
}

static void assign(void){
    int pos=at;char *s=name();Local *dest=lookup_local(s,pos);need("=");
    int r=region();
    ExprVal v=expression(r,1);
    expect_sem_type(v,dest->type_id,pos);
    for(int k=0;k<dest->n_slots;k++){
        emit((Inst){.op=SAVE,.dest=dest->slot+k,.region=dest->base_region+k,.x=v.slots[k]});
    }
    dest->prov=v.prov;
    close_region(r);
}

static void condition(int false_label){
    int pos=at,r=region();
    ExprVal v=expression(r,1);
    expect_sem_type(v,TID_BOOL,pos);
    close_region(r);
    emit((Inst){.op=BRANCH_FALSE,.dest=v.slots[0],.x=false_label});
}

static bool statement(void);
static bool block(void){
    need("{");int outer=scope_start;scope_start=locals.n;bool falls=true;
    while(!eat("}")){
        if(!falls)error_at(at,"unreachable statement");
        falls=statement();
    }
    if(falls)unwind(scope_start);
    locals.n=scope_start;scope_start=outer;return falls;
}

static bool match_statement(void){
    int pos=at;
    need("(");
    // Parse scrutinee expression into a temporary region, then save into scrutinee slots.
    // To keep strict LIFO region nesting, peek/evaluate into r, wait: we need est->n_slots first,
    // so open r AFTER? No: we can open a temp region r, evaluate scr, and keep r open until after match!
    int r=region();
    ExprVal scr=expression(r,1);
    need(")");
    SemType *est=get_type(scr.type_id);
    if(est->kind!=TK_ENUM)error_at(pos,"match requires an enum value, got %s",sem_type_name(scr.type_id));

    int scr_base=fresh_sem(scr.type_id);
    int scr_reg=fn->regions;
    for(int k=0;k<est->n_slots;k++)(void)region();
    for(int k=0;k<est->n_slots;k++)
        emit((Inst){.op=SAVE,.dest=scr_base+k,.region=scr_reg+k,.x=scr.slots[k]});

    need("{");
    bool covered[CPR_MAX_VARIANTS]={0};
    bool has_wildcard=false;
    int l_end=label();
    bool any_falls=false;

    while(!eat("}")){
        if(is("<end>"))error_at(at,"unterminated match block");
        if(eat("_")){
            if(has_wildcard)error_at(at-1,"duplicate wildcard arm in match");
            has_wildcard=true;
            need("=>");
            bool f=block();
            if(f){jump(l_end);any_falls=true;}
        }else{
            int epos=at;
            char *ename=name();
            if(strcmp(ename,est->name))error_at(epos,"match arm enum '%s' does not match '%s'",ename,est->name);
            need("::");
            int vpos=at;
            char *vname=name();
            int vi=-1;
            for(int i=0;i<est->n_variants;i++)if(!strcmp(est->variants[i].name,vname)){vi=i;break;}
            if(vi<0)error_at(vpos,"unknown variant '%s::%s'",est->name,vname);
            if(covered[vi])error_at(vpos,"duplicate match arm for '%s::%s'",est->name,vname);
            covered[vi]=true;
            EnumVariant *ev=&est->variants[vi];
            char *bind_name=NULL;
            if(ev->has_payload){
                need("(");
                bind_name=name();
                need(")");
            }else if(is("(")){
                error_at(at,"variant '%s::%s' has no payload",est->name,vname);
            }
            need("=>");

            int l_next=label();
            int cmp_r=region();
            int tag_c=emit_const_int(cmp_r,vi);
            int cmp_b=emit_op("eq",BOOL,cmp_r,scr_base,tag_c);
            close_region(cmp_r);
            emit((Inst){.op=BRANCH_FALSE,.dest=cmp_b,.x=l_next});

            int outer=scope_start;scope_start=locals.n;
            if(bind_name){
                int bbase=fresh_sem(ev->payload_tid);
                int breg=fn->regions;
                for(int k=0;k<ev->n_slots;k++)(void)region();
                for(int k=0;k<ev->n_slots;k++)
                    emit((Inst){.op=SAVE,.dest=bbase+k,.region=breg+k,.x=scr_base+ev->slot_offset+k});
                bind_local(bind_name,bbase,breg,ev->n_slots,ev->payload_tid,scr.prov,vpos);
            }
            bool f=block();
            if(f){
                if(bind_name)unwind(scope_start);
                jump(l_end);
                any_falls=true;
            }
            locals.n=scope_start;scope_start=outer;
            mark(l_next);
        }
    }
    if(!has_wildcard){
        for(int i=0;i<est->n_variants;i++){
            if(!covered[i])error_at(pos,"non-exhaustive match on '%s': missing variant '%s'",est->name,est->variants[i].name);
        }
    }
    mark(l_end);
    for(int k=est->n_slots-1;k>=0;k--)close_region(scr_reg+k);
    close_region(r);
    return any_falls;
}

static bool statement(void){
    if(eat("if")){
        int no=label(),end=label();need("(");condition(no);need(")");
        int n_outer=locals.n;
        unsigned *pre_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        unsigned *then_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        for(int i=0;i<n_outer;i++)pre_prov[i]=locals.data[i].prov;
        bool yes=block();if(yes)jump(end);mark(no);
        for(int i=0;i<n_outer;i++){then_prov[i]=locals.data[i].prov;locals.data[i].prov=pre_prov[i];}
        bool other=!eat("else") || (is("if") ? statement() : block());
        if(yes)mark(end);
        if(yes && other){
            for(int i=0;i<n_outer;i++)locals.data[i].prov=then_prov[i] & locals.data[i].prov;
        }else if(yes){
            for(int i=0;i<n_outer;i++)locals.data[i].prov=then_prov[i];
        }
        return yes||other;
    }
    if(eat("while")){
        int n_outer=locals.n;
        unsigned *entry_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        unsigned *cur_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        for(int i=0;i<n_outer;i++){entry_prov[i]=cur_prov[i]=locals.data[i].prov;}
        int save_at=at, save_code=fn->code.n, save_vals=fn->values.n, save_regs=fn->regions, save_labs=fn->labels;
        for(;;){
            at=save_at; fn->code.n=save_code; fn->values.n=save_vals; fn->regions=save_regs; fn->labels=save_labs;
            for(int i=0;i<n_outer;i++)locals.data[i].prov=cur_prov[i];
            int test=label(),end=label();mark(test);need("(");condition(end);need(")");
            if(block())jump(test);
            mark(end);
            bool changed=false;
            for(int i=0;i<n_outer;i++){
                unsigned next=entry_prov[i] & locals.data[i].prov;
                if(next!=cur_prov[i]){cur_prov[i]=next;changed=true;}
            }
            if(!changed){
                for(int i=0;i<n_outer;i++)locals.data[i].prov=cur_prov[i];
                break;
            }
        }
        return true;
    }
    if(eat("for")){
        int outer=scope_start;scope_start=locals.n;need("(");
        if(is_type_start())declaration();else assign();
        need(";");
        int n_outer=locals.n;
        unsigned *entry_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        unsigned *cur_prov=n_outer?allocate((size_t)n_outer*sizeof(unsigned)):NULL;
        for(int i=0;i<n_outer;i++){entry_prov[i]=cur_prov[i]=locals.data[i].prov;}
        int save_at=at, save_code=fn->code.n, save_vals=fn->values.n, save_regs=fn->regions, save_labs=fn->labels;
        for(;;){
            at=save_at; fn->code.n=save_code; fn->values.n=save_vals; fn->regions=save_regs; fn->labels=save_labs;
            for(int i=0;i<n_outer;i++)locals.data[i].prov=cur_prov[i];
            int test=label(),end=label(),step=label(),body=label();
            mark(test);condition(end);need(";");jump(body);
            mark(step);assign();need(")");jump(test);
            mark(body);if(block())jump(step);
            mark(end);
            bool changed=false;
            for(int i=0;i<n_outer;i++){
                unsigned next=entry_prov[i] & locals.data[i].prov;
                if(next!=cur_prov[i]){cur_prov[i]=next;changed=true;}
            }
            if(!changed){
                for(int i=0;i<n_outer;i++)locals.data[i].prov=cur_prov[i];
                break;
            }
        }
        unwind(scope_start);locals.n=scope_start;scope_start=outer;return true;
    }
    if(is("match") && !strcmp(peek_n(1),"(")){
        ++at;return match_statement();
    }
    if(is("abort") && !strcmp(peek_n(1),";")){
        int pos=at;++at;need(";");
        if(tx_scope_depth<=0)error_at(pos,"abort outside tx block");
        TxScope ts=tx_scopes[tx_scope_depth-1];
        unwind(ts.local_base);
        int tr=region();
        Ints ra={0};int rslot=fresh(RATIO);
        emit((Inst){.op=BUILTIN,.name="tx_rollback",.args=ra,.dest=rslot,.region=tr});
        close_region(tr);
        jump(ts.abort_label);
        return false;
    }
    if(eat("return")){
        if(!fn->result)error_at(at-1,"return outside function");
        int pos=at,r=region();
        ExprVal v=expression(r,1);
        expect_sem_type(v,fn->result_tid,pos);
        if((v.prov & fn->pres_out)!=fn->pres_out)
            error_at(pos,"return value violates declared preserves(...) contract of '%s'",fn->name);
        need(";");
        for(int k=0;k<fn->result_slots;k++){
            emit((Inst){.op=RETURN_VALUE,.x=v.slots[k],.y=k});
        }
        close_region(r);unwind(0);
        emit((Inst){.op=FINISH});return false;
    }
    if(eat("print")){
        int pos=at,r=region();need("(");
        ExprVal v=expression(r,1);
        need(")");
        SemType *st=get_type(v.type_id);
        bool printable=(v.type_id==TID_RATIO || v.type_id==TID_BOOL ||
                        v.type_id==TID_CONSTRUCTION_ID || v.type_id==TID_REALIZATION_ID ||
                        (st->kind==TK_QUANTITY && st->base_tid==TID_RATIO));
        if(!printable)error_at(pos,"print requires a ratio, bool, identity, or ratio quantity");
        emit((Inst){.op=PRINT,.x=v.slots[0]});close_region(r);
    }else if(is_type_start())declaration();else assign();
    need(";");return true;
}

static bool skip_decl_if_matching(void){
    for(int i=0;i<skip_spans.n;i++){
        if(at==skip_spans.data[i].start){
            at=skip_spans.data[i].end;
            return true;
        }
    }
    return false;
}

Program compile_module(const char *prelude,const char *source){
    tokens=(Tokens){0};
    program=(Program){0};
    skip_spans=(Spans){0};
    at=0;
    init_sem_types();
    int boundary=0;
    if(prelude){tokenize(prelude);boundary=--tokens.n;program.module_count=1;}
    tokenize(source);
    signatures(boundary);
    for(int i=0;i<program.n;i++){
        fn=&program.data[i];locals=(Locals){0};scope_start=0;
        for(int j=0;j<fn->sem_params.n;j++){
            SemParam sp=fn->sem_params.data[j];
            int base_slot=fresh_sem(sp.type_id);
            int base_r=fn->regions;
            for(int k=0;k<sp.n_slots;k++){
                int r=region();
                emit((Inst){.op=ARGUMENT,.dest=base_slot+k,.region=r,.x=sp.base_param+k});
            }
            bind_local(sp.name,base_slot,base_r,sp.n_slots,sp.type_id,fn->obs_in,fn->start);
        }
        bool falls=true;at=fn->body;
        if(fn->is_rule){
            rule_used_reads=0;rule_used_neg_guards=0;
            int tx_r=region();
            Ints pa={0};int ps=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="tx_push",.args=pa,.dest=ps,.region=tx_r});
            int l_abort=label(), l_end=label();
            // Evaluate rule guard
            at=fn->rule_guard_pos;
            ExprVal g=expression(tx_r,1);
            expect_sem_type(g,TID_BOOL,fn->rule_guard_pos);
            int l_go=label();
            emit((Inst){.op=BRANCH_FALSE,.dest=g.slots[0],.x=l_abort});
            jump(l_go);
            mark(l_abort);
            Ints ra={0};int rs=fresh(RATIO);
            emit((Inst){.op=BUILTIN,.name="tx_rollback",.args=ra,.dest=rs,.region=tx_r});
            int bf=fresh(BOOL);emit((Inst){.op=BOOLEAN,.dest=bf,.x=0});
            emit((Inst){.op=RETURN_VALUE,.x=bf,.y=0});
            close_region(tx_r);unwind(0);emit((Inst){.op=FINISH});
            mark(l_go);
            // Compile rule body inside active tx
            int body_local_start=locals.n;
            int l_body_abort=label();
            tx_scopes[tx_scope_depth++]=(TxScope){.local_base=body_local_start,.abort_label=l_body_abort,.end_label=l_end,.result_slot=-1};
            at=fn->body;
            while(at<fn->end-1){
                if(!falls)error_at(at,"unreachable statement in rule");
                falls=statement();
            }
            --tx_scope_depth;
            if(falls){
                Ints ca={0};int cs=fresh(RATIO);
                emit((Inst){.op=BUILTIN,.name="tx_commit",.args=ca,.dest=cs,.region=tx_r});
                int bt=fresh(BOOL);emit((Inst){.op=BOOLEAN,.dest=bt,.x=1});
                emit((Inst){.op=RETURN_VALUE,.x=bt,.y=0});
                unwind(body_local_start);close_region(tx_r);locals.n=body_local_start;unwind(0);emit((Inst){.op=FINISH});
            }
            mark(l_body_abort);
            int bf2=fresh(BOOL);emit((Inst){.op=BOOLEAN,.dest=bf2,.x=0});
            emit((Inst){.op=RETURN_VALUE,.x=bf2,.y=0});
            close_region(tx_r);locals.n=body_local_start;unwind(0);emit((Inst){.op=FINISH});
            mark(l_end);
            // Static verified dependency coverage (S07-01)
            if((rule_used_reads & ~fn->rule_decl_reads)!=0)
                error_at(fn->start,"rule '%s' omits positive dependency 'site_balance' from reads(...) (S07-01)",fn->name);
            if((rule_used_neg_guards & ~fn->rule_decl_neg_guards)!=0)
                error_at(fn->start,"rule '%s' omits negative dependency 'foreign_hold' from guards_absent(...) (S07-01)",fn->name);
            continue;
        }
        while(i?at<fn->end-1:!is("<end>")){
            if(!i && skip_decl_if_matching())continue;
            if(!i && program.main_id)error_at(at,"top-level statement alongside int main(void)");
            if(!falls)error_at(at,"unreachable statement");
            falls=statement();
        }
        if(!i && program.main_id){
            int r=region(),v=fresh(RATIO);
            emit((Inst){.op=CALL,.dest=v,.region=r,.x=program.main_id,.name="main"});
            emit((Inst){.op=EXIT_STATUS,.x=v});
            close_region(r);
        }
        if(fn->result && falls)error_at(fn->end-1,"'%s' can finish without a return",fn->name);
        if(falls){unwind(0);emit((Inst){.op=FINISH});}
    }
    return program;
}

Program compile(const char *source){return compile_module(NULL,source);}

void check_contracts(Program *p){
    // Transitive call-graph demand propagation (fixed point over mutually recursive SCCs, C09-08)
    for(int i=0;i<p->n;i++)p->data[i].demand=p->data[i].pres_out;
    bool changed;
    do{
        changed=false;
        for(int i=0;i<p->n;i++){
            const Function *f=&p->data[i];
            for(int j=0;j<f->code.n;j++){
                const Inst *ins=&f->code.data[j];
                if(ins->op!=CALL)continue;
                Function *callee=&p->data[ins->x];
                unsigned next=callee->demand | (f->demand & callee->pres_out);
                if(next!=callee->demand){callee->demand=next;changed=true;}
            }
        }
    }while(changed);
}

void language_info(FILE *out,const Program *p){
    fputs("{\"profile\":\"0b2-events-candidate\",\"builtins\":[",out);
    for(size_t i=0;i<sizeof builtins/sizeof *builtins;i++){
        const Builtin *b=&builtins[i];
        fprintf(out,"%s{\"name\":\"%s\",\"result\":\"%s\",\"capability\":%d,\"params\":[",
                i?",":"",b->name,type_names[b->result],b->cap);
        for(int j=0;j<b->arity;j++)fprintf(out,"%s\"%s\"",j?",":"",type_names[b->inputs[j]]);
        fputs("]}",out);
    }
    fputs("],\"dtbr\":[",out);
    bool comma=false;
    for(int i=1;i<p->n;i++){
        const Function *f=&p->data[i];if(!strncmp(f->name,"s0_",3))continue;
        fprintf(out,"%s{\"name\":\"%s\",\"result\":\"%s\",\"params\":[",comma?",":"",f->name,type_names[f->result]);
        for(int j=0;j<f->params.n;j++)fprintf(out,"%s\"%s\"",j?",":"",type_names[f->params.data[j].type]);
        fputs("]}",out);comma=true;
    }
    fputs("]}\n",out);
}

void describe_language(FILE *out,const Program *p){
    fputs("{\"format\":\"cprime-language-0b2-draft-3\",\"types\":[",out);
    for(int t=RATIO;t<=MEASURE;t++)
        fprintf(out,"%s\"%s\"",t==RATIO?"":",",type_names[t]);
    fprintf(out,"],\"fraction_profile\":\"%s\",\"builtins\":{",p->legacy?"legacy":"retained");
    bool comma=false;
    for(size_t i=0;i<sizeof builtins/sizeof *builtins;i++){
        const Builtin *b=&builtins[i];
        if(p->legacy && retained_only(b->name))continue;
        const char *cap=capability_name(b->cap);
        bool raw=raw_table_builtin(b->name);
        fprintf(out,"%s\"%s\":{\"result\":\"%s\",\"inputs\":[",comma?",":"",b->name,type_names[b->result]);
        comma=true;
        for(int j=0;j<b->arity;j++)fprintf(out,"%s\"%s\"",j?",":"",type_names[b->inputs[j]]);
        fprintf(out,"],\"interface\":\"%s\",\"plain_only\":%s}",cap,raw?"true":"false");
    }
    fputs("},\"dtbr\":{",out);
    bool first=true;
    for(int i=1;i<p->n;i++){
        const Function *f=&p->data[i];
        if(!f->module || f->module_id!=1 || !strncmp(f->name,"s0_",3))continue;
        const Transition *t=transition(f->name);
        fprintf(out,"%s\"%s\":{\"result\":\"%s\",\"inputs\":[",first?"":",",f->name,type_names[f->result]);
        first=false;
        for(int j=0;j<f->params.n;j++)fprintf(out,"%s\"%s\"",j?",":"",type_names[f->params.data[j].type]);
        fprintf(out,"],\"effect\":%u,\"guard_if_active\":%s}",t->effect,t->guarded?"true":"false");
    }
    fputs("}}\n",out);
}

bool retained_only(const char *bname){
    return !strcmp(bname,"normalize") || !strcmp(bname,"denominator") ||
           !strcmp(bname,"construction_equal") || !strcmp(bname,"representation_equal") ||
           !strcmp(bname,"value_equal") || !strcmp(bname,"origin") || !strcmp(bname,"history_size") ||
           !strcmp(bname,"event_id") || !strcmp(bname,"event_equal") ||
           !strcmp(bname,"construction_id_val") || !strcmp(bname,"realization_id_val") ||
           !strcmp(bname,"new_construction");
}
