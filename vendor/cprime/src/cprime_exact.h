#ifndef CPRIME_EXACT_H
#define CPRIME_EXACT_H
#include <stdio.h>
#include <gmp.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

_Static_assert(sizeof(long)==8, "LP64 required");
typedef struct cp_page {
    struct cp_page *next;
    size_t used;
    mpq_t slots[4];
} cp_page;
typedef struct cp_region { cp_page *head; struct cp_region *parent; } cp_region;
typedef struct { long small; mpq_srcptr big; } cp_ratio;
typedef struct { cp_ratio count, tick; } cp_measure;
typedef struct { int argc; char **argv; } cp_env;
static _Thread_local cp_region *cp_top;
#ifdef CP_STATS
static int stats_enabled;
static _Thread_local size_t pages, peak_pages, limb_bytes, peak_limbs;
static void *limb_alloc(size_t n) {
    void *p=malloc(n); if(!p) abort();
    limb_bytes+=n; if(limb_bytes>peak_limbs) peak_limbs=limb_bytes; return p;
}
static void *limb_resize(void *p,size_t old,size_t n) {
    p=realloc(p,n); if(!p) abort(); limb_bytes=limb_bytes-old+n;
    if(limb_bytes>peak_limbs) peak_limbs=limb_bytes;
    return p;
}
static void limb_free(void *p,size_t n) { limb_bytes-=n; free(p); }
static void cp_report(void) {
    if(!stats_enabled) return;
    fprintf(stderr,"live_pages=%zu peak_pages=%zu live_limb_bytes=%zu peak_limb_bytes=%zu\n",
            pages,peak_pages,limb_bytes,peak_limbs);
}
static void cp_start(void) {
    const char *setting=getenv("CPRIME_STATS");
    stats_enabled=setting && setting[0]=='1' && !setting[1];
    if(stats_enabled) mp_set_memory_functions(limb_alloc,limb_resize,limb_free);
}
#else
static inline void cp_report(void) {}
static inline void cp_start(void) {}
#endif
static void cp_open(cp_region *r) { r->parent=cp_top; r->head=NULL; cp_top=r; }
static void cp_clear(cp_region *r) {
    while(r->head) {
        cp_page *p=r->head; r->head=p->next;
        for(size_t i=0;i<p->used;i++) mpq_clear(p->slots[i]);
        free(p);
#ifdef CP_STATS
        --pages;
#endif
    }
}
static void cp_close(cp_region *r) {
    if(cp_top!=r) abort();
    cp_top=r->parent; cp_clear(r);
}
static _Noreturn void cp_fail(const char *code) {
#ifdef CP_ABORT_TRANSACTION
    CP_ABORT_TRANSACTION();
#endif
    while(cp_top) cp_close(cp_top);
    fflush(stdout); fprintf(stderr,"%s\n",code); cp_report(); exit(2);
}
static mpq_ptr cp_alloc(cp_region *r) {
    if(!r->head || r->head->used==4) {
        cp_page *p=malloc(sizeof *p); if(!p) cp_fail("OUT_OF_MEMORY");
        p->used=0; p->next=r->head; r->head=p;
#ifdef CP_STATS
        if(++pages>peak_pages) peak_pages=pages;
#endif
    }
    mpq_ptr q=r->head->slots[r->head->used++]; mpq_init(q); return q;
}
static inline cp_ratio cp_small(long n) { return (cp_ratio){n,NULL}; }
static cp_ratio cp_pack(mpq_srcptr q) {
    if(!mpz_cmp_ui(mpq_denref(q),1) && mpz_fits_slong_p(mpq_numref(q)))
        return cp_small(mpz_get_si(mpq_numref(q)));
    return (cp_ratio){0,q};
}
static mpq_srcptr cp_as_q(cp_region *r,cp_ratio x) {
    if(x.big) return x.big;
    mpq_ptr q=cp_alloc(r); mpq_set_si(q,x.small,1); return q;
}
static cp_ratio cp_copy_ratio(cp_region *r,cp_ratio x) {
    if(!x.big) return x;
    mpq_ptr q=cp_alloc(r); mpq_set(q,x.big); return (cp_ratio){0,q};
}
static inline cp_measure cp_copy_measure(cp_region *r,cp_measure x) {
    cp_ratio n=cp_copy_ratio(r,x.count), u=cp_copy_ratio(r,x.tick);
    return (cp_measure){n,u};
}
static inline int cp_copy_bool(cp_region *r,int x) { (void)r;return x; }
// Copy before retiring old storage, including when src borrows from dst.
#define CP_SAVE(tag,type) static inline type cp_save_##tag(cp_region *dst,type x) { \
    cp_region tmp; cp_open(&tmp); type y=cp_copy_##tag(&tmp,x); cp_clear(dst); \
    dst->head=tmp.head; tmp.head=NULL; cp_close(&tmp); return y; }
CP_SAVE(ratio,cp_ratio)
CP_SAVE(measure,cp_measure)
CP_SAVE(bool,int)
#undef CP_SAVE
static cp_ratio cp_literal(cp_region *r,const char *s) {
    mpq_ptr q=cp_alloc(r); if(mpz_set_str(mpq_numref(q),s,10)) cp_fail("INVALID_INTEGER");
    return cp_pack(q);
}
#define CP_BIN(op) static inline cp_ratio cp_##op(cp_region *r,cp_ratio a,cp_ratio b) { \
    long n; if(!a.big && !b.big && !__builtin_##op##_overflow(a.small,b.small,&n)) return cp_small(n); \
    mpq_srcptr l=cp_as_q(r,a),h=cp_as_q(r,b); mpq_ptr q=cp_alloc(r); mpq_##op(q,l,h); return cp_pack(q); }
CP_BIN(add)
CP_BIN(sub)
CP_BIN(mul)
#undef CP_BIN
static inline int cp_sign(cp_ratio x) {return x.big?mpq_sgn(x.big):(x.small>0)-(x.small<0);}
static inline cp_ratio cp_div(cp_region *r,cp_ratio a,cp_ratio b) {
    if(!cp_sign(b)) cp_fail("DIV_BY_ZERO");
    mpq_srcptr l=cp_as_q(r,a),h=cp_as_q(r,b); mpq_ptr q=cp_alloc(r); mpq_div(q,l,h); return cp_pack(q);
}
static inline cp_ratio cp_neg(cp_region *r,cp_ratio a) {return cp_sub(r,cp_small(0),a);}
static inline int cp_cmp(cp_region *r,cp_ratio a,cp_ratio b) {
    if(!a.big && !b.big) return (a.small>b.small)-(a.small<b.small);
    mpq_srcptr l=cp_as_q(r,a),h=cp_as_q(r,b); return mpq_cmp(l,h);
}
static inline int cp_eq(cp_region *r,cp_ratio a,cp_ratio b) {return cp_cmp(r,a,b)==0;}
static inline int cp_lt(cp_region *r,cp_ratio a,cp_ratio b) {return cp_cmp(r,a,b)<0;}
static inline cp_ratio cp_floor(cp_region *r,cp_ratio a) {
    if(!a.big)return a;
    mpq_ptr q=cp_alloc(r);mpz_fdiv_q(mpq_numref(q),mpq_numref(a.big),mpq_denref(a.big));return cp_pack(q);
}
static inline cp_ratio cp_numerator(cp_region *r,cp_ratio a) {
    if(!a.big)return a;
    mpq_ptr q=cp_alloc(r);mpz_set(mpq_numref(q),mpq_numref(a.big));return cp_pack(q);
}
static inline cp_ratio cp_sqrt_exact(cp_region *r,cp_ratio a) {
    mpq_srcptr s=cp_as_q(r,a);
    if(mpq_sgn(s)<0 || !mpz_perfect_square_p(mpq_numref(s)) || !mpz_perfect_square_p(mpq_denref(s)))cp_fail("NO_EXACT_ROOT");
    mpq_ptr q=cp_alloc(r);mpz_sqrt(mpq_numref(q),mpq_numref(s));mpz_sqrt(mpq_denref(q),mpq_denref(s));return cp_pack(q);
}
static inline cp_ratio cp_pick(cp_region *r,int c,cp_ratio a,cp_ratio b) {(void)r;return c?a:b;}
static inline cp_measure cp_ticks(cp_region *r,cp_ratio n,cp_ratio u) {
    (void)r;
    if(n.big && mpz_cmp_ui(mpq_denref(n.big),1))cp_fail("NON_INTEGRAL_COUNT");
    if(cp_sign(u)<=0)cp_fail("NON_POSITIVE_TICK");
    return (cp_measure){n,u};
}
static inline cp_ratio cp_value(cp_region *r,cp_measure m){return cp_mul(r,m.count,m.tick);}
static inline cp_ratio cp_read_tick(cp_region *r,cp_measure m){(void)r;return m.tick;}
static inline cp_measure cp_spend(cp_region *r,cp_measure m) {
    int s=cp_sign(m.count); if(!s)cp_fail("EMPTY_SPEND");
    m.count=cp_sub(r,m.count,cp_small(s));return m;
}
static inline cp_measure cp_refill(cp_region *r,cp_measure m) {m.count=cp_add(r,m.count,cp_small(1));return m;}
static inline cp_ratio cp_arg(cp_region *r,cp_env *env,cp_ratio i) {
    if(i.big || i.small<1 || i.small>=env->argc)cp_fail("INVALID_ARG_INDEX");
    const char *s=env->argv[i.small],*p=s;
    if(*p=='-' || *p=='+')++p;
    if(!*p)cp_fail("INVALID_INTEGER");
    for(;*p;++p) if(*p<'0'||*p>'9')cp_fail("INVALID_INTEGER");
    return cp_literal(r,s+(*s=='+'));
}
static inline void cp_print_ratio(cp_ratio x) {
    if(x.big) {mpq_out_str(stdout,10,x.big); putchar('\n');} else printf("%ld\n",x.small);
}
static inline void cp_print_bool(int x){puts(x?"true":"false");}
#endif
