// Single-threaded, per-process DTBR transactions. Undo keys are stable across
// table reallocations. No cell address is retained in the undo log.
#include <setjmp.h>
typedef struct {size_t row,col; long old;} Undo;
static struct {
    int active;
    size_t count,cap,watermark,history,event_mark;
    Event *event_copy;
    Undo *log;
    long (*oracle)[32];
    size_t *head_copy;
    int audited;
    FILE *stream;
    char *text;
    size_t length;
    cp_region *base;
    jmp_buf escape;
} tx;
static void begin_tx(void){
    if(tx.active)cp_fail("NESTED_TRANSACTION");
    tx.event_mark=last_event;tx.history=used;tx.base=cp_top;tx.count=0;tx.watermark=high;
    tx.audited=getenv("CPRIME_VERIFY_UNDO")!=NULL;
    if(tx.audited){
        if(last_event){
            tx.event_copy=malloc(last_event*sizeof(Event));
            if(!tx.event_copy)cp_fail("UNDO_ORACLE_ALLOC");
            memcpy(tx.event_copy,events+1,last_event*sizeof(Event));
        }
        tx.head_copy=malloc(sizeof heads);
        if(!tx.head_copy)cp_fail("UNDO_ORACLE_ALLOC");
        memcpy(tx.head_copy,heads,sizeof heads);
    }
    if(tx.audited && high){
        tx.oracle=malloc(high*sizeof(*table));
        if(!tx.oracle)cp_fail("UNDO_ORACLE_ALLOC");
        memcpy(tx.oracle,table,high*sizeof(*table));
    }
    tx.text=NULL;tx.length=0;
    tx.stream=open_memstream(&tx.text,&tx.length);
    if(!tx.stream)cp_fail("UNDO_STREAM_ALLOC");
    tx.active=1;
}
static void remember(size_t row,size_t col,long old){
    if(tx.count==tx.cap){
        size_t n=tx.cap?2*tx.cap:256;
        if(n<=tx.cap || n>SIZE_MAX/sizeof(Undo))cp_fail("UNDO_LIMIT");
        Undo *tmp=realloc(tx.log,n*sizeof(Undo));
        if(!tmp)cp_fail("UNDO_ALLOC");
        tx.log=tmp;tx.cap=n;
    }
    tx.log[tx.count++]=(Undo){row,col,old};
}
static void rollback_tx(void){
    if(!tx.active)return;
    tx.active=0;
    while(tx.count){
        Undo u=tx.log[--tx.count];
        table[u.row][u.col]=u.old;
    }
    if(last_event>tx.event_mark)
        memset(events+tx.event_mark+1,0,(last_event-tx.event_mark)*sizeof(Event));
    last_event=tx.event_mark;
    history_reset(tx.history);
    if(tx.audited && last_event && memcmp(tx.event_copy,events+1,last_event*sizeof(Event)))abort();
    if(tx.audited){
        if(used!=tx.history || memcmp(tx.head_copy,heads,sizeof heads))abort();
        if(tx.watermark && memcmp(tx.oracle,table,tx.watermark*sizeof(*table)))abort();
        for(size_t i=tx.watermark;i<high;i++)
            for(size_t j=0;j<32;j++)if(table[i][j])abort();
        fputs("UNDO_VERIFIED\n",stderr);
    }
    high=tx.watermark;
    free(tx.event_copy);tx.event_copy=NULL;free(tx.head_copy);tx.head_copy=NULL;free(tx.oracle);tx.oracle=NULL;
    if(tx.stream)fclose(tx.stream);
    tx.stream=NULL;free(tx.text);tx.text=NULL;
}
static void publish_tx(void){
    int bad=ferror(tx.stream);
    if(fclose(tx.stream))bad=1;
    tx.stream=NULL;
    if(bad)cp_fail("TX_OUTPUT");
    tx.active=0;tx.count=0;
    free(tx.event_copy);tx.event_copy=NULL;free(tx.head_copy);tx.head_copy=NULL;free(tx.oracle);tx.oracle=NULL;
    if(tx.length && fwrite(tx.text,1,tx.length,stdout)!=tx.length)cp_fail("PUBLISH_IO");
    free(tx.text);tx.text=NULL;
}
static _Noreturn void growth_abort(void){
    if(!tx.active)cp_fail("FRACTION_WIDTH");
    while(cp_top!=tx.base)cp_close(cp_top);
    longjmp(tx.escape,22);
}
void rt_guard(const Value *status){
    if(!tx.active)return;
    if(status->ratio.big)cp_fail("INVALID_TRANSACTION_STATUS");
    long s=status->ratio.small;
    if(s==1)return;
    if(s!=0 && s!=-1 && s!=-2)cp_fail("INVALID_TRANSACTION_STATUS");
    while(cp_top!=tx.base)cp_close(cp_top);
    longjmp(tx.escape,s==0?20:(s==-1?21:22));
}
typedef void (*Body)(Value *,cp_region *,const Value **);
void rt_atomic(Value *out,cp_region *owner,const Value **args,Body body){
    begin_tx();
    switch(setjmp(tx.escape)){
    case 0:
        body(out,owner,args);
        rt_guard(out);
        publish_tx();
        break;
    case 20:rollback_tx();out->h=0;out->ratio=cp_small(0);break;
    case 22:rollback_tx();out->h=0;out->ratio=cp_small(-2);break;
    case 21:rollback_tx();out->h=0;out->ratio=cp_small(-1);break;
    default:abort();
    }
}
extern int cprime_entry(Value *,cp_region *,const Value **);
extern const int cp_program_atomic;
static int run_program(void){
    if(!cp_program_atomic)return cprime_entry(NULL,NULL,NULL);
    begin_tx();
    switch(setjmp(tx.escape)){
    case 0:{
        int status=cprime_entry(NULL,NULL,NULL);
        if(status)rollback_tx();else publish_tx();
        return status;
    }
    case 20:rollback_tx();return 20;
    case 22:rollback_tx();return 22;
    case 21:rollback_tx();return 21;
    default:abort();
    }
}
