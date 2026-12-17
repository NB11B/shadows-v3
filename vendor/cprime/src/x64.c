#include "internal.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

static long value_offset(int slot) { return -32L - 48L*(slot+1L); }
static long region_offset(const Function *f,int region) {
    return -32L-48L*f->values.n-16L*(region+1L);
}
static void address(FILE *out,long offset,const char *reg) {
    fprintf(out,"\tleaq %ld(%%rbp), %%%s\n",offset,reg);
}
static void emit_function(FILE *out,int id,const Function *f,const Program *p,bool optimize) {
    long frame=32L+48L*f->values.n+16L*f->regions;
    if(frame>INT_MAX) fail("function '%s' exceeds native frame limit",f->name);
    if(id) fprintf(out,".Lcfn_%d:\n",id);
    else fputs(".globl cprime_entry\n.hidden cprime_entry\n.type cprime_entry,@function\ncprime_entry:\n",out);
    fprintf(out,"\tpushq %%rbp\n\tmovq %%rsp, %%rbp\n\tsubq $%ld, %%rsp\n",frame);
    fputs("\tmovq %rdi,-8(%rbp)\n\tmovq %rsi,-16(%rbp)\n\tmovq %rdx,-24(%rbp)\n",out);
    if(id==0)fputs("\tmovl $0,-32(%rbp)\n",out);
    for(int i=0;i<f->code.n;i++){
        const Inst *ins=&f->code.data[i];
        long dst=value_offset(ins->dest), owner=region_offset(f,ins->region);
        if(ins->op==CONSTANT || ins->op==BOOLEAN || ins->op==BUILTIN)
            fprintf(out,"\tmovq $0,%ld(%%rbp)\n",dst+32);
        if(ins->op==CONSTANT || ins->op==BOOLEAN || ins->op==BUILTIN)
            fprintf(out,"\tmovq $0,%ld(%%rbp)\n",dst+40);
        switch(ins->op){
        case LABEL: fprintf(out,".L%d_%d:\n",id,ins->x);break;
        case JUMP: fprintf(out,"\tjmp .L%d_%d\n",id,ins->x);break;
        case BRANCH_FALSE:
            fprintf(out,"\tcmpl $0,%ld(%%rbp)\n\tje .L%d_%d\n",dst,id,ins->x);break;
        case OPEN: case CLOSE:
            address(out,owner,"rdi"); fprintf(out,"\tcall rt_%s\n",ins->op==OPEN?"open":"close");break;
        case ARGUMENT: case SAVE:
            address(out,dst,"rdi"); address(out,owner,"rsi");
            if(ins->op==SAVE) address(out,value_offset(ins->x),"rdx");
            else fprintf(out,"\tmovq -24(%%rbp),%%rax\n\tmovq %ld(%%rax),%%rdx\n",8L*ins->x);
            fprintf(out,"\tcall rt_save_%s\n",type_names[f->values.data[ins->dest]]);break;
        case RETURN_VALUE:
            fputs("\tmovq -8(%rbp),%rdi\n",out);
            if(ins->y)fprintf(out,"\tsubq $%ld,%%rdi\n",48L*ins->y);
            fputs("\tmovq -16(%rbp),%rsi\n",out);
            address(out,value_offset(ins->x),"rdx");
            fprintf(out,"\tcall rt_return_%s\n",type_names[f->values.data[ins->x]]);break;
        case BOOLEAN: fprintf(out,"\tmovl $%d,%ld(%%rbp)\n",ins->x,dst);break;
        case CONSTANT:{
            errno=0; long n=strtol(ins->name,NULL,10);
            if(optimize && !errno){
                fprintf(out,"\tmovabsq $%ld,%%rax\n\tmovq %%rax,%ld(%%rbp)\n\tmovq $0,%ld(%%rbp)\n",n,dst,dst+8);
            }else{
                fprintf(out,".pushsection .rodata\n.Llit_%d_%d: .asciz \"%s\"\n.popsection\n",id,i,ins->name);
                address(out,dst,"rdi");address(out,owner,"rsi");
                fprintf(out,"\tleaq .Llit_%d_%d(%%rip),%%rdx\n\tcall rt_literal\n",id,i);
            }
            break;
        }
        case BUILTIN:{
            static const char *const regs[]={"rdx","rcx","r8"};
            if(ins->opt_kind==OPT_IDENTITY_ELIDE || ins->opt_kind==OPT_SHARED_PAYLOAD){
                // Class 3 (0:1 or 1:N): eliminate physical arithmetic op; copy payload only.
                // Logical D_L reconstruction (rt_note) still runs below with original (arg0, arg1)!
                address(out,dst,"rdi");address(out,owner,"rsi");
                address(out,value_offset(ins->opt_src),"rdx");
                fputs("\tcall rt_share_payload\n",out);
                break;
            }
            if(optimize && (ins->opt_kind==OPT_IMM_RIGHT || ins->opt_kind==OPT_IMM_LEFT)){
                // Class 2/3 --ir-immediates (C09-10): fast-path immediate ALU op;
                // rt_note below STILL receives original logical (arg0, arg1) order!
                long src_off=value_offset(ins->opt_src);
                fprintf(out,"\tcmpq $0,%ld(%%rbp)\n\tjne .Lslow_%d_%d\n",src_off+8,id,i);
                fprintf(out,"\tmovq %ld(%%rbp),%%rax\n",src_off);
                if(!strcmp(ins->name,"add"))
                    fprintf(out,"\taddq $%ld,%%rax\n\tjo .Lslow_%d_%d\n",ins->opt_imm,id,i);
                else if(!strcmp(ins->name,"sub"))
                    fprintf(out,"\tsubq $%ld,%%rax\n\tjo .Lslow_%d_%d\n",ins->opt_imm,id,i);
                else
                    fprintf(out,"\timulq $%ld,%%rax,%%rax\n\tjo .Lslow_%d_%d\n",ins->opt_imm,id,i);
                fprintf(out,"\tmovq %%rax,%ld(%%rbp)\n\tmovq $0,%ld(%%rbp)\n\tjmp .Ldone_%d_%d\n.Lslow_%d_%d:\n",
                    dst,dst+8,id,i,id,i);
                address(out,dst,"rdi");address(out,owner,"rsi");
                for(int j=0;j<ins->args.n;j++)address(out,value_offset(ins->args.data[j]),regs[j]);
                fprintf(out,"\tcall rt_%s\n.Ldone_%d_%d:\n",ins->name,id,i);
                break;
            }
            const char *machine=NULL;
            if(optimize){
                if(!strcmp(ins->name,"add")) machine="addq";
                if(!strcmp(ins->name,"sub")) machine="subq";
                if(!strcmp(ins->name,"mul")) machine="imulq";
            }
            if(machine){
                long a=value_offset(ins->args.data[0]), b=value_offset(ins->args.data[1]);
                fprintf(out,"\tmovq %ld(%%rbp),%%rax\n\torq %ld(%%rbp),%%rax\n\tjne .Lslow_%d_%d\n",
                    a+8,b+8,id,i);
                fprintf(out,"\tmovq %ld(%%rbp),%%rax\n\t%s %ld(%%rbp),%%rax\n\tjo .Lslow_%d_%d\n",
                    a,machine,b,id,i);
                fprintf(out,"\tmovq %%rax,%ld(%%rbp)\n\tmovq $0,%ld(%%rbp)\n\tjmp .Ldone_%d_%d\n.Lslow_%d_%d:\n",
                    dst,dst+8,id,i,id,i);
            }
            address(out,dst,"rdi");address(out,owner,"rsi");
            for(int j=0;j<ins->args.n;j++)address(out,value_offset(ins->args.data[j]),regs[j]);
            fprintf(out,"\tcall rt_%s\n",ins->name);
            if(machine)fprintf(out,".Ldone_%d_%d:\n",id,i);
            break;
        }
        case CALL:{
            long size=(8L*ins->args.n+15)&~15L;
            if(size>INT_MAX) fail("too many call arguments");
            address(out,dst,"rdi");address(out,owner,"rsi");
            if(size){
                fprintf(out,"\tsubq $%ld,%%rsp\n",size);
                for(int j=0;j<ins->args.n;j++){
                    address(out,value_offset(ins->args.data[j]),"rax");
                    fprintf(out,"\tmovq %%rax,%ld(%%rsp)\n",8L*j);
                }
                fputs("\tmovq %rsp,%rdx\n",out);
            }else fputs("\txorl %edx,%edx\n",out);
            const Function *callee=&p->data[ins->x];
            if(callee->atomic)
                fprintf(out,"\tleaq .Lcfn_%d(%%rip),%%rcx\n\tcall rt_atomic\n",ins->x);
            else fprintf(out,"\tcall .Lcfn_%d\n",ins->x);
            if(size)fprintf(out,"\taddq $%ld,%%rsp\n",size);
            if(status_call(p,f,ins)){
                address(out,dst,"rdi");fputs("\tcall rt_guard\n",out);
            }
            break;
        }
        case PRINT:
            address(out,value_offset(ins->x),"rdi");
            fprintf(out,"\tcall rt_print_%s\n",type_names[f->values.data[ins->x]]);break;
        case EXIT_STATUS:
            address(out,value_offset(ins->x),"rdi");
            fputs("\tcall rt_exit_status\n\tmovl %eax,-32(%rbp)\n",out);break;
        case FINISH:
            if(id==0)fputs("\tmovl -32(%rbp),%eax\n",out);
            fputs("\tleave\n\tret\n",out);break;
        }
        if(!p->legacy && ins->op==CALL && p->data[ins->x].atomic){
            address(out,dst,"rdi");fputs("\tcall rt_outcome\n",out);
        }
        if(!p->legacy && !ins->bookkeeping && (ins->op==CONSTANT || ins->op==BOOLEAN || ins->op==BUILTIN)){
            const char *op=ins->op==CONSTANT?"literal":ins->op==BOOLEAN?"boolean":ins->name;
            fprintf(out,".pushsection .rodata\n.Lop%d_%d: .asciz \"%s\"\n.popsection\n",id,i,op);
            address(out,dst,"rdi");
            fprintf(out,"\tleaq .Lop%d_%d(%%rip),%%rsi\n\tmovl $%d,%%edx\n",id,i,f->values.data[ins->dest]);
            const char *reg[]={"rcx","r8","r9"};
            for(int j=0;j<3;j++){
                if(j<ins->args.n)address(out,value_offset(ins->args.data[j]),reg[j]);
                else fprintf(out,"\txorq %%%s,%%%s\n",reg[j],reg[j]);
            }
            fputs("\tcall rt_note\n",out);
        }
    }
}
void assembly(FILE *out,const Program *p,bool optimize){
    fprintf(out,".section .rodata\n.globl cp_program_atomic\n.hidden cp_program_atomic\n.balign 4\ncp_program_atomic: .long %d\n.text\n",p->transaction?1:0);
    fprintf(out,".section .rodata\n.globl cp_fraction_bits\n.hidden cp_fraction_bits\n.balign 8\ncp_fraction_bits: .quad %lu\n.text\n",p->fraction_bits);
    // System V process entry: pass argc, argv and the loader finalizer to glibc.
    fputs(".globl _start\n.type _start,@function\n_start:\n"
          "\txorl %ebp,%ebp\n\tmovq %rdx,%r9\n\tpopq %rsi\n\tmovq %rsp,%rdx\n"
          "\tandq $-16,%rsp\n\tpushq %rax\n\tpushq %rsp\n\txorl %r8d,%r8d\n"
          "\txorl %ecx,%ecx\n\tleaq main(%rip),%rdi\n\tcall __libc_start_main@PLT\n\thlt\n",out);
    for(int i=0;i<p->n;i++)emit_function(out,i,&p->data[i],p,optimize);
    fputs(".section .note.GNU-stack,\"\",@progbits\n",out);
}
void write_ir(FILE *out,const Program *p){
    static const char *const ops[]={"label","jump","branch_false","open","close","argument","save",
        "constant","boolean","builtin","call","print","return_value","finish","exit_status"};
    fputs("{\"format\":\"cprime-native-ir-1\",\"functions\":[\n",out);
    for(int i=0;i<p->n;i++){
        const Function *f=&p->data[i];
        if(i)fputs(",\n",out);
        fprintf(out,"{\"name\":\"%s\",\"result\":\"%s\",\"capabilities\":%d,\"regions\":%d,\"params\":[",
                f->name,type_names[f->result],f->caps,f->regions);
        for(int j=0;j<f->params.n;j++)
            fprintf(out,"%s\"%s\"",j?",":"",type_names[f->params.data[j].type]);
        fputs("],\"slots\":[",out);
        for(int j=0;j<f->values.n;j++)fprintf(out,"%s\"%s\"",j?",":"",type_names[f->values.data[j]]);
        fputs("],\"code\":[\n",out);
        for(int j=0;j<f->code.n;j++){
            const Inst *in=&f->code.data[j];
            fprintf(out,"%s{\"op\":\"%s\",\"dest\":%d,\"region\":%d,\"x\":%d",
                j?",\n":"",ops[in->op],in->dest,in->region,in->x);
            if(in->name)fprintf(out,",\"name\":\"%s\"",in->name);
            fputs(",\"args\":[",out);
            for(int k=0;k<in->args.n;k++)fprintf(out,"%s%d",k?",":"",in->args.data[k]);
            fputs("]}",out);
        }
        fputs("]}",out);
    }
    fputs("]}\n",out);
}
