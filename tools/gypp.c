#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#else
#include <process.h>
#endif

#ifndef GYPP_CODEGEN_PATH
#define GYPP_CODEGEN_PATH "gypp_codegen"
#endif
#define MAX_FLAGS 64
#define MAX_INPUTS 64

static void usage(FILE *f) {
    fputs("gy++ - Y++ native compiler\n"
          "Usage: gy++ <program.ysrpp> [-c] [-o output.ysro] [options]\n"
          "       gy++ <unit1.ysro> [unit2.ysro ...] -o executable [options]\n"
          "Options: --clang++ PATH, --xx-warn-all, --xx-warn-extra, --xx-optimize=0..3,\n"
          "         -c (emit native relocatable .ysro), -Wall, -Wextra, -Wpedantic,\n"
          "         -Werror, -Wno-WARNING, -Werror=WARNING, -g, --help, --version\n"
          "Native backend v1 supports dodef, numeric stash locals, arithmetic, give, stat,\n"
          "and ytd::yout. Unsupported language constructs are rejected, not interpreted.\n", f);
}
static char *dupstr(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static int has_extension(const char *path, const char *ext) {
    size_t a = strlen(path), b = strlen(ext);
    return a >= b && strcmp(path + a - b, ext) == 0;
}
static char *default_output(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    char *result = dupstr(base);
    if (!result) return NULL;
    char *dot = strrchr(result, '.');
    if (dot && dot != result) *dot = '\0';
    return result;
}
static char *codegen_path_for(const char *argv0) {
    const char *slash = strrchr(argv0, '/');
#ifdef _WIN32
    const char *backslash = strrchr(argv0, '\\\\');
    if (!slash || (backslash && backslash > slash)) slash = backslash;
    const char *name = "gypp_codegen.exe";
    const char separator = slash == NULL ? '\\\\' : *slash;
#else
    const char *name = "gypp_codegen";
    const char separator = '/';
#endif
    if (!slash) return dupstr(GYPP_CODEGEN_PATH);
    size_t directory_length = (size_t)(slash - argv0 + 1);
    size_t n = directory_length + strlen(name) + 1;
    char *result = (char *)malloc(n);
    if (!result) return NULL;
    memcpy(result, argv0, directory_length);
    strcpy(result + directory_length, name);
    (void)separator;
    return result;
}
static int run(char *const argv[]) {
#ifndef _WIN32
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "gy++: error: cannot start %s: %s\n", argv[0], strerror(errno));
        return 127;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        fprintf(stderr, "gy++: error: cannot execute %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 127;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
#else
    intptr_t status = _spawnvp(_P_WAIT, argv[0], (const char * const *)argv);
    if (status == -1) {
        fprintf(stderr, "gy++: error: cannot execute %s: %s\n", argv[0], strerror(errno));
        return 127;
    }
    return (int)status;
#endif
}
int main(int argc, char **argv) {
    const char *clang = getenv("LLVM_CLANGXX");
    const char *inputs[MAX_INPUTS], *outarg = NULL;
    const char *warnings[MAX_FLAGS];
    size_t input_count = 0, warning_count = 0;
    const char *opt = "-O0";
    char opt_storage[8];
    int debug = 0, compile_only = 0;
    char *owned_output = NULL, *generated_c = NULL, *codegen_path = NULL;
    if (!clang || !*clang) clang = "clang++";

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(stdout); return 0;
        } else if (!strcmp(argv[i], "--version")) {
            puts("gy++ 0.3.0 (native codegen v1)"); return 0;
        } else if (!strcmp(argv[i], "-o")) {
            if (++i >= argc) { fputs("gy++: missing output after -o\n", stderr); return 2; }
            outarg = argv[i];
        } else if (!strcmp(argv[i], "--clang++")) {
            if (++i >= argc) { fputs("gy++: missing path after --clang++\n", stderr); return 2; }
            clang = argv[i];
        } else if (!strncmp(argv[i], "-O", 2)) {
            if (strcmp(argv[i], "-O0") && strcmp(argv[i], "-O1") &&
                strcmp(argv[i], "-O2") && strcmp(argv[i], "-O3")) {
                fprintf(stderr, "gy++: invalid optimization '%s'\n", argv[i]); return 2;
            }
            opt = argv[i];
        } else if (!strcmp(argv[i], "--xx-optimize=") || !strncmp(argv[i], "--xx-optimize=", 14)) {
            const char *level = argv[i] + 14;
            if (strlen(level) != 1 || level[0] < '0' || level[0] > '3') {
                fprintf(stderr, "gy++: invalid optimization '%s'\n", argv[i]); return 2;
            }
            snprintf(opt_storage, sizeof(opt_storage), "-O%c", level[0]);
            opt = opt_storage;
        } else if (!strcmp(argv[i], "-g")) {
            debug = 1;
        } else if (!strcmp(argv[i], "-c")) {
            compile_only = 1;
        } else if (!strcmp(argv[i], "--xx-warn-all")) {
            if (warning_count == MAX_FLAGS) return 2;
            warnings[warning_count++] = "-Wall";
        } else if (!strcmp(argv[i], "--xx-warn-extra")) {
            if (warning_count == MAX_FLAGS) return 2;
            warnings[warning_count++] = "-Wextra";
        } else if (!strcmp(argv[i], "-Wall") || !strcmp(argv[i], "-Wextra") ||
                   !strcmp(argv[i], "-Wpedantic") || !strcmp(argv[i], "-Werror") ||
                   !strncmp(argv[i], "-Wno-", 5) || !strncmp(argv[i], "-Werror=", 8)) {
            if (warning_count == MAX_FLAGS) return 2;
            warnings[warning_count++] = argv[i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "gy++: unknown option '%s'\n", argv[i]); return 2;
        } else {
            if (input_count == MAX_INPUTS) { fputs("gy++: too many input files\n", stderr); return 2; }
            inputs[input_count++] = argv[i];
        }
    }
    if (!input_count) { usage(stderr); return 2; }
    if (compile_only && (input_count != 1 || !has_extension(inputs[0], ".ysrpp"))) {
        fputs("gy++: -c requires exactly one .ysrpp source file\n", stderr); return 2;
    }
    if (!compile_only) {
        int all_objects = 1;
        for (size_t i = 0; i < input_count; ++i)
            if (!has_extension(inputs[i], ".ysro")) all_objects = 0;
        if (!all_objects && (input_count != 1 || !has_extension(inputs[0], ".ysrpp"))) {
            fputs("gy++: link inputs must be one .ysrpp file or one or more .ysro files\n", stderr);
            return 2;
        }
    }
    if (!outarg) {
        owned_output = default_output(inputs[0]);
        outarg = owned_output;
    }
    if (!outarg) { free(owned_output); return 2; }
    if (compile_only && !has_extension(outarg, ".ysro")) {
        size_t n = strlen(outarg) + 6;
        char *with_ext = (char *)malloc(n);
        if (!with_ext) { free(owned_output); return 2; }
        snprintf(with_ext, n, "%s.ysro", outarg);
        free(owned_output);
        owned_output = with_ext;
        outarg = owned_output;
    }

    char *args[256];
    size_t a = 0;
    args[a++] = (char *)clang;
    args[a++] = "-std=c11";
    args[a++] = (char *)opt;
    if (debug) args[a++] = "-g";
    for (size_t i = 0; i < warning_count; ++i) args[a++] = (char *)warnings[i];

    if (has_extension(inputs[0], ".ysrpp")) {
        size_t n = strlen(outarg) + 16;
        generated_c = (char *)malloc(n);
        if (!generated_c) { free(owned_output); return 2; }
        snprintf(generated_c, n, "%s.gypp.c", outarg);
        codegen_path = codegen_path_for(argv[0]);
        if (!codegen_path) { free(generated_c); free(owned_output); return 2; }
        char *codegen_args[] = { codegen_path, (char *)inputs[0], generated_c, NULL };
        int codegen_status = run(codegen_args);
        free(codegen_path);
        if (codegen_status != 0) {
            free(generated_c); free(owned_output); return codegen_status;
        }
        args[a++] = "-x";
        args[a++] = "c";
        args[a++] = generated_c;
        if (compile_only) args[a++] = "-c";
        else args[a++] = "-lm";
    } else {
        for (size_t i = 0; i < input_count; ++i) args[a++] = (char *)inputs[i];
        args[a++] = "-lm";
    }
    args[a++] = "-o";
    args[a++] = (char *)outarg;
    args[a] = NULL;

    int result = run(args);
    if (generated_c) {
        remove(generated_c);
        free(generated_c);
    }
    free(owned_output);
    return result;
}
