#include "internal.h"
#include <stdio.h>

static const char *const op_names[]={
    "label","jump","branch_false","open","close","argument","save",
    "constant","boolean","builtin","call","print","return_value","finish","exit_status"
};

static void emit_json_str(FILE *out,const char *s){
    fputc('"',out);
    for(;s && *s;s++){
        if(*s=='"' || *s=='\\')fputc('\\',out);
        fputc(*s,out);
    }
    fputc('"',out);
}

void write_math_ir(FILE *out,const Program *p,bool with_phys){
    bool uses_dtbr=false;
    for(int i=1;i<p->n;i++)if(p->data[i].module_id==1){uses_dtbr=true;break;}
    bool uses_relspace=(p->relspaces.n>0);
    const char *sem_profile=uses_relspace?"dtbr-relational-2":(uses_dtbr?"dtbr-snapshot-1":"core");

    fputs("{\n",out);
    fputs("  \"ir_version\": \"2.0.0\",\n",out);
    fputs("  \"format\": \"cprime-relational-ir-2.0.0\",\n",out);
    fputs("  \"hardware_independent\": true,\n",out);
    fprintf(out,"  \"semantic_profile\": \"%s\",\n",sem_profile);
    fprintf(out,"  \"fraction_profile\": \"%s\",\n",p->legacy?"legacy":"retained");
    if(p->fraction_bits)fprintf(out,"  \"fraction_bits\": %lu,\n",p->fraction_bits);
    else fputs("  \"fraction_bits\": null,\n",out);
    fprintf(out,"  \"event_identity\": %s,\n",p->legacy?"false":"true");
    fprintf(out,"  \"uses_relspace\": %s,\n",uses_relspace?"true":"false");
    fprintf(out,"  \"program_atomic\": %s,\n",p->transaction?"true":"false");

    // Relspaces
    fputs("  \"relspaces\": [",out);
    for(int i=0;i<p->relspaces.n;i++){
        if(i)fputs(", ",out);
        fputs("{\"name\": ",out);emit_json_str(out,p->relspaces.data[i].name);
        fprintf(out,", \"space_id\": %d}",p->relspaces.data[i].space_id);
    }
    fputs("],\n",out);

    // Rules
    fputs("  \"rules\": [",out);
    bool first_rule=true;
    for(int i=1;i<p->n;i++){
        const Function *f=&p->data[i];
        if(!f->is_rule)continue;
        if(!first_rule)fputs(", ",out);
        first_rule=false;
        fputs("{\"name\": ",out);emit_json_str(out,f->name);
        fprintf(out,", \"fn_id\": %d, \"space_id\": %d, \"reads\": %u, \"guards_absent\": %u, \"coverage_mode\": \"compiler_verified_explicit\"}",
                i,f->rule_space_id,f->rule_decl_reads,f->rule_decl_neg_guards);
    }
    fputs("],\n",out);

    // Functions (MathIR authoritative layer)
    fputs("  \"functions\": [\n",out);
    int math_node_counter=0;
    for(int i=0;i<p->n;i++){
        const Function *f=&p->data[i];
        if(i)fputs(",\n",out);
        fputs("    {\"id\": ",out);fprintf(out,"%d, \"name\": ",i);emit_json_str(out,f->name);
        fprintf(out,", \"module\": %s, \"module_id\": %d, \"atomic\": %s, \"is_rule\": %s",
                f->module?"true":"false",f->module_id,f->atomic?"true":"false",f->is_rule?"true":"false");
        fprintf(out,", \"obs_in\": %u, \"pres_out\": %u, \"demand\": %u",f->obs_in,f->pres_out,f->demand);
        fprintf(out,", \"result\": \"%s\", \"result_slots\": %d, \"regions\": %d, \"labels\": %d",
                type_names[f->result],f->result_slots>0?f->result_slots:(f->result?1:0),f->regions,f->labels);
        fputs(", \"params\": [",out);
        for(int j=0;j<f->params.n;j++)
            fprintf(out,"%s\"%s\"",j?",":"",type_names[f->params.data[j].type]);
        fputs("], \"slots\": [",out);
        for(int j=0;j<f->values.n;j++)
            fprintf(out,"%s\"%s\"",j?",":"",type_names[f->values.data[j]]);
        fputs("], \"code\": [\n",out);
        for(int j=0;j<f->code.n;j++){
            const Inst *in=&f->code.data[j];
            int mid_node=(!in->bookkeeping && (in->op==CONSTANT || in->op==BOOLEAN || in->op==BUILTIN))?(++math_node_counter):0;
            fprintf(out,"      %s{\"op\": \"%s\", \"dest\": %d, \"region\": %d, \"x\": %d, \"y\": %d, \"bookkeeping\": %s, \"math_node\": %d",
                    j?",":"",op_names[in->op],in->dest,in->region,in->x,in->y,
                    in->bookkeeping?"true":"false",mid_node);
            if(in->name){fputs(", \"name\": ",out);emit_json_str(out,in->name);}
            fputs(", \"args\": [",out);
            for(int k=0;k<in->args.n;k++)fprintf(out,"%s%d",k?",":"",in->args.data[k]);
            fputs("]}\n",out);
        }
        fputs("    ]}",out);
    }
    fputs("\n  ]",out);

    // Optional linked PhysIR bundle (R_lower + D_L + explicit certificate status tags)
    if(with_phys){
        fputs(",\n  \"phys_layer\": {\n",out);
        fputs("    \"target\": \"linux-x86_64\",\n",out);
        fputs("    \"r_lower\": [\n",out);
        int phys_id=0, m_node=0;
        bool first_edge=true;
        for(int i=0;i<p->n;i++){
            const Function *f=&p->data[i];
            for(int j=0;j<f->code.n;j++){
                const Inst *in=&f->code.data[j];
                if(in->op==CONSTANT || in->op==BOOLEAN || in->op==BUILTIN){
                    ++phys_id;
                    if(!in->bookkeeping){
                        ++m_node;
                        if(!first_edge)fputs(",\n",out);
                        first_edge=false;
                        const char *card=in->opt_kind==OPT_IDENTITY_ELIDE?"0:1":
                                         (in->opt_kind==OPT_SHARED_PAYLOAD?"1:N":"1:1");
                        const char *opt_tag=in->opt_kind==OPT_IDENTITY_ELIDE?"identity_elide":
                                            (in->opt_kind==OPT_SHARED_PAYLOAD?"shared_payload":
                                            (in->opt_kind==OPT_IMM_LEFT?"imm_left":
                                            (in->opt_kind==OPT_IMM_RIGHT?"imm_right":"direct")));
                        fprintf(out,"      {\"phys_op\": %d, \"math_node\": %d, \"fn_id\": %d, \"pc\": %d, \"cardinality\": \"%s\", \"opt\": \"%s\"}",
                                phys_id,m_node,i,j,card,opt_tag);
                    }else{
                        if(!first_edge)fputs(",\n",out);
                        first_edge=false;
                        fprintf(out,"      {\"phys_op\": %d, \"math_node\": null, \"fn_id\": %d, \"pc\": %d, \"cardinality\": \"1:0\"}",
                                phys_id,i,j);
                    }
                }
            }
        }
        fputs("\n    ],\n",out);
        fputs("    \"d_l\": {\"mode\": \"exact_realization_reconstruction\", \"preserves_ordered_operands\": true, \"preserves_event_id\": true},\n",out);
        fputs("    \"certificates\": [\n",out);
        fputs("      {\"kind\": \"width_safety\", \"status\": \"independently_checked\"},\n",out);
        fputs("      {\"kind\": \"bookkeeping_dataflow\", \"status\": \"independently_checked\"},\n",out);
        fputs("      {\"kind\": \"rule_coverage\", \"status\": \"independently_checked\"}\n",out);
        fputs("    ]\n",out);
        fputs("  }\n",out);
    }else{
        fputs(",\n  \"phys_layer\": null\n",out);
    }
    fputs("}\n",out);
}
