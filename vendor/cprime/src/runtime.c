#include <string.h>
static void rollback_tx(void);
#define CP_ABORT_TRANSACTION rollback_tx
#include "cprime_exact.h"

// The x86-64 emitter reserves aligned storage for each typed value and region.
// These assertions bind its frame layout to this runtime's ABI.
typedef struct { union { cp_ratio ratio; cp_measure measure; int boolean; }; size_t h,event; } Value;
_Static_assert(offsetof(cp_ratio,small)==0 && offsetof(cp_ratio,big)==8,"inline ratio ABI");
_Static_assert(sizeof(Value)==48 && offsetof(Value,event)==40 && offsetof(Value,h)==32 && _Alignof(Value)<=16,"value ABI");
_Static_assert(sizeof(cp_region)==16 && _Alignof(cp_region)<=16,"region ABI");
static long (*table)[32];
static size_t capacity, high;
#include "history.h"
#include "transaction.h"
static _Thread_local cp_env arguments;
static void relspace_cleanup(void);
static size_t perf_arith_calls, perf_cmp_calls, perf_elided_ops, perf_imm_fast_ops;
void rt_share_payload(Value *out,cp_region *r,const Value *src){
    out->ratio=cp_copy_ratio(r,src->ratio);
    ++perf_elided_ops;
}
void rt_count_imm(void){ ++perf_imm_fast_ops; }
void rt_open(cp_region *r) { cp_open(r); }
void rt_close(cp_region *r) { cp_close(r); }
void rt_literal(Value *out,cp_region *r,const char *text){out->ratio=cp_literal(r,text);}
#define BINARY(name,member) \
void rt_##name(Value *out,cp_region *r,const Value *a,const Value *b){++perf_arith_calls;out->member=cp_##name(r,a->ratio,b->ratio);}
#define BINARY_CMP(name,member) \
void rt_##name(Value *out,cp_region *r,const Value *a,const Value *b){++perf_cmp_calls;out->member=cp_##name(r,a->ratio,b->ratio);}
BINARY(add,ratio)
BINARY(sub,ratio)
BINARY(mul,ratio)
BINARY(div,ratio)
BINARY_CMP(eq,boolean)
BINARY_CMP(lt,boolean)
#define UNARY(name,inmember,outmember) \
void rt_##name(Value *out,cp_region *r,const Value *a){out->outmember=cp_##name(r,a->inmember);}
UNARY(neg,ratio,ratio)
UNARY(floor,ratio,ratio)

UNARY(sqrt_exact,ratio,ratio)
UNARY(value,measure,ratio)
UNARY(spend,measure,measure)
UNARY(refill,measure,measure)
UNARY(read_tick,measure,ratio)
void rt_arg(Value *out,cp_region *r,const Value *a){out->ratio=cp_arg(r,&arguments,a->ratio);}
void rt_ticks(Value *out,cp_region *r,const Value *a,const Value *b){out->measure=cp_ticks(r,a->ratio,b->ratio);}
void rt_pick(Value *out,cp_region *r,const Value *b,const Value *x,const Value *y){out->ratio=cp_pick(r,b->boolean,x->ratio,y->ratio);}
#define OWN(tag,member) \
void rt_save_##tag(Value *dst,cp_region *r,const Value *src){dst->h=src->h;dst->event=src->event;dst->member=cp_save_##tag(r,src->member);} \
void rt_return_##tag(Value *dst,cp_region *r,const Value *src){dst->h=src->h;dst->event=src->event;dst->member=cp_copy_##tag(r,src->member);}
OWN(ratio,ratio)
OWN(bool,boolean)
OWN(measure,measure)
void rt_print_ratio(const Value *v){if(v->h){
 FILE *s=tx.active?tx.stream:stdout;Node *a=nodes[v->h];
 mpz_out_str(s,10,a->n);if(mpz_cmp_ui(a->d,1)){fputc('/',s);mpz_out_str(s,10,a->d);}fputc('\n',s);return;}
 if(!tx.active){cp_print_ratio(v->ratio);return;}
 if(v->ratio.big)mpq_out_str(tx.stream,10,v->ratio.big);
 else fprintf(tx.stream,"%ld",v->ratio.small);
 fputc('\n',tx.stream);}
void rt_print_bool(const Value *v){if(tx.active)fprintf(tx.stream,"%s\n",v->boolean?"true":"false");else cp_print_bool(v->boolean);}
int rt_exit_status(const Value *v){
    cp_ratio status=v->ratio;
    if(status.big || status.small<0 || status.small>255)cp_fail("INVALID_EXIT_STATUS");
    return (int)status.small;
}
extern int cprime_entry(Value *,cp_region *,const Value **);
int main(int argc,char **argv){
    cp_start(); configure_history(); arguments=(cp_env){argc,argv};
    int result=run_program();
    if(getenv("CPRIME_PERF_STATS")){
        fprintf(stderr,"PERF_STATS dag_nodes=%zu events=%zu arith_calls=%zu cmp_calls=%zu elided_ops=%zu imm_ops=%zu\n",
                used,last_event,perf_arith_calls,perf_cmp_calls,perf_elided_ops,perf_imm_fast_ops);
    }
    relspace_cleanup();
    free(tx.log);history_reset(0);free(nodes);free(events);
    if(cp_top) abort();
    cp_report();
    return result;
}

// Generic process-local integer table and standard-stream operations.
#include <errno.h>
static long scalar(const Value *a){
 if(a->ratio.big)cp_fail("EXPECTED_INLINE_INTEGER");
 return a->ratio.small;
}
static long *slot(const Value *a,const Value *b){
 long i=scalar(a),j=scalar(b);
 if(i<0||i>=1048576||j<0||j>=32)cp_fail("CELL_RANGE");
 if((size_t)i>=capacity){
  size_t n=capacity?capacity:64;
  while(n<=(size_t)i)n*=2;
  void *p=realloc(table,n*sizeof(*table));
  if(!p)cp_fail("CELL_ALLOC");
  table=p;memset(table+capacity,0,(n-capacity)*sizeof(*table));capacity=n;
 }
 if(high<=(size_t)i)high=(size_t)i+1;
 return &table[i][j];
}
void rt_cell(Value*out,cp_region*r,const Value*a,const Value*b){
 (void)r;out->ratio=cp_small(*slot(a,b));
}
void rt_writecell(Value*out,cp_region*r,const Value*a,const Value*b,const Value*c){
 (void)r;long *ptr=slot(a,b);long v=scalar(c);
 if(tx.active && *ptr!=v)remember((size_t)scalar(a),(size_t)scalar(b),*ptr);
 *ptr=v;out->ratio=cp_small(v);out->h=c->h;out->event=c->event;
}
void rt_clearcells(Value*out,cp_region*r,const Value*a){
 (void)r;(void)a;if(high)memset(table,0,high*sizeof(*table));high=0;out->ratio=cp_small(0);
}
static long consumed;
void rt_input_offset(Value*out,cp_region*r){
 (void)r;out->ratio=cp_small(consumed);
}
void rt_receive(Value*out,cp_region*r,const Value*a){
 (void)r;(void)a;char buf[64],*end;
 if(scanf("%63s",buf)!=1)cp_fail("STREAM_EOF");
 errno=0;long v=strtol(buf,&end,10);
 if(errno||*end||strlen(buf)==63)cp_fail("STREAM_INTEGER");
 if(consumed==LONG_MAX)cp_fail("STREAM_LENGTH");
 ++consumed;out->ratio=cp_small(v);
}
void rt_syncout(Value*out,cp_region*r,const Value*a){
 (void)r;(void)a;if(fflush(stdout))cp_fail("STREAM_OUTPUT");out->ratio=cp_small(0);
}
#include "relspace.h"
