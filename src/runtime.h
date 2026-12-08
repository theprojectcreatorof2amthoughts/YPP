#ifndef YPP_RUNTIME_H
#define YPP_RUNTIME_H
#include "ypp/bridge.h"
#ifdef __cplusplus
extern "C" {
#endif
int ypp_runtime_main(int argc, char **argv);
int ypp_runtime_run_source(const char *source, const char *path);
int ypp_runtime_register_source(const char *source, const char *path, int entry);
int ypp_runtime_run_registered_sources(void);
int ypp_runtime_check_file(const char *path);
int ypp_runtime_check_file_ex(const char *path, int allow_external_calls);
#ifdef __cplusplus
}
#endif
#endif
