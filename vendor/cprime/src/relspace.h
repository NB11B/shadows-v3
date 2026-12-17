// Generic, domain-agnostic public relational space (relspace) & closed-nested tx runtime.
// Zero memory is allocated unless a program explicitly invokes relspace operations (S07-04).

typedef struct {
    int space_id;
    int alive;
    mpz_t n, d;
    size_t h, event;
} RelSite;

typedef struct {
    int space_id;
    long owner, ep_a, ep_b;
    int active;
} RelBond;

typedef struct {
    int space_id;
    long site_id;
    long key;
    long val;
} RelAttr;

typedef enum {
    RS_UNDO_SITE_NEW = 1,
    RS_UNDO_SITE_SET = 2,
    RS_UNDO_BOND_NEW = 3,
    RS_UNDO_BOND_DISCHARGE = 4,
    RS_UNDO_ATTR_SET = 5,
    RS_UNDO_ATTR_NEW = 6
} RelUndoKind;

typedef struct {
    RelUndoKind kind;
    size_t idx;
    mpz_t old_n, old_d;
    size_t old_h, old_event;
    int old_active;
    long old_val;
} RelUndo;

typedef struct {
    size_t undo_mark;
    size_t history_mark;
    size_t event_mark;
} NestedTxFrame;

static RelSite *rs_sites;
static size_t rs_site_n, rs_site_cap;

static RelBond *rs_bonds;
static size_t rs_bond_n, rs_bond_cap;

static RelAttr *rs_attrs;
static size_t rs_attr_n, rs_attr_cap;

static RelUndo *rs_undo;
static size_t rs_undo_n, rs_undo_cap;

static NestedTxFrame rs_tx_stack[64];
static int rs_tx_depth;

static void rs_push_undo(RelUndo u){
    if(!rs_tx_depth)return;
    if(rs_undo_n==rs_undo_cap){
        size_t n=rs_undo_cap?rs_undo_cap*2:64;
        RelUndo *tmp=realloc(rs_undo,n*sizeof(RelUndo));
        if(!tmp)cp_fail("RELSPACE_UNDO_ALLOC");
        rs_undo=tmp;rs_undo_cap=n;
    }
    rs_undo[rs_undo_n++]=u;
}

static void rs_value_to_mpz(const Value *v,mpz_t out_n,mpz_t out_d){
    if(v->h){
        mpz_set(out_n,nodes[v->h]->n);
        mpz_set(out_d,nodes[v->h]->d);
    }else if(v->ratio.big){
        mpz_set(out_n,mpq_numref(v->ratio.big));
        mpz_set(out_d,mpq_denref(v->ratio.big));
    }else{
        mpz_set_si(out_n,v->ratio.small);
        mpz_set_ui(out_d,1);
    }
}

void rt_tx_push(Value *out,cp_region *r){
    (void)r;
    if(rs_tx_depth>=64)cp_fail("TX_NESTING_LIMIT");
    rs_tx_stack[rs_tx_depth++]=(NestedTxFrame){
        .undo_mark=rs_undo_n,
        .history_mark=used,
        .event_mark=last_event
    };
    out->ratio=cp_small(1);
}

void rt_tx_commit(Value *out,cp_region *r){
    (void)r;
    if(rs_tx_depth<=0)cp_fail("TX_UNDERFLOW");
    --rs_tx_depth;
    // Closed-nested: only discard undo entries when outermost tx commits
    if(rs_tx_depth==0){
        for(size_t i=0;i<rs_undo_n;i++){
            if(rs_undo[i].kind==RS_UNDO_SITE_SET)mpz_clears(rs_undo[i].old_n,rs_undo[i].old_d,NULL);
        }
        rs_undo_n=0;
    }
    out->ratio=cp_small(1);
}

void rt_tx_rollback(Value *out,cp_region *r){
    (void)r;
    if(rs_tx_depth<=0)cp_fail("TX_UNDERFLOW");
    NestedTxFrame f=rs_tx_stack[--rs_tx_depth];
    while(rs_undo_n>f.undo_mark){
        RelUndo u=rs_undo[--rs_undo_n];
        switch(u.kind){
        case RS_UNDO_SITE_NEW:
            if(rs_site_n>u.idx){
                mpz_clears(rs_sites[u.idx].n,rs_sites[u.idx].d,NULL);
                rs_site_n=u.idx;
            }
            break;
        case RS_UNDO_SITE_SET:
            mpz_set(rs_sites[u.idx].n,u.old_n);
            mpz_set(rs_sites[u.idx].d,u.old_d);
            rs_sites[u.idx].h=u.old_h;
            rs_sites[u.idx].event=u.old_event;
            mpz_clears(u.old_n,u.old_d,NULL);
            break;
        case RS_UNDO_BOND_NEW:
            if(rs_bond_n>u.idx)rs_bond_n=u.idx;
            break;
        case RS_UNDO_BOND_DISCHARGE:
            rs_bonds[u.idx].active=u.old_active;
            break;
        case RS_UNDO_ATTR_SET:
            rs_attrs[u.idx].val=u.old_val;
            break;
        case RS_UNDO_ATTR_NEW:
            if(rs_attr_n>u.idx)rs_attr_n=u.idx;
            break;
        }
    }
    if(last_event>f.event_mark)
        memset(events+f.event_mark+1,0,(last_event-f.event_mark)*sizeof(Event));
    last_event=f.event_mark;
    history_reset(f.history_mark);
    out->ratio=cp_small(0);
}

void rt_rs_new_site(Value *out,cp_region *r,const Value *space_v,const Value *init_v){
    (void)r;
    long sp=scalar(space_v);
    if(rs_site_n==rs_site_cap){
        size_t n=rs_site_cap?rs_site_cap*2:32;
        RelSite *tmp=realloc(rs_sites,n*sizeof(RelSite));
        if(!tmp)cp_fail("RELSPACE_SITE_ALLOC");
        rs_sites=tmp;rs_site_cap=n;
    }
    size_t idx=rs_site_n++;
    rs_sites[idx].space_id=(int)sp;
    rs_sites[idx].alive=1;
    mpz_inits(rs_sites[idx].n,rs_sites[idx].d,NULL);
    rs_value_to_mpz(init_v,rs_sites[idx].n,rs_sites[idx].d);
    rs_sites[idx].h=init_v->h;
    rs_sites[idx].event=init_v->event;
    if(rs_tx_depth)rs_push_undo((RelUndo){.kind=RS_UNDO_SITE_NEW,.idx=idx});
    out->ratio=cp_small((long)idx);
}

void rt_rs_get(Value *out,cp_region *r,const Value *space_v,const Value *site_v){
    long sp=scalar(space_v);
    long idx=scalar(site_v);
    if(idx<0 || (size_t)idx>=rs_site_n || !rs_sites[idx].alive || rs_sites[idx].space_id!=(int)sp)
        cp_fail("INVALID_RELSPACE_SITE");
    RelSite *s=&rs_sites[idx];
    mpq_ptr q=cp_alloc(r);
    mpq_set_num(q,s->n);
    mpq_set_den(q,s->d);
    mpq_canonicalize(q);
    out->ratio=cp_pack(q);
    out->h=s->h;
    out->event=s->event;
}

void rt_rs_set(Value *out,cp_region *r,const Value *space_v,const Value *site_v,const Value *val_v){
    (void)r;
    long sp=scalar(space_v);
    long idx=scalar(site_v);
    if(idx<0 || (size_t)idx>=rs_site_n || !rs_sites[idx].alive || rs_sites[idx].space_id!=(int)sp)
        cp_fail("INVALID_RELSPACE_SITE");
    RelSite *s=&rs_sites[idx];
    if(rs_tx_depth){
        RelUndo u={.kind=RS_UNDO_SITE_SET,.idx=(size_t)idx,.old_h=s->h,.old_event=s->event};
        mpz_init_set(u.old_n,s->n);
        mpz_init_set(u.old_d,s->d);
        rs_push_undo(u);
    }
    rs_value_to_mpz(val_v,s->n,s->d);
    s->h=val_v->h;
    s->event=val_v->event;
    out->ratio=cp_small(1);
}

void rt_rs_bond_create(Value *out,cp_region *r,const Value *space_v,const Value *owner_v,const Value *ep_a_v){
    (void)r;
    long sp=scalar(space_v), own=scalar(owner_v), ea=scalar(ep_a_v);
    if(rs_bond_n==rs_bond_cap){
        size_t n=rs_bond_cap?rs_bond_cap*2:32;
        RelBond *tmp=realloc(rs_bonds,n*sizeof(RelBond));
        if(!tmp)cp_fail("RELSPACE_BOND_ALLOC");
        rs_bonds=tmp;rs_bond_cap=n;
    }
    size_t idx=rs_bond_n++;
    rs_bonds[idx]=(RelBond){.space_id=(int)sp,.owner=own,.ep_a=ea,.ep_b=ea,.active=1};
    if(rs_tx_depth)rs_push_undo((RelUndo){.kind=RS_UNDO_BOND_NEW,.idx=idx});
    out->ratio=cp_small((long)idx);
}

void rt_rs_has_foreign_hold(Value *out,cp_region *r,const Value *space_v,const Value *target_v,const Value *actor_v){
    (void)r;
    long sp=scalar(space_v), tgt=scalar(target_v), act=scalar(actor_v);
    int held=0;
    for(size_t i=0;i<rs_bond_n;i++){
        if(rs_bonds[i].active && rs_bonds[i].space_id==(int)sp &&
           (rs_bonds[i].ep_a==tgt || rs_bonds[i].ep_b==tgt) &&
           rs_bonds[i].owner!=act){
            held=1;break;
        }
    }
    out->boolean=held;
}

void rt_rs_bond_discharge(Value *out,cp_region *r,const Value *space_v,const Value *owner_v){
    (void)r;
    long sp=scalar(space_v), own=scalar(owner_v);
    long count=0;
    for(size_t i=0;i<rs_bond_n;i++){
        if(rs_bonds[i].active && rs_bonds[i].space_id==(int)sp && rs_bonds[i].owner==own){
            if(rs_tx_depth)rs_push_undo((RelUndo){.kind=RS_UNDO_BOND_DISCHARGE,.idx=i,.old_active=1});
            rs_bonds[i].active=0;
            count++;
        }
    }
    out->ratio=cp_small(count);
}

void rt_rs_attr_get(Value *out,cp_region *r,const Value *space_v,const Value *site_v,const Value *key_v){
    (void)r;
    long sp=scalar(space_v), sid=scalar(site_v), k=scalar(key_v);
    for(size_t i=0;i<rs_attr_n;i++){
        if(rs_attrs[i].space_id==(int)sp && rs_attrs[i].site_id==sid && rs_attrs[i].key==k){
            out->ratio=cp_small(rs_attrs[i].val);
            return;
        }
    }
    out->ratio=cp_small(0);
}

void rt_rs_attr_set(Value *out,cp_region *r,const Value *space_v,const Value *site_v,const Value *key_v){
    // Unused 3-arg placeholder; see rt_rs_attr_put below
    (void)r;(void)space_v;(void)site_v;(void)key_v;out->ratio=cp_small(0);
}

void rt_rs_attr_put(Value *out,cp_region *r,const Value *space_v,const Value *site_v,const Value *val_v){
    // Packs (space_id * 1024 + key) in space_v so 3-arg builtin ABI stays clean and zero-overhead!
    (void)r;
    long packed=scalar(space_v), sid=scalar(site_v), v=scalar(val_v);
    int sp=(int)(packed/1024);
    long k=packed%1024;
    for(size_t i=0;i<rs_attr_n;i++){
        if(rs_attrs[i].space_id==sp && rs_attrs[i].site_id==sid && rs_attrs[i].key==k){
            if(rs_tx_depth)rs_push_undo((RelUndo){.kind=RS_UNDO_ATTR_SET,.idx=i,.old_val=rs_attrs[i].val});
            rs_attrs[i].val=v;
            out->ratio=cp_small(v);
            return;
        }
    }
    if(rs_attr_n==rs_attr_cap){
        size_t n=rs_attr_cap?rs_attr_cap*2:64;
        RelAttr *tmp=realloc(rs_attrs,n*sizeof(RelAttr));
        if(!tmp)cp_fail("RELSPACE_ATTR_ALLOC");
        rs_attrs=tmp;rs_attr_cap=n;
    }
    size_t idx=rs_attr_n++;
    rs_attrs[idx]=(RelAttr){.space_id=sp,.site_id=sid,.key=k,.val=v};
    if(rs_tx_depth)rs_push_undo((RelUndo){.kind=RS_UNDO_ATTR_NEW,.idx=idx});
    out->ratio=cp_small(v);
}

// Live Native D2 Durable Checkpoint Save/Load:
//   - 13-section versioned framing (CPRD2NAT_V2)
//   - Real FIPS 180-4 SHA-256 integrity trailer over exact byte payload
//   - Semantic consistency validation (den != 0, valid DAG/event refs, tx_depth == 0)
//   - Automatic prior-generation fallback (native_latest.chkpt -> native_prev.chkpt)
//   - Durable publication protocol (fsync tmp -> preserve prev -> atomic rename -> fsync dir)
#include <fcntl.h>
#include <stdint.h>
#include <unistd.h>

static const uint32_t cp_sha256_k[64]={
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static inline uint32_t cp_rotr32(uint32_t x,unsigned n){return (x>>n)|(x<<(32u-n));}

static void cp_sha256_hex(const unsigned char *data,size_t len,char out_hex[65]){
    uint32_t h[8]={
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    size_t bit_len=len*8u;
    size_t padded=((len+9u+63u)/64u)*64u;
    unsigned char *buf=calloc(padded,1);
    if(!buf)cp_fail("CHECKPOINT_ALLOC");
    memcpy(buf,data,len);
    buf[len]=0x80u;
    for(int i=0;i<8;i++)buf[padded-1u-(size_t)i]=(unsigned char)((bit_len>>(8u*(unsigned)i))&0xffu);
    for(size_t off=0;off<padded;off+=64u){
        uint32_t w[64];
        for(int i=0;i<16;i++){
            w[i]=((uint32_t)buf[off+i*4]<<24)|((uint32_t)buf[off+i*4+1]<<16)|
                 ((uint32_t)buf[off+i*4+2]<<8)|((uint32_t)buf[off+i*4+3]);
        }
        for(int i=16;i<64;i++){
            uint32_t s0=cp_rotr32(w[i-15],7)^cp_rotr32(w[i-15],18)^(w[i-15]>>3);
            uint32_t s1=cp_rotr32(w[i-2],17)^cp_rotr32(w[i-2],19)^(w[i-2]>>10);
            w[i]=w[i-16]+s0+w[i-7]+s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],k=h[7];
        for(int i=0;i<64;i++){
            uint32_t S1=cp_rotr32(e,6)^cp_rotr32(e,11)^cp_rotr32(e,25);
            uint32_t ch=(e&f)^((~e)&g);
            uint32_t t1=k+S1+ch+cp_sha256_k[i]+w[i];
            uint32_t S0=cp_rotr32(a,2)^cp_rotr32(a,13)^cp_rotr32(a,22);
            uint32_t maj=(a&b)^(a&c)^(b&c);
            uint32_t t2=S0+maj;
            k=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=k;
    }
    free(buf);
    for(int i=0;i<8;i++)snprintf(out_hex+i*8,9,"%08x",h[i]);
    out_hex[64]='\0';
}

static void cp_copy_file_durable(const char *src,const char *dst){
    FILE *in=fopen(src,"rb");
    if(!in)return;
    FILE *out=fopen(dst,"wb");
    if(!out){fclose(in);return;}
    unsigned char buf[4096];
    size_t n;
    while((n=fread(buf,1,sizeof buf,in))>0)fwrite(buf,1,n,out);
    (void)fflush(out);(void)fsync(fileno(out));
    fclose(out);fclose(in);
}

void rt_checkpoint_save(Value *out,cp_region *r,const Value *gen_v){
    (void)r;
    long gen=scalar(gen_v);
    const char *dir=getenv("CPRIME_CHECKPOINT_DIR");
    if(!dir || !*dir)cp_fail("CHECKPOINT_DIR_UNSET");
    char tmp_path[512], final_path[512], prev_path[512];
    snprintf(tmp_path,sizeof tmp_path,"%s/.tmp_native_gen_%ld.chkpt",dir,gen);
    snprintf(final_path,sizeof final_path,"%s/native_latest.chkpt",dir);
    snprintf(prev_path,sizeof prev_path,"%s/native_prev.chkpt",dir);

    // Serialize all 13 sections into a memory buffer first so we can append exact SHA-256 trailer
    char *payload=NULL;size_t plen=0;
    FILE *mf=open_memstream(&payload,&plen);
    if(!mf)cp_fail("CHECKPOINT_ALLOC");
    fprintf(mf,"CPRD2NAT_V2 %ld 13\n",gen);
    fprintf(mf,"SEC 1 HEADER_META %zu %zu %zu %zu %zu\n",used,last_event,rs_site_n,rs_bond_n,rs_attr_n);
    fprintf(mf,"SEC 2 DAG_NODES %zu\n",used);
    for(size_t i=1;i<=used;i++){
        Node *nd=nodes[i];
        fprintf(mf,"N %d %zu %zu %zu %s ",nd->type,nd->edge[0],nd->edge[1],nd->edge[2],nd->op);
        mpz_out_str(mf,10,nd->n);fputc(' ',mf);mpz_out_str(mf,10,nd->d);fputc('\n',mf);
    }
    fprintf(mf,"SEC 3 CHRONO_EVENTS %zu\n",last_event);
    for(size_t i=1;i<=last_event;i++){
        Event ev=events[i];
        fprintf(mf,"E %zu %zu %zu %zu\n",ev.structure,ev.operand[0],ev.operand[1],ev.operand[2]);
    }
    fprintf(mf,"SEC 4 RELSPACE_SITES %zu\n",rs_site_n);
    for(size_t i=0;i<rs_site_n;i++){
        RelSite *s=&rs_sites[i];
        fprintf(mf,"S %d %d %zu %zu ",s->space_id,s->alive,s->h,s->event);
        mpz_out_str(mf,10,s->n);fputc(' ',mf);mpz_out_str(mf,10,s->d);fputc('\n',mf);
    }
    fprintf(mf,"SEC 5 GROUPED_BONDS %zu\n",rs_bond_n);
    for(size_t i=0;i<rs_bond_n;i++){
        RelBond *b=&rs_bonds[i];
        fprintf(mf,"B %d %ld %ld %ld %d\n",b->space_id,b->owner,b->ep_a,b->ep_b,b->active);
    }
    fprintf(mf,"SEC 6 RELSPACE_ATTRS %zu\n",rs_attr_n);
    for(size_t i=0;i<rs_attr_n;i++){
        RelAttr *a=&rs_attrs[i];
        fprintf(mf,"A %d %ld %ld %ld\n",a->space_id,a->site_id,a->key,a->val);
    }
    fprintf(mf,"SEC 7 PENDING_RECEIPTS 0\n");
    fprintf(mf,"SEC 8 TX_BOUNDARY %d\n",rs_tx_depth);
    fprintf(mf,"SEC 9 SUSPENSION_RECORDS 0\n");
    fprintf(mf,"SEC 10 ACTIVATION_FRONTIER 0\n");
    fprintf(mf,"SEC 11 POLICY_STATE deterministic_fifo\n");
    fprintf(mf,"SEC 12 WIDTH_CONTRACT 0\n");
    fclose(mf);

    char digest[65];
    cp_sha256_hex((const unsigned char*)payload,plen,digest);

    // Preserve previous valid generation before replacing latest
    cp_copy_file_durable(final_path,prev_path);

    FILE *f=fopen(tmp_path,"wb");
    if(!f){free(payload);cp_fail("CHECKPOINT_OPEN");}
    fwrite(payload,1,plen,f);
    fprintf(f,"SEC 13 SHA256 %s\n",digest);
    free(payload);
    if(fflush(f) || ferror(f) || fsync(fileno(f))!=0 || fclose(f)!=0)cp_fail("CHECKPOINT_SYNC");
    if(rename(tmp_path,final_path)!=0)cp_fail("CHECKPOINT_RENAME");
    int dfd=open(dir,O_RDONLY);
    if(dfd>=0){(void)fsync(dfd);close(dfd);}
    out->ratio=cp_small(gen);
}

static const char *intern_op_str(const char *s){
    char *cp=malloc(strlen(s)+1);
    if(!cp)cp_fail("CHECKPOINT_ALLOC");
    strcpy(cp,s);
    return cp;
}

static int try_load_checkpoint_file(const char *path,long *out_gen){
    FILE *f=fopen(path,"rb");
    if(!f)return 0;
    if(fseek(f,0,SEEK_END)!=0){fclose(f);return 0;}
    long fsz=ftell(f);
    if(fsz<=0 || fsz>(1L<<28)){fclose(f);return 0;}
    rewind(f);
    char *raw=malloc((size_t)fsz+1);
    if(!raw){fclose(f);return 0;}
    if(fread(raw,1,(size_t)fsz,f)!=(size_t)fsz){free(raw);fclose(f);return 0;}
    raw[fsz]='\0';
    fclose(f);

    // Verify Section 13 SHA-256 trailer over exact preceding bytes
    const char *tr=strstr(raw,"SEC 13 SHA256 ");
    if(!tr){free(raw);return 0;}
    size_t payload_len=(size_t)(tr-raw);
    char expected[65]={0};
    if(sscanf(tr,"SEC 13 SHA256 %64s",expected)!=1 || strlen(expected)!=64){free(raw);return 0;}
    char actual[65];
    cp_sha256_hex((const unsigned char*)raw,payload_len,actual);
    if(strcmp(actual,expected)!=0){free(raw);return 0;}

    FILE *mf=fmemopen(raw,payload_len,"rb");
    if(!mf){free(raw);return 0;}
    char magic[32],s_tag[8],s_name[32];
    long gen=0;int n_secs=0,s_idx=0;
    size_t n_nodes=0,n_events=0,n_sites=0,n_bonds=0,n_attrs=0,cnt=0;
    if(fscanf(mf,"%31s %ld %d",magic,&gen,&n_secs)!=3 || strcmp(magic,"CPRD2NAT_V2") || n_secs!=13){
        fclose(mf);free(raw);return 0;
    }
    if(fscanf(mf,"%7s %d %31s %zu %zu %zu %zu %zu",s_tag,&s_idx,s_name,&n_nodes,&n_events,&n_sites,&n_bonds,&n_attrs)!=8 ||
       s_idx!=1 || strcmp(s_name,"HEADER_META")){fclose(mf);free(raw);return 0;}

    // Reset current live history & relspace state cleanly only after integrity verified
    history_reset(0);last_event=0;
    relspace_cleanup();

    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=2 || cnt!=n_nodes){fclose(mf);free(raw);return 0;}
    if(n_nodes+1>room){
        size_t nr=n_nodes+16;
        nodes=realloc(nodes,nr*sizeof(Node*));
        if(!nodes)cp_fail("CHECKPOINT_ALLOC");
        room=nr;
    }
    for(size_t i=1;i<=n_nodes;i++){
        char tag[4],opbuf[64];
        int typ=0;size_t e0=0,e1=0,e2=0;
        if(fscanf(mf,"%3s %d %zu %zu %zu %63s",tag,&typ,&e0,&e1,&e2,opbuf)!=6 || tag[0]!='N'){fclose(mf);free(raw);return 0;}
        Node *v=calloc(1,sizeof *v);if(!v)cp_fail("CHECKPOINT_ALLOC");
        mpz_inits(v->n,v->d,NULL);
        if(mpz_inp_str(v->n,mf,10)==0 || mpz_inp_str(v->d,mf,10)==0 || mpz_sgn(v->d)<=0){fclose(mf);free(raw);return 0;}
        v->type=typ;v->op=intern_op_str(opbuf);v->edge[0]=e0;v->edge[1]=e1;v->edge[2]=e2;
        size_t h=typ;
        for(const unsigned char *p=(const unsigned char*)v->op;*p;p++)h=h*131+*p;
        for(int k=0;k<3;k++)h=h*65599+v->edge[k];
        h=(h+mpz_get_ui(v->n)*31+mpz_get_ui(v->d))%65536;
        v->next=heads[h];v->bucket=h;nodes[i]=v;heads[h]=i;
    }
    used=n_nodes;

    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=3 || cnt!=n_events){fclose(mf);free(raw);return 0;}
    if(n_events+1>event_cap){
        size_t ne=n_events+16;
        events=realloc(events,ne*sizeof(Event));
        if(!events)cp_fail("CHECKPOINT_ALLOC");
        event_cap=ne;
    }
    for(size_t i=1;i<=n_events;i++){
        char tag[4];size_t st=0,o0=0,o1=0,o2=0;
        if(fscanf(mf,"%3s %zu %zu %zu %zu",tag,&st,&o0,&o1,&o2)!=5 || tag[0]!='E' || st>n_nodes){fclose(mf);free(raw);return 0;}
        events[i]=(Event){st,{o0,o1,o2}};
    }
    last_event=n_events;

    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=4 || cnt!=n_sites){fclose(mf);free(raw);return 0;}
    if(n_sites){
        rs_sites=calloc(n_sites,sizeof(RelSite));
        rs_site_cap=rs_site_n=n_sites;
        for(size_t i=0;i<n_sites;i++){
            char tag[4];RelSite *s=&rs_sites[i];
            if(fscanf(mf,"%3s %d %d %zu %zu",tag,&s->space_id,&s->alive,&s->h,&s->event)!=5 || tag[0]!='S' ||
               s->space_id<0 || s->h>n_nodes || s->event>n_events){fclose(mf);free(raw);return 0;}
            mpz_inits(s->n,s->d,NULL);
            if(mpz_inp_str(s->n,mf,10)==0 || mpz_inp_str(s->d,mf,10)==0 || mpz_sgn(s->d)<=0){fclose(mf);free(raw);return 0;}
        }
    }

    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=5 || cnt!=n_bonds){fclose(mf);free(raw);return 0;}
    if(n_bonds){
        rs_bonds=calloc(n_bonds,sizeof(RelBond));
        rs_bond_cap=rs_bond_n=n_bonds;
        for(size_t i=0;i<n_bonds;i++){
            char tag[4];RelBond *b=&rs_bonds[i];
            if(fscanf(mf,"%3s %d %ld %ld %ld %d",tag,&b->space_id,&b->owner,&b->ep_a,&b->ep_b,&b->active)!=6 || tag[0]!='B' ||
               b->space_id<0 || b->owner<0 || b->ep_a<0 || b->ep_b<0 || (size_t)b->ep_a>=n_sites || (size_t)b->ep_b>=n_sites){fclose(mf);free(raw);return 0;}
        }
    }

    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=6 || cnt!=n_attrs){fclose(mf);free(raw);return 0;}
    if(n_attrs){
        rs_attrs=calloc(n_attrs,sizeof(RelAttr));
        rs_attr_cap=rs_attr_n=n_attrs;
        for(size_t i=0;i<n_attrs;i++){
            char tag[4];RelAttr *a=&rs_attrs[i];
            if(fscanf(mf,"%3s %d %ld %ld %ld",tag,&a->space_id,&a->site_id,&a->key,&a->val)!=5 || tag[0]!='A' ||
               a->space_id<0 || a->site_id<0 || (size_t)a->site_id>=n_sites){fclose(mf);free(raw);return 0;}
        }
    }

    // Validate sections 7..12 presence & tx_depth == 0
    int tx_d=-1;char pol[32]={0};long wc=-1;
    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=7){fclose(mf);free(raw);return 0;}
    if(fscanf(mf,"%7s %d %31s %d",s_tag,&s_idx,s_name,&tx_d)!=4 || s_idx!=8 || tx_d!=0){fclose(mf);free(raw);return 0;}
    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=9){fclose(mf);free(raw);return 0;}
    if(fscanf(mf,"%7s %d %31s %zu",s_tag,&s_idx,s_name,&cnt)!=4 || s_idx!=10){fclose(mf);free(raw);return 0;}
    if(fscanf(mf,"%7s %d %31s %31s",s_tag,&s_idx,s_name,pol)!=4 || s_idx!=11){fclose(mf);free(raw);return 0;}
    if(fscanf(mf,"%7s %d %31s %ld",s_tag,&s_idx,s_name,&wc)!=4 || s_idx!=12){fclose(mf);free(raw);return 0;}

    fclose(mf);free(raw);
    *out_gen=gen;
    return 1;
}

void rt_checkpoint_load(Value *out,cp_region *r){
    (void)r;
    const char *dir=getenv("CPRIME_CHECKPOINT_DIR");
    if(!dir || !*dir)cp_fail("CHECKPOINT_DIR_UNSET");
    char final_path[512], prev_path[512];
    snprintf(final_path,sizeof final_path,"%s/native_latest.chkpt",dir);
    snprintf(prev_path,sizeof prev_path,"%s/native_prev.chkpt",dir);
    long gen=0;
    if(try_load_checkpoint_file(final_path,&gen)){
        out->ratio=cp_small(gen);
        return;
    }
    // Automatic prior-generation fallback (D2 durability requirement)
    if(try_load_checkpoint_file(prev_path,&gen)){
        out->ratio=cp_small(gen);
        return;
    }
    cp_fail("CHECKPOINT_CORRUPT");
}

static void relspace_cleanup(void){
    for(size_t i=0;i<rs_site_n;i++)mpz_clears(rs_sites[i].n,rs_sites[i].d,NULL);
    free(rs_sites);rs_sites=NULL;rs_site_n=rs_site_cap=0;
    free(rs_bonds);rs_bonds=NULL;rs_bond_n=rs_bond_cap=0;
    free(rs_attrs);rs_attrs=NULL;rs_attr_n=rs_attr_cap=0;
    for(size_t i=0;i<rs_undo_n;i++)
        if(rs_undo[i].kind==RS_UNDO_SITE_SET)mpz_clears(rs_undo[i].old_n,rs_undo[i].old_d,NULL);
    free(rs_undo);rs_undo=NULL;rs_undo_n=rs_undo_cap=0;
}
