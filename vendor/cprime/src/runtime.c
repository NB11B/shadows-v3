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

// Arbitrary-precision exact-rational storage cell (inline long fast path + heap mpq_t promotion).
typedef struct {
    long small;
    mpq_ptr big;
} CellVal;

static inline void cell_clear(CellVal *c){
    if(c->big){ mpq_clear(c->big); free(c->big); c->big=NULL; }
    c->small=0;
}
static inline CellVal cell_clone(CellVal c){
    if(!c.big) return c;
    mpq_ptr q=malloc(sizeof(mpq_t));
    if(!q) cp_fail("CELL_ALLOC");
    mpq_init(q);
    mpq_set(q,c.big);
    return (CellVal){0,q};
}
static inline int cell_is_zero(CellVal c){
    return !c.big && c.small==0;
}
static inline int cell_eq_cell(CellVal a,CellVal b){
    if(!a.big && !b.big) return a.small==b.small;
    if(a.big && b.big) return mpq_equal(a.big,b.big)!=0;
    if(a.big) return mpz_cmp_ui(mpq_denref(a.big),1)==0 && mpz_cmp_si(mpq_numref(a.big),b.small)==0;
    return mpz_cmp_ui(mpq_denref(b.big),1)==0 && mpz_cmp_si(mpq_numref(b.big),a.small)==0;
}
static inline int cell_eq_ratio(CellVal a,cp_ratio b){
    if(!a.big && !b.big) return a.small==b.small;
    if(a.big && b.big) return mpq_equal(a.big,b.big)!=0;
    if(a.big) return mpz_cmp_ui(mpq_denref(a.big),1)==0 && mpz_cmp_si(mpq_numref(a.big),b.small)==0;
    return mpz_cmp_ui(mpq_denref(b.big),1)==0 && mpz_cmp_si(mpq_numref(b.big),a.small)==0;
}
static inline void cell_set_ratio(CellVal *dst,cp_ratio v){
    if(!v.big){
        if(dst->big){ mpq_clear(dst->big); free(dst->big); dst->big=NULL; }
        dst->small=v.small;
        return;
    }
    if(!mpz_cmp_ui(mpq_denref(v.big),1) && mpz_fits_slong_p(mpq_numref(v.big))){
        long s=mpz_get_si(mpq_numref(v.big));
        if(dst->big){ mpq_clear(dst->big); free(dst->big); dst->big=NULL; }
        dst->small=s;
        return;
    }
    if(!dst->big){
        dst->big=malloc(sizeof(mpq_t));
        if(!dst->big) cp_fail("CELL_ALLOC");
        mpq_init(dst->big);
    }
    mpq_set(dst->big,v.big);
    dst->small=0;
}
static inline cp_ratio cell_to_ratio(cp_region *r,CellVal c){
    if(!c.big) return cp_small(c.small);
    mpq_ptr q=cp_alloc(r);
    mpq_set(q,c.big);
    return (cp_ratio){0,q};
}

static CellVal (*table)[32];
static size_t capacity, high;
static CellVal *rbuf;
static size_t rbuf_cap, rbuf_high;
static FILE *file_handles[32];
#include "history.h"
#include "transaction.h"
static _Thread_local cp_env arguments;
static void relspace_cleanup(void);
static void storage_cleanup(void);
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
    storage_cleanup();
    free(tx.log);history_reset(0);free(nodes);free(events);
    if(cp_top) abort();
    cp_report();
    return result;
}

// Generic process-local exact-rational table, dynamic 1D ratio buffer, and stream/file operations.
#include <ctype.h>
#include <errno.h>
static long scalar(const Value *a){
 if(a->ratio.big)cp_fail("EXPECTED_INLINE_INTEGER");
 return a->ratio.small;
}
static CellVal *slot(const Value *a,const Value *b){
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
 out->ratio=cell_to_ratio(r,*slot(a,b));
}
void rt_writecell(Value*out,cp_region*r,const Value*a,const Value*b,const Value*c){
 CellVal *ptr=slot(a,b);
 if(tx.active && !cell_eq_ratio(*ptr,c->ratio))
  remember((size_t)scalar(a),(size_t)scalar(b),cell_clone(*ptr));
 cell_set_ratio(ptr,c->ratio);
 out->ratio=cp_copy_ratio(r,c->ratio);out->h=c->h;out->event=c->event;
}
void rt_clearcells(Value*out,cp_region*r,const Value*a){
 (void)r;(void)a;
 for(size_t i=0;i<high;i++)
  for(size_t j=0;j<32;j++)cell_clear(&table[i][j]);
 high=0;out->ratio=cp_small(0);
}
void rt_rget(Value *out,cp_region *r,const Value *a){
 long idx=scalar(a);
 if(idx<0||idx>=268435456L)cp_fail("RBUF_RANGE");
 if((size_t)idx>=rbuf_high){ out->ratio=cp_small(0); return; }
 out->ratio=cell_to_ratio(r,rbuf[idx]);
}
void rt_rset(Value *out,cp_region *r,const Value *a,const Value *b){
 long idx=scalar(a);
 if(idx<0||idx>=268435456L)cp_fail("RBUF_RANGE");
 if((size_t)idx>=rbuf_cap){
  size_t n=rbuf_cap?rbuf_cap:1024;
  while(n<=(size_t)idx)n*=2;
  CellVal *p=realloc(rbuf,n*sizeof(CellVal));
  if(!p)cp_fail("RBUF_ALLOC");
  memset(p+rbuf_cap,0,(n-rbuf_cap)*sizeof(CellVal));
  rbuf=p;rbuf_cap=n;
 }
 if(rbuf_high<=(size_t)idx)rbuf_high=(size_t)idx+1;
 cell_set_ratio(&rbuf[idx],b->ratio);
 out->ratio=cp_copy_ratio(r,b->ratio);out->h=b->h;out->event=b->event;
}
void rt_rclear(Value *out,cp_region *r,const Value *a){
 (void)r;
 long n=scalar(a);
 if(n<0)cp_fail("RBUF_RANGE");
 for(size_t i=(size_t)n;i<rbuf_high;i++)cell_clear(&rbuf[i]);
 if((size_t)n<rbuf_high)rbuf_high=(size_t)n;
 out->ratio=cp_small(0);
}
void rt_rnum(Value *out,cp_region *r,const Value *a){
 out->ratio=cp_numerator(r,a->ratio);
}
void rt_rden(Value *out,cp_region *r,const Value *a){
 if(!a->ratio.big){ out->ratio=cp_small(1); return; }
 mpq_ptr q=cp_alloc(r);
 mpz_set(mpq_numref(q),mpq_denref(a->ratio.big));
 out->ratio=cp_pack(q);
}
static FILE *get_stream(long h){
 if(h==0)return stdin;
 if(h<1||h>=32||!file_handles[h])cp_fail("INVALID_FILE_HANDLE");
 return file_handles[h];
}
static cp_ratio parse_rational_stream(cp_region *r,FILE *fp,const char *eof_err){
 int ch;
 do { ch=fgetc(fp); } while(ch!=EOF && isspace(ch));
 if(ch==EOF)cp_fail(eof_err);
 size_t cap=128,len=0;
 char *buf=malloc(cap);
 if(!buf)cp_fail("STREAM_ALLOC");
 while(ch!=EOF && !isspace(ch)){
  if(len+1>=cap){
   cap*=2;
   char *nb=realloc(buf,cap);
   if(!nb){free(buf);cp_fail("STREAM_ALLOC");}
   buf=nb;
  }
  buf[len++]=(char)ch;
  ch=fgetc(fp);
 }
 buf[len]='\0';
 // Validate exact rational syntax: optional +/-, digits, optional / followed by optional +/- and digits.
 char *slash=strchr(buf,'/');
 const char *p=buf;
 if(*p=='-'||*p=='+')++p;
 if(!isdigit((unsigned char)*p)){free(buf);cp_fail("STREAM_RATIONAL");}
 while(isdigit((unsigned char)*p))++p;
 if(slash){
  if(p!=slash){free(buf);cp_fail("STREAM_RATIONAL");}
  ++p;
  if(*p=='-'||*p=='+')++p;
  if(!isdigit((unsigned char)*p)){free(buf);cp_fail("STREAM_RATIONAL");}
  while(isdigit((unsigned char)*p))++p;
 }
 if(*p!='\0'){free(buf);cp_fail("STREAM_RATIONAL");}
 mpq_ptr q=cp_alloc(r);
 if(mpq_set_str(q,buf,10)!=0){free(buf);cp_fail("STREAM_RATIONAL");}
 free(buf);
 if(mpz_sgn(mpq_denref(q))==0)cp_fail("DIV_BY_ZERO");
 mpq_canonicalize(q);
 return cp_pack(q);
}
static long consumed;
void rt_input_offset(Value*out,cp_region*r){
 (void)r;out->ratio=cp_small(consumed);
}
void rt_receive(Value*out,cp_region*r,const Value*a){
 (void)a;
 cp_ratio v=parse_rational_stream(r,stdin,"STREAM_EOF");
 if(consumed==LONG_MAX)cp_fail("STREAM_LENGTH");
 ++consumed;out->ratio=v;
}
void rt_argc(Value *out,cp_region *r){
 (void)r;out->ratio=cp_small((long)arguments.argc);
}
void rt_arg_byte(Value *out,cp_region *r,const Value *a,const Value *b){
 (void)r;
 long ai=scalar(a),bi=scalar(b);
 if(ai<0||ai>=arguments.argc||bi<0){ out->ratio=cp_small(-1); return; }
 const char *s=arguments.argv[ai];
 size_t len=strlen(s);
 if((size_t)bi>len){ out->ratio=cp_small(-1); return; }
 out->ratio=cp_small((unsigned char)s[bi]);
}
void rt_open_file(Value *out,cp_region *r,const Value *a){
 (void)r;
 long ai=scalar(a);
 if(ai<1||ai>=arguments.argc){ out->ratio=cp_small(-1); return; }
 for(int h=1;h<32;h++){
  if(!file_handles[h]){
   FILE *fp=fopen(arguments.argv[ai],"rb");
   if(!fp){ out->ratio=cp_small(-1); return; }
   file_handles[h]=fp;
   out->ratio=cp_small(h);
   return;
  }
 }
 out->ratio=cp_small(-1);
}
void rt_close_file(Value *out,cp_region *r,const Value *a){
 (void)r;
 long h=scalar(a);
 if(h>=1&&h<32&&file_handles[h]){ fclose(file_handles[h]); file_handles[h]=NULL; }
 out->ratio=cp_small(0);
}
void rt_read_byte(Value *out,cp_region *r,const Value *a){
 (void)r;
 FILE *fp=get_stream(scalar(a));
 int ch=fgetc(fp);
 out->ratio=cp_small(ch==EOF?-1:ch);
}
void rt_unread_byte(Value *out,cp_region *r,const Value *a,const Value *b){
 (void)r;
 FILE *fp=get_stream(scalar(a));
 long ch=scalar(b);
 if(ch>=0&&ch<=255)ungetc((int)ch,fp);
 out->ratio=cp_small(0);
}
void rt_read_ratio(Value *out,cp_region *r,const Value *a){
 FILE *fp=get_stream(scalar(a));
 out->ratio=parse_rational_stream(r,fp,"STREAM_EOF");
}
void rt_put_byte(Value *out,cp_region *r,const Value *a){
 (void)r;
 long b=scalar(a);
 if(b<0||b>255)cp_fail("INVALID_BYTE");
 FILE *s=tx.active?tx.stream:stdout;
 fputc((int)b,s);
 out->ratio=cp_small(0);
}
void rt_eput_byte(Value *out,cp_region *r,const Value *a){
 (void)r;
 long b=scalar(a);
 if(b<0||b>255)cp_fail("INVALID_BYTE");
 fputc((int)b,stderr);
 out->ratio=cp_small(0);
}
void rt_print_raw(Value *out,cp_region *r,const Value *a){
 (void)r;
 FILE *s=tx.active?tx.stream:stdout;
 if(a->ratio.big)mpq_out_str(s,10,a->ratio.big);
 else fprintf(s,"%ld",a->ratio.small);
 out->ratio=cp_small(0);
}
void rt_eprint_raw(Value *out,cp_region *r,const Value *a){
 (void)r;
 if(a->ratio.big)mpq_out_str(stderr,10,a->ratio.big);
 else fprintf(stderr,"%ld",a->ratio.small);
 out->ratio=cp_small(0);
}
void rt_halt(Value *out,cp_region *r,const Value *a){
 (void)out;(void)r;
 long code=scalar(a);
 if(code<0||code>255)cp_fail("INVALID_EXIT_STATUS");
 fflush(stdout);fflush(stderr);
 while(cp_top)cp_close(cp_top);
 relspace_cleanup();
 storage_cleanup();
 free(tx.log);history_reset(0);free(nodes);free(events);
 cp_report();
 exit((int)code);
}
void rt_syncout(Value*out,cp_region*r,const Value*a){
 (void)r;(void)a;if(fflush(stdout))cp_fail("STREAM_OUTPUT");out->ratio=cp_small(0);
}
static void storage_cleanup(void){
 for(size_t i=0;i<high;i++)
  for(size_t j=0;j<32;j++)cell_clear(&table[i][j]);
 free(table);table=NULL;capacity=high=0;
 for(size_t i=0;i<rbuf_high;i++)cell_clear(&rbuf[i]);
 free(rbuf);rbuf=NULL;rbuf_cap=rbuf_high=0;
 for(int h=1;h<32;h++)if(file_handles[h]){fclose(file_handles[h]);file_handles[h]=NULL;}
}
#include "relspace.h"
