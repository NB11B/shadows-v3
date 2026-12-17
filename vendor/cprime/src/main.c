#include "internal.h"
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

const char *source_name;
typedef struct Buffer { struct Buffer *next; max_align_t alignment; char data[]; } Buffer;
static Buffer *buffers;
static char *temporary, *asm_path, *object_path, *runtime_path, *pending;
extern const unsigned char runtime_begin[],runtime_end[];

_Noreturn void fail(const char *format,...){
    va_list ap;va_start(ap,format);fputs("cprime: ",stderr);vfprintf(stderr,format,ap);va_end(ap);
    fputc('\n',stderr);exit(1);
}
static void cleanup(void){
    if(pending)unlink(pending);
    if(asm_path)unlink(asm_path);
    if(object_path)unlink(object_path);
    if(runtime_path)unlink(runtime_path);
    if(temporary)rmdir(temporary);
    while(buffers){Buffer *next=buffers->next;free(buffers);buffers=next;}
}
void *allocate(size_t bytes){
    if(bytes>SIZE_MAX-sizeof(Buffer))fail("allocation size overflow");
    Buffer *b=calloc(1,sizeof *b+bytes);
    if(!b)fail("out of memory");
    b->next=buffers;buffers=b;return b->data;
}
void *grow(void *data,int *cap,size_t size){
    if(*cap>INT_MAX/2)fail("input too large");
    int n=*cap?*cap*2:8;
    if(size>SIZE_MAX/(size_t)n)fail("input too large");
    void *v=allocate(size*(size_t)n);
    if(data)memcpy(v,data,size*(size_t)*cap);
    *cap=n;return v;
}
static char *concat(const char *a,const char *b){
    size_t n=strlen(a),m=strlen(b);
    if(n>=SIZE_MAX-m)fail("path too long");
    char *s=allocate(n+m+1);memcpy(s,a,n);memcpy(s+n,b,m+1);return s;
}
static char *read_source(void){
    FILE *f=fopen(source_name,"rb");
    if(!f)fail("%s: %s",source_name,strerror(errno));
    int cap=0;size_t n=0;char *buf=NULL;
    for(;;){
        buf=grow(buf,&cap,1);
        size_t nr=fread(buf+n,1,(size_t)cap-n-1,f); n+=nr;
        if(ferror(f))fail("reading %s: %s",source_name,strerror(errno));
        if(feof(f))break;
    }
    fclose(f);
    if(memchr(buf,0,n))fail("%s: NUL byte in source",source_name);
    buf[n]=0;return buf;
}
static void run(char **command){
    pid_t child=fork();
    if(child<0)fail("fork: %s",strerror(errno));
    if(!child){
        execvp(command[0],command);
        fprintf(stderr,"cprime: %s: %s\n",command[0],strerror(errno));_exit(127);
    }
    int status;
    while(waitpid(child,&status,0)<0)if(errno!=EINTR)fail("waitpid: %s",strerror(errno));
    if(!WIFEXITED(status)||WEXITSTATUS(status))fail("%s failed",command[0]);
}
static FILE *create(const char *path){
    FILE *f=fopen(path,"wb");if(!f)fail("%s: %s",path,strerror(errno));return f;
}
static void finish(FILE *f){
    if(fflush(f)||ferror(f)||(f!=stdout && fclose(f)))fail("writing output: %s",strerror(errno));
}
static void executable(const Program *p,bool opt){
    const char *tmp=getenv("TMPDIR");
    char *pattern=concat(tmp && *tmp?tmp:"/tmp","/cprime.XXXXXX");
    if(!mkdtemp(pattern))fail("creating temporary directory: %s",strerror(errno));
    temporary=pattern;
    asm_path=concat(temporary,"/program.s");object_path=concat(temporary,"/program.o");
    runtime_path=concat(temporary,"/runtime.o");
    FILE *f=create(asm_path);assembly(f,p,opt);finish(f);
    f=create(runtime_path);
    size_t n=(uintptr_t)runtime_end-(uintptr_t)runtime_begin;
    if(fwrite(runtime_begin,1,n,f)!=n)fail("writing embedded runtime: %s",strerror(errno));
    finish(f);
    char *as[]={"as","--64","-o",object_path,asm_path,NULL};run(as);
    char *ld[]={"ld","-m","elf_x86_64","-pie","--dynamic-linker","/lib64/ld-linux-x86-64.so.2",
        "-z","noexecstack","-z","relro","-z","now","-o",pending,object_path,runtime_path,
        "-l:libgmp.so.10","-l:libc.so.6",NULL};
    run(ld);
}
extern const char dtbr_source[];
static void validate_dtbr(const Program *p){
    bool lib=false;
    for(int i=0;i<p->n;i++){
        const Function *f=&p->data[i];
        if(f->module && f->module_id==1){
            lib=true;
            continue;
        }
        if(!strncmp(f->name,"s0_",3)||!strncmp(f->name,"dt_",3))
            fail("reserved DTBR function name: %s",f->name);
        for(int j=0;j<f->code.n;j++){
            const Inst *t=&f->code.data[j];
            if(t->op==CALL && !strncmp(t->name,"s0_",3))fail("private DTBR call: %s",t->name);
            if(t->op==BUILTIN && raw_table_builtin(t->name))fail("DTBR storage is private: %s",t->name);
        }
    }
    if(!lib)fail("DTBR module missing");
}
// Static may-effects. Close over the user call graph, including cycles.
// Library calls are classified by their public entry point.
// Shared by effect analysis, code generation and the language inventory.
const Transition *transition(const char *name){
    static const Transition entries[]={
        {"D",1,true},{"T",2,true},{"B",4,true},{"R",8,true},
        {"dt_init",16,true},{"dt_init_limit",16,true},
        {"dt_add",32,true},{"dt_clear",32,false},
        {"dt_grant",64,false},{"dt_advance",1|2|64,true},
        {"dt_size",64,false},{"dt_clock",64,false},{"dt_state",64,false},
        {"dt_birth",64,false},{"dt_opening",64,false},{"dt_den",64,false},
        {"dt_weight",64,false},{"dt_ready",64,false},{"dt_dump",64,false},
        {"dt_parent",64,false},{"dt_factor",64,false},{"dt_exit",64,false}
    };
    for(size_t i=0;i<sizeof entries/sizeof *entries;i++)
        if(!strcmp(entries[i].name,name))return &entries[i];
    fail("unclassified public DTBR operation: %s",name);
}
static void effects(FILE *out,const Program *p){
    unsigned *mask=allocate(sizeof(*mask)*(size_t)p->n);
    bool changed;
    do {
        changed=false;
        for(int i=0;i<p->n;i++){
            const Function *f=&p->data[i];
            if(f->module_id==1)continue;
            unsigned before=mask[i];
            for(int j=0;j<f->code.n;j++){
                const Inst *t=&f->code.data[j];
                if(t->op!=CALL)continue;
                const Function *target=&p->data[t->x];
                mask[i]|=(target->module_id==1)?transition(target->name)->effect:mask[t->x];
            }
            if(mask[i]!=before)changed=true;
        }
    }while(changed);
    fputs("\"may_call\":[",out);
    for(int i=0;i<p->n;i++){
        if(i)fputc(',',out);
        if(p->data[i].module_id==1)fputs("null",out);
        else fprintf(out,"%u",mask[i]);
    }
    fputs("],",out);
}
// For each function find whether it may call a transaction or force an
// irreversible output flush. Iteration also covers mutually recursive SCCs.
static void classify_storage_bookkeeping(Program *p){
    // Interprocedural backward dataflow: mark slots that feed mathematical sinks
    // (RETURN_VALUE, PRINT, EXIT_STATUS, or mathematically live call arguments).
    // Inside module functions, instructions whose results never reach a mathematical
    // sink (e.g. raw writecell/clearcells index & table-capacity guards) are 1:0
    // administrative bookkeeping; every mathematical contribution is retained.
    bool **math_slot=allocate((size_t)p->n*sizeof(bool*));
    for(int i=0;i<p->n;i++)
        math_slot[i]=allocate((size_t)(p->data[i].values.n+1)*sizeof(bool));

    bool changed;
    do{
        changed=false;
        for(int i=0;i<p->n;i++){
            Function *f=&p->data[i];
            bool *ms=math_slot[i];
            for(int j=0;j<f->code.n;j++){
                const Inst *t=&f->code.data[j];
                if(t->op==RETURN_VALUE || t->op==PRINT || t->op==EXIT_STATUS){
                    if(!ms[t->x]){ms[t->x]=true;changed=true;}
                }else if(t->op==BRANCH_FALSE && f->module_id!=1){
                    if(!ms[t->dest]){ms[t->dest]=true;changed=true;}
                }else if(t->op==SAVE){
                    if(ms[t->dest] && !ms[t->x]){ms[t->x]=true;changed=true;}
                }else if(t->op==BUILTIN){
                    if(!strcmp(t->name,"rs_set") && t->args.n>=3){
                        if(!ms[t->args.data[2]]){ms[t->args.data[2]]=true;changed=true;}
                    }else if(!strcmp(t->name,"rs_new_site") && t->args.n>=2){
                        if(!ms[t->args.data[1]]){ms[t->args.data[1]]=true;changed=true;}
                    }else if(!strcmp(t->name,"rs_has_foreign_hold") && t->args.n>=3){
                        for(int k=1;k<3;k++)if(!ms[t->args.data[k]]){ms[t->args.data[k]]=true;changed=true;}
                    }else if(!strcmp(t->name,"writecell") || !strcmp(t->name,"clearcells")){
                        // writecell returns its 3rd argument (value written) if live
                        if(!strcmp(t->name,"writecell") && ms[t->dest] && t->args.n>=3 && !ms[t->args.data[2]]){
                            ms[t->args.data[2]]=true;changed=true;
                        }
                    }else if(!strcmp(t->name,"cell")){
                        // cell's row/col arguments are 1:0 physical storage indices, not math operands
                    }else if(ms[t->dest]){
                        for(int k=0;k<t->args.n;k++)
                            if(!ms[t->args.data[k]]){ms[t->args.data[k]]=true;changed=true;}
                    }
                }else if(t->op==CALL){
                    Function *callee=&p->data[t->x];
                    bool *cms=math_slot[t->x];
                    // If callee's parameter k is mathematically live, propagate to caller's arg k
                    for(int j2=0;j2<callee->code.n;j2++){
                        const Inst *ci=&callee->code.data[j2];
                        if(ci->op==ARGUMENT && cms[ci->dest] && ci->x<t->args.n){
                            int arg_slot=t->args.data[ci->x];
                            if(!ms[arg_slot]){ms[arg_slot]=true;changed=true;}
                        }
                    }
                }
            }
        }
    }while(changed);

    for(int i=0;i<p->n;i++){
        Function *f=&p->data[i];
        bool *ms=math_slot[i];
        for(int j=0;j<f->code.n;j++){
            Inst *t=&f->code.data[j];
            bool is_raw=(t->op==BUILTIN && (!strcmp(t->name,"origin") || !strcmp(t->name,"writecell") ||
                         !strcmp(t->name,"clearcells") || !strcmp(t->name,"rs_get") ||
                         !strcmp(t->name,"tx_push") || !strcmp(t->name,"tx_commit") || !strcmp(t->name,"tx_rollback") ||
                         !strcmp(t->name,"rs_set") || !strcmp(t->name,"rs_bond_create") || !strcmp(t->name,"rs_bond_discharge") ||
                         !strcmp(t->name,"rs_attr_put") || !strcmp(t->name,"checkpoint_save") || !strcmp(t->name,"checkpoint_load")));
            if(is_raw)t->bookkeeping=true;
            else if(f->module && (t->op==CONSTANT || t->op==BOOLEAN || t->op==BUILTIN))
                t->bookkeeping=!ms[t->dest];
            else t->bookkeeping=false;
        }
    }
}
static void check_boundaries(Program *p,bool dtbr){
    classify_storage_bookkeeping(p);
    unsigned *reach=allocate(sizeof(*reach)*(size_t)p->n);
    bool changed;
    do{
        changed=false;
        for(int i=0;i<p->n;i++){
            const Function *f=&p->data[i];
            unsigned old=reach[i];
            for(int j=0;j<f->code.n;j++){
                const Inst *t=&f->code.data[j];
                if(t->op==CALL)reach[i]|=reach[t->x]|(p->data[t->x].atomic?1u:0u);
                if(t->op==BUILTIN && !strcmp(t->name,"syncout"))reach[i]|=2u;
            }
            if(old!=reach[i])changed=true;
        }
    }while(changed);
    p->guarded=p->transaction;
    for(int i=0;i<p->n;i++){
        const Function *f=&p->data[i];
        if(f->atomic){
            if(!dtbr)fail("atomic requires --dtbr");
            if(p->transaction)fail("atomic function inside --atomic-dtbr");
            p->guarded=true;
        }
        if(f->atomic || (!i && p->transaction)){
            if(reach[i]&1)fail("nested atomic calls in %s",f->name);
            if(reach[i]&2)fail("syncout reachable from transaction %s",f->name);
        }
    }
}
static void boundaries(FILE *out,const Program *p){
    fprintf(out,"\"program_atomic\":%s,\"atomic_functions\":[",p->transaction?"true":"false");
    bool comma=false;
    for(int i=1;i<p->n;i++)if(p->data[i].atomic){
        fprintf(out,"%s%d",comma?",":"",i);comma=true;
    }
    fputs("],",out);
}
static void relational(FILE *out,const Program *p){
    fprintf(out,"{\"fraction_bits\":%lu,\"event_identity\":%s,",p->fraction_bits,p->legacy?"false":"true");
    fputs("\"format\":\"cprime-events-relational-3\",\"target\":\"linux-x86_64\","
          "\"semantics\":\"dtbr-snapshot-1\",",out); fprintf(out,"\"fraction_profile\":\"%s\",",p->legacy?"legacy":"retained");
    fputs("\"relations\":{\"identity\":[\"birth\",\"exit_ordinal\",\"opening\"],"
          "\"grant\":{\"owner\":\"open_fan\",\"singleton_count\":1,\"active_contenders\":1,"
          "\"target\":\"terminal\",\"emit\":\"split(target,arity(owner))\",\"order\":\"ascending-owner\"},"
          "\"return\":{\"continuation\":\"current-opening\",\"exits\":\"all-terminal-exact-set\",\"foreign_holds\":0},"
          "\"completion\":\"no-grant-only\",\"isolation\":\"single-thread\"},",out);
    boundaries(out,p); effects(out,p); fputs("\"sites\":[",out);
    bool comma=false;
    for(int i=0;i<p->n;i++){
        const Function *f=&p->data[i];
        for(int j=0;j<f->code.n;j++){
            const Inst *t=&f->code.data[j];
            if(f->module_id==1 || t->op!=CALL || p->data[t->x].module_id!=1)continue;
            fprintf(out,"%s{\"function\":%d,\"pc\":%d,\"callee\":%d,\"op\":\"%s\",\"guard_if_active\":%s}",
                    comma?",":"",i,j,t->x,t->name,status_call(p,f,t)?"true":"false");
            comma=true;
        }
    }
    fputs("],\"native\":",out); write_ir(out,p); fputs("}\n",out);
}
static void usage(void){
    puts("Usage: cprime [--dtbr] [-O0|-O2] [--check | --emit-ir | -S] FILE.cprime [-o OUTPUT]\n"
         "Compile a C-prime source file to a Linux x86-64 executable (default: a.out).\n"
         "--language-contract  typed inventory and guards for the selected profile\n"
         "--language-info  print built-in and DTBR inventory\n"
         "--stage0-info  describe the preview target as JSON\n"
         "--atomic-dtbr  run a DTBR program as one transaction (implies --dtbr)\n"
         "--fraction-bits=N  recoverable retained width budget (N >= 2)\n"
         "--legacy-reduced  compile numerical-only compatibility profile\n"
         "--dtbr      enable embedded guarded C-prime transitions\n"
         "--emit-rel-ir  emit Stage 0 call sites and native IR (implies --dtbr)\n"
         "--check     parse and type-check only\n"
         "--emit-ir   write typed control-flow instructions as JSON\n"
         "-S          emit GNU x86-64 assembly\n"
         "-O0 / -O2   generic / checked native integer fast paths (default: -O2)");
}
int main(int argc,char **argv){
    if(atexit(cleanup))return 1;
    if((argc==2 || (argc==3 && !strcmp(argv[1],"--legacy-reduced"))) &&
       !strcmp(argv[argc-1],"--language-contract")){
        source_name="dtbr.cprime";
        Program lib=compile_module(dtbr_source,"");
        lib.legacy=argc==3 || getenv("CPRIME_LEGACY_REDUCED")!=NULL;
        validate_dtbr(&lib);validate_native(&lib);
        describe_language(stdout,&lib);finish(stdout);return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--language-info")){
        source_name="dtbr.cprime";Program lib=compile_module(dtbr_source,"");
        validate_native(&lib);language_info(stdout,&lib);finish(stdout);return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--capabilities")){
        puts("{\"contract_abi_version\":\"2.0.0\",\"ir_version\":\"2.0.0\","
             "\"ir_format\":\"cprime-relational-ir-2.0.0\",\"target\":\"linux-x86_64\","
             "\"profiles\":[\"core\",\"dtbr-snapshot-1\",\"dtbr-relational-2\"],"
             "\"transports\":[\"BoundedSubprocess\",\"PersistentWorker\"],"
             "\"claims\":{\"protocol_verified\":true,\"native_adapter_verified\":true,"
             "\"relational_adapter_verified\":true,\"gpu_binding_verified\":false,"
             "\"resident_execution_verified\":false,\"performance_qualified\":false}}");
        return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--stage0-info")){
        puts("{\"format\":\"cprime-0b2-draft-3\",\"target\":\"linux-x86_64\","
             "\"semantics\":\"dtbr-snapshot-1\",\"ir\":\"cprime-events-relational-3\","
             "\"limit\":1048575,\"atomic_scope\":\"primitive,function,program\",\"gpu\":false,"
             "\"canonical_adapter_verified\":false}");
        return 0;
    }
    enum { EXE, CHECK, IR, REL, MATHIR, PHYSIR, CUDA, ASM } mode=EXE;
    unsigned long width=0;
    const char *output=NULL;bool legacy=getenv("CPRIME_LEGACY_REDUCED")!=NULL, tx=false, dtbr=false, opt=true, ir_imm=false, opt_share=false, cuda_shared=false, opt_ws_factor=false, cuda_fp_lock=false, cuda_adaptive=false, options=true;
    for(int i=1;i<argc;i++){
        char *a=argv[i];
        if(options && !strcmp(a,"--")){options=false;continue;}
        if(options && a[0]=='-'){
            if(!strcmp(a,"--atomic-dtbr")){tx=dtbr=true;continue;}
            if(!strncmp(a,"--fraction-bits=",16)){
                const char *v=a+16;
                if(width || !*v || strspn(v,"0123456789")!=strlen(v))fail("invalid fraction bit budget");
                errno=0;width=strtoul(v,NULL,10);
                if(errno || width<2 || width>INT_MAX)fail("fraction bit budget outside 2..INT_MAX");
                continue;
            }
            if(!strcmp(a,"--legacy-reduced")){legacy=true;continue;}
            if(!strcmp(a,"--ir-immediates")){ir_imm=true;continue;}
            if(!strcmp(a,"--opt-share")){opt_share=true;continue;}
            if(!strcmp(a,"--cuda-shared-relspace")){cuda_shared=true;continue;}
            if(!strcmp(a,"--opt-ws-factor")){opt_ws_factor=true;continue;}
            if(!strcmp(a,"--cuda-footprint-lock")){cuda_shared=true;cuda_fp_lock=true;continue;}
            if(!strcmp(a,"--cuda-adaptive")){cuda_shared=true;cuda_fp_lock=true;cuda_adaptive=true;continue;}
            if(!strcmp(a,"--dtbr")){dtbr=true;continue;}
            if(!strcmp(a,"--help")){usage();return 0;}
            if(!strcmp(a,"--version")){puts("cprime 0b2-draft-3 (Linux x86-64)");return 0;}
            if(!strcmp(a,"-o")){
                if(output || ++i==argc || !argv[i][0])fail("expected one output path");
                output=argv[i];continue;
            }
            if(!strcmp(a,"--lower")){
                if(++i==argc || strcmp(argv[i],"cuda"))fail("--lower currently supports only 'cuda'");
                if(mode!=EXE)fail("conflicting options at '--lower cuda'");
                mode=CUDA;continue;
            }
            if(!strcmp(a,"-O0") || !strcmp(a,"-O2")){opt=a[2]=='2';continue;}
            if(mode!=EXE)fail("conflicting options at '%s'",a);
            if(!strcmp(a,"--check"))mode=CHECK;
            else if(!strcmp(a,"--emit-rel-ir")){mode=REL;dtbr=true;}
            else if(!strcmp(a,"--emit-mathir"))mode=MATHIR;
            else if(!strcmp(a,"--emit-physir"))mode=PHYSIR;
            else if(!strcmp(a,"--emit-ir"))mode=IR;
            else if(!strcmp(a,"-S"))mode=ASM;
            else fail("unknown option '%s'",a);
        }else{
            if(source_name)fail("expected one input file");
            source_name=a;
        }
    }
    if(!source_name){usage();return 1;}
    if(mode==CHECK && output)fail("--check takes no output path");
    const char *input=read_source();
    Program p=compile_module(dtbr?dtbr_source:NULL,input);
    if(dtbr)validate_dtbr(&p);
    validate_native(&p);
    check_contracts(&p);
    if(width && legacy)fail("fraction bit budget requires retained arithmetic");
    p.fraction_bits=width;p.legacy=legacy;p.transaction=tx;p.ir_immediates=ir_imm;p.opt_share=opt_share;p.cuda_shared_relspace=cuda_shared;p.opt_ws_factor=opt_ws_factor;p.cuda_footprint_lock=cuda_fp_lock;p.cuda_adaptive=cuda_adaptive;
    check_boundaries(&p,dtbr);
    optimize_program(&p);
    if((p.guarded || width) && mode==IR)fail("use --emit-rel-ir to preserve transaction boundaries");
    if(legacy)for(int i=0;i<p.n;i++)for(int j=0;j<p.data[i].code.n;j++){
        Inst *t=&p.data[i].code.data[j];
        if(t->op==BUILTIN && retained_only(t->name))
            fail("retained operation unavailable in legacy mode");
    }
    if(mode==CHECK)return 0;
    if(!output)output=mode==EXE?"a.out":"-";
    if(!strcmp(output,"-")){
        if(mode==EXE)fail("executable output requires a file");
        if(mode==ASM)assembly(stdout,&p,opt);
        else if(mode==REL)relational(stdout,&p);
        else if(mode==MATHIR)write_math_ir(stdout,&p,false);
        else if(mode==PHYSIR)write_math_ir(stdout,&p,true);
        else if(mode==CUDA)write_cuda(stdout,&p);
        else write_ir(stdout,&p);
        finish(stdout);return 0;
    }
    struct stat src,dst;
    if(stat(source_name,&src)==0 && stat(output,&dst)==0 && src.st_dev==dst.st_dev && src.st_ino==dst.st_ino)
        fail("output would overwrite source");
    char *pattern=concat(output,".cprime.XXXXXX");
    int fd=mkstemp(pattern);if(fd<0)fail("%s: %s",output,strerror(errno));
    pending=pattern;
    if(mode==EXE){close(fd);executable(&p,opt);}
    else{
        FILE *f=fdopen(fd,"wb");if(!f)fail("fdopen: %s",strerror(errno));
        if(mode==ASM)assembly(f,&p,opt);
        else if(mode==REL)relational(f,&p);
        else if(mode==MATHIR)write_math_ir(f,&p,false);
        else if(mode==PHYSIR)write_math_ir(f,&p,true);
        else if(mode==CUDA)write_cuda(f,&p);
        else write_ir(f,&p);
        finish(f);
    }
    mode_t mask=umask(0);umask(mask);
    if(chmod(pending,(mode==EXE?0777:0666)&~mask) || rename(pending,output))fail("%s: %s",output,strerror(errno));
    pending=NULL;return 0;
}
