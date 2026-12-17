// Structural interning. Hashes choose buckets only. Equality checks every field.
typedef struct {mpz_t n,d;const char *op;int type;size_t edge[3],next,bucket;} Node;
// Event zero is reserved for untracked internal and legacy values.
typedef struct {size_t structure,operand[3];} Event;
static Event *events;
static size_t last_event,event_cap;
extern const unsigned long cp_fraction_bits;
static _Noreturn void growth_abort(void);
static void record(Value *out,size_t structure,const Value *x,const Value *y,const Value *z){
 if(last_event+1>=event_cap){
  size_t n=event_cap?event_cap*2:256;
  if(n<=event_cap || n>SIZE_MAX/sizeof(Event))cp_fail("EVENT_LIMIT");
  Event *t=realloc(events,n*sizeof(Event));if(!t)cp_fail("EVENT_ALLOC");
  events=t;event_cap=n;
 }
 events[++last_event]=(Event){structure,{x?x->event:0,y?y->event:0,z?z->event:0}};
 out->h=structure;out->event=last_event;
}
static Node **nodes;
static size_t used,room,heads[65536];
// Optional per-component admission bound. Never rewrite a retained pair.
static size_t component_limit;
static void configure_history(void){
 const char *s=getenv("CPRIME_MAX_COMPONENT_BITS");
 if(!s)return;
 size_t n=0;
 for(;*s;s++){
  if(*s<'0'||*s>'9')cp_fail("INVALID_COMPONENT_LIMIT");
  unsigned digit=(unsigned)(*s-'0');
  if(n>(SIZE_MAX-digit)/10)cp_fail("INVALID_COMPONENT_LIMIT");
  n=n*10+digit;
 }
 if(!n)cp_fail("INVALID_COMPONENT_LIMIT");
 component_limit=n;
}
static void history_reset(size_t mark){
 while(used>mark){
  Node *v=nodes[used--];heads[v->bucket]=v->next;
  mpz_clears(v->n,v->d,NULL);free(v);
 }
}
static void canonical(Node *v,cp_ratio q){
 if(q.big){mpz_set(v->n,mpq_numref(q.big));mpz_set(v->d,mpq_denref(q.big));}
 else mpz_set_si(v->n,q.small);
}
static int same(Node *a,Node *b){
 return !mpz_cmp(a->n,b->n)&&!mpz_cmp(a->d,b->d);
}
void rt_note(Value *out,const char *op,int type,const Value *x,const Value *y,const Value *z){
 Node *v=calloc(1,sizeof *v);if(!v)cp_fail("HISTORY_ALLOC");
 mpz_init(v->n);mpz_init_set_ui(v->d,1);v->type=type;v->op=op;
 v->edge[0]=x?x->h:0;v->edge[1]=y?y->h:0;v->edge[2]=z?z->h:0;
 Node *a=x&&x->h?nodes[x->h]:NULL,*b=y&&y->h?nodes[y->h]:NULL;
 if(type==1)canonical(v,out->ratio);
 if(type==2)mpz_set_ui(v->n,out->boolean);
 if(type==3)canonical(v,out->measure.count);
 if(a && !strcmp(op,"neg")){mpz_neg(v->n,a->n);mpz_set(v->d,a->d);}
 if(a && b){
  if(!strcmp(op,"add")||!strcmp(op,"sub")){
   mpz_mul(v->n,a->n,b->d);
   if(op[0]=='a')mpz_addmul(v->n,b->n,a->d);else mpz_submul(v->n,b->n,a->d);
   mpz_mul(v->d,a->d,b->d);
  }else if(!strcmp(op,"mul")){
   mpz_mul(v->n,a->n,b->n);mpz_mul(v->d,a->d,b->d);
  }else if(!strcmp(op,"div")){
   mpz_mul(v->n,a->n,b->d);mpz_mul(v->d,a->d,b->n);
  }else if(!strcmp(op,"pick")){
   Node *chosen=x->boolean?b:nodes[z->h];mpz_set(v->n,chosen->n);mpz_set(v->d,chosen->d);
  }
 }
 if(component_limit && type==1 &&
    (mpz_sizeinbase(v->n,2)>component_limit || mpz_sizeinbase(v->d,2)>component_limit)){
  mpz_clears(v->n,v->d,NULL);free(v);
  cp_fail("RETAINED_COMPONENT_LIMIT");
 }
 if(type==1 && cp_fraction_bits &&
    (mpz_sizeinbase(v->n,2)>cp_fraction_bits || mpz_sizeinbase(v->d,2)>cp_fraction_bits)){
  mpz_clears(v->n,v->d,NULL);free(v);growth_abort();
 }
 size_t h=type;
 for(const unsigned char *p=(const unsigned char*)op;*p;p++)h=h*131+*p;
 for(int i=0;i<3;i++)h=h*65599+v->edge[i];
 h=(h+mpz_get_ui(v->n)*31+mpz_get_ui(v->d))%65536;
 for(size_t j=heads[h];j;j=nodes[j]->next){
  Node *u=nodes[j];
  if(u->type==type && !strcmp(u->op,op) && !memcmp(v->edge,u->edge,sizeof v->edge) && same(u,v)){
   mpz_clears(v->n,v->d,NULL);free(v);record(out,j,x,y,z);return;
  }
 }
 if(used+1>=room){
  size_t n=room?room*2:256;
  if(n<=room||n>SIZE_MAX/sizeof(Node*))cp_fail("HISTORY_LIMIT");
  Node **t=realloc(nodes,n*sizeof(Node*));if(!t)cp_fail("HISTORY_ALLOC");
  nodes=t;room=n;
 }
 v->next=heads[h];v->bucket=h;nodes[++used]=v;heads[h]=used;record(out,used,x,y,z);
}
static cp_ratio integer_of(cp_region *r,mpz_srcptr n){
 mpq_ptr q=cp_alloc(r);mpz_set(mpq_numref(q),n);return cp_pack(q);
}
void rt_numerator(Value *o,cp_region *r,const Value *x){o->ratio=x->h?integer_of(r,nodes[x->h]->n):cp_numerator(r,x->ratio);}
void rt_denominator(Value *o,cp_region *r,const Value *x){o->ratio=integer_of(r,nodes[x->h]->d);}
void rt_normalize(Value *o,cp_region *r,const Value *x){o->ratio=cp_copy_ratio(r,x->ratio);}
void rt_value_equal(Value *o,cp_region *r,const Value *x,const Value *y){o->boolean=cp_eq(r,x->ratio,y->ratio);}
void rt_representation_equal(Value *o,cp_region *r,const Value *x,const Value *y){(void)r;o->boolean=same(nodes[x->h],nodes[y->h]);}
void rt_construction_equal(Value *o,cp_region *r,const Value *x,const Value *y){(void)r;o->boolean=x->h==y->h;}
void rt_event_id(Value *o,cp_region *r,const Value *x){
 (void)r;o->ratio=cp_small((long)x->event);
}
void rt_construction_id_val(Value *o,cp_region *r,const Value *x){
 (void)r;o->ratio=cp_small((long)x->h);
}
void rt_realization_id_val(Value *o,cp_region *r,const Value *x){
 (void)r;o->ratio=cp_small((long)x->event);
}
void rt_new_construction(Value *o,cp_region *r,const Value *x){
 o->ratio=cp_copy_ratio(r,x->ratio);
}
void rt_event_equal(Value *o,cp_region *r,const Value *x,const Value *y){
 (void)r;o->boolean=x->event==y->event;
}
void rt_history_size(Value *o,cp_region *r){(void)r;o->ratio=cp_small((long)used);}
void rt_origin(Value *o,cp_region *r,const Value *x,const Value *i){
 if(i->ratio.big||i->ratio.small<0||i->ratio.small>2||!x->h)cp_fail("NO_RATIO_OPERAND");
 size_t id=nodes[x->h]->edge[i->ratio.small];
 if(!id||nodes[id]->type!=1)cp_fail("NO_RATIO_OPERAND");
 mpq_ptr q=cp_alloc(r);mpq_set_num(q,nodes[id]->n);mpq_set_den(q,nodes[id]->d);
 mpq_canonicalize(q);o->ratio=cp_pack(q);o->h=id;
 o->event=events[x->event].operand[i->ratio.small];
 if(!o->event || o->event>last_event || events[o->event].structure!=id)cp_fail("EVENT_LINK");
}
void rt_outcome(Value *o){
 if(!o->h)rt_note(o,"rollback",1,NULL,NULL,NULL);
}
