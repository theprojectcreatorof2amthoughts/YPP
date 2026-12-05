#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#else
#include <process.h>
#endif
#ifndef GYPP_PROJECT_ROOT
#define GYPP_PROJECT_ROOT "."
#endif
#ifndef GYPP_EMBEDDED_SOURCE
#define GYPP_EMBEDDED_SOURCE "build/embedded_libraries.c"
#endif
#define MAX_FLAGS 64
#define MAX_INPUTS 64

static void usage(FILE *f) {
    fputs("gy++ - Y++ native compiler (Clang toolchain)\\n"
          "Usage: gy++ <program.ysrpp> [-c] [-o output.ysro] [options]\\n"
          "       gy++ <unit1.ysro> [unit2.ysro ...] -o executable [options]\\n"
          "Options: --clang++ PATH, --xx-warn-all, --xx-warn-extra, --xx-optimize=0..3,\\n"
          "         -c (emit a relocatable .ysro object), -Wall, -Wextra, -Wpedantic, -Werror,\\n"
          "         -Wno-WARNING, -Werror=WARNING, -g, --help, --version\\n"
          "A .ysro contains a Y++ source unit. The linker combines units and links the Y++ runtime once.\\n", f);
}
static char *dupstr(const char *s) {
    size_t n=strlen(s)+1; char *p=malloc(n); if(p) memcpy(p,s,n); return p;
}
static char *join(const char *a,const char *b) {
    size_t n=strlen(a)+strlen(b)+2; char *p=malloc(n);
    if(p) snprintf(p,n,"%s/%s",a,b);
    return p;
}
static char *default_output(const char *s) {
    const char *b=s; for(const char*p=s;*p;++p)if(*p=='/'||*p=='\\\\')b=p+1;
    char *r=dupstr(b); if(!r)return NULL; char*d=strrchr(r,'.');if(d&&d!=r)*d=0;return r;
}
static int has_extension(const char *path,const char *ext) {
    size_t a=strlen(path),b=strlen(ext); return a>=b && strcmp(path+a-b,ext)==0;
}
static uint64_t path_hash(const char *s) {
    uint64_t h=1469598103934665603ULL;
    for(const unsigned char *p=(const unsigned char*)s;*p;++p){h^=*p;h*=1099511628211ULL;}
    return h;
}
static char *read_source(const char *path) {
    FILE*f=fopen(path,"rb");
    if(!f){fprintf(stderr,"%s: error: %s\\n",path,strerror(errno));return NULL;}
    if(fseek(f,0,SEEK_END)){fclose(f);return NULL;}
    long n=ftell(f);
    if(n<0||fseek(f,0,SEEK_SET)){fclose(f);return NULL;}
    char*s=malloc((size_t)n+1);if(!s){fclose(f);return NULL;}
    size_t got=fread(s,1,(size_t)n,f);
    if(got!=(size_t)n&&ferror(f)){free(s);fclose(f);return NULL;}
    s[got]=0;fclose(f);return s;
}
static int write_c_string(FILE*f,const char*s) {
    if(fputc('"',f)==EOF)return 0;
    for(const unsigned char*p=(const unsigned char*)s;*p;++p)
        if(fprintf(f,"\\\\%03o",(unsigned)*p)<0)return 0;
    return fputc('"',f)!=EOF;
}
static int source_unit_file(const char *path,const char *object_path,const char *source,const char *source_path) {
    FILE*f=fopen(path,"wb");
    if(!f){fprintf(stderr,"gy++: error: cannot create %s: %s\\n",path,strerror(errno));return 0;}
    uint64_t h=path_hash(object_path);
    int ok=fputs("#include <stddef.h>\\n",f)>=0
        &&fprintf(f,"const char *gypp_unit_%016llx_source(void) { return ",(unsigned long long)h)>=0
        &&write_c_string(f,source)
        &&fputs("; }\\n",f)>=0
        &&fprintf(f,"const char *gypp_unit_%016llx_path(void) { return ",(unsigned long long)h)>=0
        &&write_c_string(f,source_path)
        &&fputs("; }\\n",f)>=0;
    if(fclose(f))ok=0;
    return ok;
}
static int direct_wrapper_file(const char*path,const char*source,const char*source_path) {
    FILE*f=fopen(path,"wb");
    if(!f){fprintf(stderr,"gy++: error: cannot create %s: %s\\n",path,strerror(errno));return 0;}
    int ok=fputs("#include \\"runtime.h\\"\\n#include <stdio.h>\\n"
                 "static const char gypp_source[] = ",f)>=0
        &&write_c_string(f,source)
        &&fputs(";\\nstatic const char gypp_path[] = ",f)>=0
        &&write_c_string(f,source_path)
        &&fputs(";\\n"
          "static int gypp_cpp_add(const YPPValue *args, size_t count, YPPValue *result, char *error, size_t capacity) {\\n"
          " if (count != 2 || args[0].kind != YPP_VALUE_NUMBER || args[1].kind != YPP_VALUE_NUMBER) {\\n"
          "  if (capacity) snprintf(error, capacity, \\"cpp_add expects exactly two numbers\\"); return 0; }\\n"
          " result->kind = YPP_VALUE_NUMBER; result->number_value = args[0].number_value + args[1].number_value; return 1; }\\n"
          "int main(void) { ypp_register_native(\\"cpp_add\\", gypp_cpp_add); return ypp_runtime_run_source(gypp_source, gypp_path); }\\n",f)>=0;
    if(fclose(f))ok=0;
    return ok;
}
static int link_wrapper_file(const char *path,const char *const inputs[],size_t count) {
    FILE *f=fopen(path,"wb");
    if(!f){fprintf(stderr,"gy++: error: cannot create %s: %s\\n",path,strerror(errno));return 0;}
    int ok=fputs("#include \\"runtime.h\\"\\n#include <stdio.h>\\n#include <stdlib.h>\\n#include <string.h>\\n",f)>=0;
    for(size_t i=0;i<count&&ok;++i){
        uint64_t h=path_hash(inputs[i]);
        ok=fprintf(f,"extern const char *gypp_unit_%016llx_source(void);\\n",(unsigned long long)h)>=0;
    }
    if(ok)ok=fputs(
      "static int gypp_cpp_add(const YPPValue *args, size_t count, YPPValue *result, char *error, size_t capacity) {\\n"
      " if (count != 2 || args[0].kind != YPP_VALUE_NUMBER || args[1].kind != YPP_VALUE_NUMBER) {\\n"
      "  if (capacity) snprintf(error, capacity, \\"cpp_add expects exactly two numbers\\"); return 0; }\\n"
      " result->kind = YPP_VALUE_NUMBER; result->number_value = args[0].number_value + args[1].number_value; return 1; }\\n"
      "int main(void) {\\n size_t total = 1; char *combined; int status;\\n",f)>=0;
    for(size_t i=0;i<count&&ok;++i){
        uint64_t h=path_hash(inputs[i]);
        ok=fprintf(f," const char *unit_%zu = gypp_unit_%016llx_source(); total += strlen(unit_%zu) + 1;\\n",i,(unsigned long long)h,i)>=0;
    }
    if(ok)ok=fputs(" combined = malloc(total); if (!combined) return 2; combined[0] = 0;\\n",f)>=0;
    for(size_t i=0;i<count&&ok;++i)
        ok=fprintf(f," strcat(combined, unit_%zu); strcat(combined, (const char[]){10,0});\n",i)>=0;
    if(ok)ok=fputs(" ypp_register_native(\\"cpp_add\\", gypp_cpp_add); status = ypp_runtime_run_source(combined, \\"<linked .ysro units>\\"); free(combined); return status;\\n}\\n",f)>=0;
    if(fclose(f))ok=0;
    return ok;
}
static int run(char *const argv[]) {
#ifndef _WIN32
    pid_t pid=fork();
    if(pid<0){fprintf(stderr,"gy++: error: cannot start Clang: %s\\n",strerror(errno));return 127;}
    if(pid==0){execvp(argv[0],argv);fprintf(stderr,"gy++: error: cannot execute %s: %s\\n",argv[0],strerror(errno));_exit(127);}
    int status=0;
    if(waitpid(pid,&status,0)<0)return 127;
    if(WIFEXITED(status))return WEXITSTATUS(status);
    if(WIFSIGNALED(status))return 128+WTERMSIG(status);
    return 1;
#else
    intptr_t status=_spawnvp(_P_WAIT,argv[0],(const char * const *)argv);
    if(status==-1){fprintf(stderr,"gy++: error: cannot execute %s: %s\\n",argv[0],strerror(errno));return 127;}
    return (int)status;
#endif
}
int main(int argc,char**argv) {
    const char *clang=getenv("LLVM_CLANGXX"),*opt="-O0",*inputs[MAX_INPUTS],*outarg=NULL;
    size_t input_count=0,warning_count=0;const char *warnings[MAX_FLAGS];
    int debug=0,compile_only=0;
    char *wrapper=NULL,*inc=NULL,*include_dir=NULL,*rt=NULL,*mem=NULL,*io=NULL;
    if(!clang||!*clang)clang="clang++";
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--help")||!strcmp(argv[i],"-h")){usage(stdout);return 0;}
        if(!strcmp(argv[i],"--version")){puts("gy++ 0.2.0 (Y++ relocatable objects)");return 0;}
        if(!strcmp(argv[i],"-o")){if(++i>=argc){fputs("gy++: missing output after -o\\n",stderr);return 2;}outarg=argv[i];}
        else if(!strcmp(argv[i],"--clang++")){if(++i>=argc){fputs("gy++: missing path after --clang++\\n",stderr);return 2;}clang=argv[i];}
        else if(!strncmp(argv[i],"-O",2)){if(strcmp(argv[i],"-O0")&&strcmp(argv[i],"-O1")&&strcmp(argv[i],"-O2")&&strcmp(argv[i],"-O3")){fprintf(stderr,"gy++: invalid optimization '%s'\\n",argv[i]);return 2;}opt=argv[i];}
        else if(!strcmp(argv[i],"-g"))debug=1;
        else if(!strcmp(argv[i],"-c"))compile_only=1;
        else if(!strcmp(argv[i],"--xx-warn-all")){if(warning_count==MAX_FLAGS)return 2;warnings[warning_count++]="-Wall";}
        else if(!strcmp(argv[i],"--xx-warn-extra")){if(warning_count==MAX_FLAGS)return 2;warnings[warning_count++]="-Wextra";}
        else if(!strncmp(argv[i],"--xx-optimize=",14)){const char *level=argv[i]+14;if(strlen(level)!=1||level[0]<'0'||level[0]>'3'){fprintf(stderr,"gy++: invalid optimization '%s'\\n",argv[i]);return 2;}static char xx_opt[4];snprintf(xx_opt,sizeof(xx_opt),"-O%c",level[0]);opt=xx_opt;}
        else if(!strcmp(argv[i],"-Wall")||!strcmp(argv[i],"-Wextra")||!strcmp(argv[i],"-Wpedantic")||!strcmp(argv[i],"-Werror")||!strncmp(argv[i],"-Wno-",5)||!strncmp(argv[i],"-Werror=",8)){if(warning_count==MAX_FLAGS)return 2;warnings[warning_count++]=argv[i];}
        else if(argv[i][0]=='-'){fprintf(stderr,"gy++: unknown option '%s'\\n",argv[i]);return 2;}
        else {if(input_count==MAX_INPUTS){fputs("gy++: too many input files\\n",stderr);return 2;}inputs[input_count++]=argv[i];}
    }
    if(!input_count){usage(stderr);return 2;}
    if(compile_only && (input_count!=1 || !has_extension(inputs[0],".ysrpp"))){fputs("gy++: -c requires exactly one .ysrpp source file\\n",stderr);return 2;}
    if(!compile_only){
        int all_objects=1;
        for(size_t i=0;i<input_count;++i)if(!has_extension(inputs[i],".ysro"))all_objects=0;
        if(!all_objects && (input_count!=1 || !has_extension(inputs[0],".ysrpp"))){fputs("gy++: link inputs must be one .ysrpp file or one or more .ysro files\\n",stderr);return 2;}
    }
    if(has_extension(inputs[0],".ysrpp") && ypp_runtime_check_file(inputs[0])!=0)return 1;
    for(size_t i=0;i<input_count;++i)if(has_extension(inputs[i],".ysro") && compile_only){fputs("gy++: cannot compile an existing .ysro object\\n",stderr);return 2;}
    char *source=NULL;
    if(has_extension(inputs[0],".ysrpp")){source=read_source(inputs[0]);if(!source)return 1;}
    char *owned=NULL;
    if(!outarg){owned=default_output(inputs[0]);outarg=owned;}
    if(compile_only && !has_extension(outarg,".ysro")){size_t n=strlen(outarg)+6;char *p=malloc(n);if(!p){free(source);free(owned);return 2;}snprintf(p,n,"%s.ysro",outarg);free(owned);owned=p;outarg=owned;}
    if(!outarg){free(source);return 2;}
    size_t wn=strlen(outarg)+24;wrapper=malloc(wn);
    inc=join(GYPP_PROJECT_ROOT,"src");include_dir=join(GYPP_PROJECT_ROOT,"include");
    rt=join(GYPP_PROJECT_ROOT,"src/runtime.c");mem=join(GYPP_PROJECT_ROOT,"src/memory.c");io=join(GYPP_PROJECT_ROOT,"src/file_io.c");
    if(!wrapper||!inc||!include_dir||!rt||!mem||!io){fputs("gy++: out of memory\\n",stderr);free(source);free(owned);return 2;}
    snprintf(wrapper,wn,"%s.gypp.c",outarg);
    int generated=0;
    if(compile_only)generated=source_unit_file(wrapper,outarg,source,inputs[0]);
    else if(has_extension(inputs[0],".ysrpp"))generated=direct_wrapper_file(wrapper,source,inputs[0]);
    else generated=link_wrapper_file(wrapper,inputs,input_count);
    if(!generated){free(source);free(owned);free(wrapper);free(inc);free(include_dir);free(rt);free(mem);free(io);return 2;}
    char *args[256];size_t a=0;
    args[a++]=(char*)clang;args[a++]="-std=c11";args[a++]="-Wall";args[a++]="-Wextra";args[a++]="-Wpedantic";args[a++]=(char*)opt;
    if(debug)args[a++]="-g";
    for(size_t i=0;i<warning_count;++i)args[a++]=(char*)warnings[i];
    args[a++]="-I";args[a++]=inc;args[a++]="-I";args[a++]=include_dir;
    if(!compile_only && has_extension(inputs[0],".ysro"))for(size_t i=0;i<input_count;++i)args[a++]=(char*)inputs[i];
    args[a++]="-x";args[a++]="c";args[a++]=wrapper;
    if(!compile_only){args[a++]=rt;args[a++]=mem;args[a++]=io;args[a++]=(char*)GYPP_EMBEDDED_SOURCE;args[a++]="-lm";}
    if(compile_only)args[a++]="-c";
    args[a++]="-o";args[a++]=(char*)outarg;args[a]=NULL;
    int result=run(args);
    remove(wrapper);free(source);free(owned);free(wrapper);free(inc);free(include_dir);free(rt);free(mem);free(io);
    return result;
}
