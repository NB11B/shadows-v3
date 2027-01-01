// Ownership analysis on the native IR, between lowering and instruction selection.
#include "internal.h"
#include <stdint.h>

typedef uint64_t Bits;
typedef struct {
    const char *name;
    Type result;
    int arity;
    Type inputs[3];
    unsigned borrows;  // bit i: the result may retain a GMP pointer from input i
} Primitive;
static const Primitive primitives[] = {
    {"normalize",RATIO,1,{RATIO},0},
    {"denominator",RATIO,1,{RATIO},0},
    {"value_equal",BOOL,2,{RATIO,RATIO},0},
    {"representation_equal",BOOL,2,{RATIO,RATIO},0},
    {"construction_equal",BOOL,2,{RATIO,RATIO},0},
    {"origin",RATIO,2,{RATIO,RATIO},0},
    {"event_id",RATIO,1,{RATIO},0},
    {"construction_id_val",RATIO,1,{RATIO},0},
    {"realization_id_val",RATIO,1,{RATIO},0},
    {"new_construction",RATIO,1,{RATIO},0},
    {"tx_push",RATIO,0,{RATIO},0},
    {"tx_commit",RATIO,0,{RATIO},0},
    {"tx_rollback",RATIO,0,{RATIO},0},
    {"rs_new_site",RATIO,2,{RATIO,RATIO},0},
    {"rs_get",RATIO,2,{RATIO,RATIO},0},
    {"rs_set",RATIO,3,{RATIO,RATIO,RATIO},0},
    {"rs_bond_create",RATIO,3,{RATIO,RATIO,RATIO},0},
    {"rs_has_foreign_hold",BOOL,3,{RATIO,RATIO,RATIO},0},
    {"rs_bond_discharge",RATIO,2,{RATIO,RATIO},0},
    {"rs_attr_get",RATIO,3,{RATIO,RATIO,RATIO},0},
    {"rs_attr_put",RATIO,3,{RATIO,RATIO,RATIO},0},
    {"checkpoint_save",RATIO,1,{RATIO},0},
    {"checkpoint_load",RATIO,0,{RATIO},0},
    {"event_equal",BOOL,2,{RATIO,RATIO},0},
    {"history_size",RATIO,0,{RATIO},0},
    {"cell",RATIO,2,{RATIO,RATIO},0},
    {"writecell",RATIO,3,{RATIO,RATIO,RATIO},0},
    {"input_offset",RATIO,0,{RATIO},0},
    {"receive",RATIO,1,{RATIO},0},
    {"clearcells",RATIO,1,{RATIO},0},
    {"rget",RATIO,1,{RATIO},0},
    {"rset",RATIO,2,{RATIO,RATIO},0},
    {"rclear",RATIO,1,{RATIO},0},
    {"rnum",RATIO,1,{RATIO},0},
    {"rden",RATIO,1,{RATIO},0},
    {"argc",RATIO,0,{RATIO},0},
    {"arg_byte",RATIO,2,{RATIO,RATIO},0},
    {"open_file",RATIO,1,{RATIO},0},
    {"close_file",RATIO,1,{RATIO},0},
    {"read_byte",RATIO,1,{RATIO},0},
    {"unread_byte",RATIO,2,{RATIO,RATIO},0},
    {"read_ratio",RATIO,1,{RATIO},0},
    {"put_byte",RATIO,1,{RATIO},0},
    {"eput_byte",RATIO,1,{RATIO},0},
    {"print_raw",RATIO,1,{RATIO},0},
    {"eprint_raw",RATIO,1,{RATIO},0},
    {"halt",RATIO,1,{RATIO},0},
    {"syncout",RATIO,1,{RATIO},0},
    {"arg",RATIO,1,{RATIO},0}, {"floor",RATIO,1,{RATIO},0},
    {"numerator",RATIO,1,{RATIO},0}, {"sqrt_exact",RATIO,1,{RATIO},0},
    {"add",RATIO,2,{RATIO,RATIO},0}, {"sub",RATIO,2,{RATIO,RATIO},0},
    {"mul",RATIO,2,{RATIO,RATIO},0}, {"div",RATIO,2,{RATIO,RATIO},0},
    {"neg",RATIO,1,{RATIO},0}, {"eq",BOOL,2,{RATIO,RATIO},0},
    {"lt",BOOL,2,{RATIO,RATIO},0}, {"pick",RATIO,3,{BOOL,RATIO,RATIO},6},
    {"ticks",MEASURE,2,{RATIO,RATIO},3}, {"spend",MEASURE,1,{MEASURE},1},
    {"refill",MEASURE,1,{MEASURE},1}, {"read_tick",RATIO,1,{MEASURE},1},
    {"value",RATIO,1,{MEASURE},0}
};

typedef struct {
    const Program *p;
    const Function *f;
    int pc;
    int *labels;
    unsigned *borrows;
    size_t words;
    Bits *owners;  // one bit per possible backing region of a slot, across paths
} Check;

static _Noreturn void reject(const Check *c,const char *reason){
    fail("%s at %s instruction %d",reason,c->f->name,c->pc);
}
static void *array(size_t n,size_t size){
    if(size && n>SIZE_MAX/size)fail("ownership analysis too large");
    return allocate(n*size);
}
static void index_ok(Check *c,int i,int limit){
    if(i<0 || i>=limit)reject(c,"INVALID_IR_INDEX");
}
static Type slot(Check *c,int i){
    index_ok(c,i,c->f->values.n);
    Type t=c->f->values.data[i];
    if(t<RATIO || t>MEASURE)reject(c,"INVALID_SLOT_TYPE");
    return t;
}
static void typed(Check *c,int i,Type expected){
    if(slot(c,i)!=expected)reject(c,"INVALID_IR_TYPE");
}
static Bits bit(int i){return UINT64_C(1)<<(i%64);}
static Bits *owners(Check *c,int v){return c->owners+(size_t)v*c->words;}

static void schema(Check *c){
    const Function *f=c->f;
    for(c->pc=0;c->pc<f->code.n;c->pc++){
        const Inst *s=&f->code.data[c->pc];
        bool writes=false;
        switch(s->op){
        case LABEL: case BRANCH_FALSE: case JUMP:
            index_ok(c,s->x,f->labels);
            if(s->op==LABEL){
                if(c->labels[s->x]>=0)reject(c,"DUPLICATE_LABEL");
                c->labels[s->x]=c->pc;
            }
            if(s->op==BRANCH_FALSE)typed(c,s->dest,BOOL);
            break;
        case OPEN: case CLOSE: index_ok(c,s->region,f->regions);break;
        case CONSTANT:
            typed(c,s->dest,RATIO);
            if(!s->name || !*s->name || s->name[strspn(s->name,"0123456789")])
                reject(c,"INVALID_LITERAL");
            writes=true;break;
        case BOOLEAN:
            typed(c,s->dest,BOOL);break;
        case ARGUMENT:
            index_ok(c,s->x,f->params.n);
            typed(c,s->dest,f->params.data[s->x].type);writes=true;break;
        case SAVE:
            typed(c,s->dest,slot(c,s->x));writes=true;break;
        case BUILTIN:{
            const Primitive *b=NULL;
            for(size_t i=0;i<sizeof primitives/sizeof *primitives;i++)
                if(s->name && !strcmp(primitives[i].name,s->name)){b=&primitives[i];break;}
            if(!b || b->arity!=s->args.n)reject(c,"INVALID_PRIMITIVE");
            typed(c,s->dest,b->result);
            for(int i=0;i<b->arity;i++)typed(c,s->args.data[i],b->inputs[i]);
            c->borrows[c->pc]=b->borrows;writes=true;break;
        }
        case CALL:{
            index_ok(c,s->x,c->p->n);
            if(s->x==0)reject(c,"INVALID_ENTRY_CALL");
            const Function *callee=&c->p->data[s->x];
            if(s->args.n!=callee->params.n)reject(c,"INVALID_CALL_ARITY");
            int nres=callee->result_slots>1?callee->result_slots:1;
            if(nres==1)typed(c,s->dest,callee->result);
            else for(int k=0;k<nres;k++)typed(c,s->dest+k,callee->result_leaf_types[k]);
            for(int i=0;i<s->args.n;i++)typed(c,s->args.data[i],callee->params.data[i].type);
            writes=true;break;
        }
        case PRINT: if(slot(c,s->x)==MEASURE)reject(c,"INVALID_PRINT");break;
        case EXIT_STATUS: typed(c,s->x,RATIO);break;
        case RETURN_VALUE:{
            int nres=f->result_slots>1?f->result_slots:1;
            index_ok(c,s->y,nres);
            typed(c,s->x,nres==1?f->result:f->result_leaf_types[s->y]);
            break;
        }
        case FINISH: break;
        default: reject(c,"UNKNOWN_OPCODE");
        }
        if(writes){
            index_ok(c,s->region,f->regions);
            int nres=(s->op==CALL && c->p->data[s->x].result_slots>1)?c->p->data[s->x].result_slots:1;
            for(int k=0;k<nres;k++)
                if(slot(c,s->dest+k)!=BOOL)owners(c,s->dest+k)[s->region/64]|=bit(s->region);
        }
    }
    for(int i=0;i<f->code.n;i++){
        Inst s=f->code.data[i];
        if((s.op==JUMP || s.op==BRANCH_FALSE) && c->labels[s.x]<0){
            c->pc=i;reject(c,"MISSING_LABEL");
        }
    }
    // A borrow can transitively outlive an intermediate slot. Unioning all
    // definitions is conservative for mutable slots and for loop back-edges.
    bool changed;
    do {
        changed=false;
        for(int i=0;i<f->code.n;i++){
            const Inst *s=&f->code.data[i];
            unsigned mask=c->borrows[i];
            for(int j=0;mask;j++,mask>>=1){
                if(!(mask&1))continue;
                Bits *out=owners(c,s->dest),*in=owners(c,s->args.data[j]);
                for(size_t w=0;w<c->words;w++){
                    Bits next=out[w]|in[w];
                    if(next!=out[w]){out[w]=next;changed=true;}
                }
            }
        }
    } while(changed);
}

typedef struct {int *stack,depth; bool *defined,returned;} State;
typedef struct {State entry;bool seen,queued;} Block;
typedef struct {
    Check *c;
    Block *blocks;   // entry snapshots allocated only at reachable basic-block heads
    Ints queue;
} Flow;
static State state(Check *c){
    return (State){.stack=array(c->f->regions,sizeof(int)),
                   .defined=array(c->f->values.n,sizeof(bool))};
}
static void copy(Check *c,State *dst,const State *src){
    dst->depth=src->depth;dst->returned=src->returned;
    memcpy(dst->stack,src->stack,(size_t)src->depth*sizeof(int));
    memcpy(dst->defined,src->defined,(size_t)c->f->values.n*sizeof(bool));
}
static void merge(Flow *flow,int pc,const State *input){
    Check *c=flow->c;
    index_ok(c,pc,c->f->code.n);
    Block *b=&flow->blocks[pc];
    bool changed=!b->seen;
    if(!b->seen){
        b->entry=state(c);copy(c,&b->entry,input);b->seen=true;
    }else{
        State *entry=&b->entry;
        if(entry->depth!=input->depth ||
           memcmp(entry->stack,input->stack,(size_t)input->depth*sizeof(int)))
            reject(c,"JOIN_REGION_MISMATCH");
        for(int i=0;i<c->f->values.n;i++)
            if(entry->defined[i] && !input->defined[i]){entry->defined[i]=false;changed=true;}
        if(entry->returned && !input->returned){entry->returned=false;changed=true;}
    }
    if(changed && !b->queued){PUSH(flow->queue,pc);b->queued=true;}
}
static bool active(const State *s,int r){
    for(int i=0;i<s->depth;i++)if(s->stack[i]==r)return true;
    return false;
}
static void read_slot(Check *c,const State *s,int v){
    if(!s->defined[v])fail("UNAVAILABLE_VALUE at %s instruction %d: slot %d has no live definition on every path",c->f->name,c->pc,v);
}
static void invalidate(Check *c,State *s,int r){
    for(int v=0;v<c->f->values.n;v++)
        if(owners(c,v)[r/64]&bit(r))s->defined[v]=false;
}
static void check_function(const Program *p,const Function *f){
    Check c={.p=p,.f=f,.words=((size_t)f->regions+63)/64};
    c.labels=array(f->labels,sizeof(int));
    for(int i=0;i<f->labels;i++)c.labels[i]=-1;
    c.borrows=array(f->code.n,sizeof(unsigned));
    c.owners=array(f->values.n,c.words*sizeof(Bits));
    schema(&c);
    Flow flow={.c=&c,.blocks=array(f->code.n,sizeof(Block))};
    State s=state(&c);
    merge(&flow,0,&s);
    while(flow.queue.n){
        int pc=flow.queue.data[--flow.queue.n];
        Block *b=&flow.blocks[pc];b->queued=false;copy(&c,&s,&b->entry);
        for(;;){
            c.pc=pc;const Inst *in=&f->code.data[pc];
            switch(in->op){
            case OPEN:
                if(active(&s,in->region))reject(&c,"DOUBLE_OPEN");
                s.stack[s.depth++]=in->region;break;
            case CLOSE:
                if(!s.depth || s.stack[s.depth-1]!=in->region)reject(&c,"NON_LIFO_CLOSE");
                --s.depth;invalidate(&c,&s,in->region);break;
            case RETURN_VALUE: read_slot(&c,&s,in->x);s.returned=true;break;
            case PRINT: case EXIT_STATUS: read_slot(&c,&s,in->x);break;
            case BOOLEAN: s.defined[in->dest]=true;break;
            case SAVE: case ARGUMENT: case CALL: case BUILTIN: case CONSTANT:
                if(!active(&s,in->region))reject(&c,"INACTIVE_OWNER");
                if(in->op==CALL || in->op==BUILTIN)
                    for(int i=0;i<in->args.n;i++)read_slot(&c,&s,in->args.data[i]);
                if(in->op==SAVE)read_slot(&c,&s,in->x);
                // rt_save copies its input, then clears the destination arena.
                if(in->op==SAVE || in->op==ARGUMENT)invalidate(&c,&s,in->region);
                if(in->op==CALL && p->data[in->x].result_slots>1){
                    for(int k=0;k<p->data[in->x].result_slots;k++)s.defined[in->dest+k]=true;
                }else s.defined[in->dest]=true;
                break;
            case FINISH:
                if(s.depth)reject(&c,"REGION_LEAK_ON_RETURN");
                if(f->result && !s.returned)reject(&c,"MISSING_RETURN_VALUE");
                break;
            case BRANCH_FALSE: read_slot(&c,&s,in->dest);break;
            case LABEL: case JUMP: break;
            }
            if(in->op==JUMP || in->op==BRANCH_FALSE)merge(&flow,c.labels[in->x],&s);
            if(in->op==JUMP || in->op==FINISH)break;
            if(++pc>=f->code.n)reject(&c,"FALLTHROUGH");
            if(f->code.data[pc].op==LABEL || in->op==BRANCH_FALSE){
                merge(&flow,pc,&s);break;
            }
        }
    }
}
void validate_native(const Program *p){
    if(p->n<1 || p->data[0].result!=INVALID || p->data[0].params.n!=0)
        fail("INVALID_ENTRY_SIGNATURE");
    for(int i=1;i<p->n;i++)
        if(p->data[i].result<RATIO || p->data[i].result>MEASURE)fail("INVALID_FUNCTION_RESULT");
    for(int i=0;i<p->n;i++)check_function(p,&p->data[i]);
}
