#include "runtime.h"
#include "embedded_libraries.h"
#include "ypp/lexer.hpp"
#include "y_module.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
extern "C" int cpp_add(const YPPValue *args, size_t count, YPPValue *result, char *error, size_t capacity) {
    if (count != 2 || args[0].kind != YPP_VALUE_NUMBER || args[1].kind != YPP_VALUE_NUMBER) {
        std::snprintf(error, capacity, "cpp_add expects exactly two numbers"); return 0;
    }
    result->kind = YPP_VALUE_NUMBER;
    result->number_value = args[0].number_value + args[1].number_value;
    return 1;
}
std::string library_key(const char *argument) {
    std::string path(argument);
    const auto slash = path.find_last_of("/\\");
    if (slash != std::string::npos) path.erase(0, slash + 1);
    const std::string suffix = ".hlypp";
    if (path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
        path.erase(path.size() - suffix.size());
    return path;
}
namespace {
int load_y_module(const char *path) {
#ifdef _WIN32
    HMODULE handle = LoadLibraryA(path);
    if (!handle) { std::cerr << "Y++: cannot load Y_ module '" << path << "' (Windows error " << GetLastError() << ")\n"; return 1; }
    auto abi = reinterpret_cast<YModuleAbiVersionFn>(GetProcAddress(handle, "y_module_abi_version"));
    auto run = reinterpret_cast<YModuleRunFn>(GetProcAddress(handle, "y_module_run"));
    auto name = reinterpret_cast<YModuleNameFn>(GetProcAddress(handle, "y_module_name"));
#else
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) { const char *error = dlerror(); std::cerr << "Y++: cannot load Y_ module '" << path << "': " << (error ? error : "unknown loader error") << '\n'; return 1; }
    dlerror();
    auto abi = reinterpret_cast<YModuleAbiVersionFn>(dlsym(handle, "y_module_abi_version"));
    auto run = reinterpret_cast<YModuleRunFn>(dlsym(handle, "y_module_run"));
    auto name = reinterpret_cast<YModuleNameFn>(dlsym(handle, "y_module_name"));
#endif
    if (!abi || !run || !name) {
        std::cerr << "Y++: '" << path << "' is not a valid Y_ module (required ABI exports are missing)\n";
        return 1;
    }
    if (abi() != Y_MODULE_ABI_VERSION) {
        std::cerr << "Y++: incompatible Y_ module ABI in '" << path << "' (expected " << Y_MODULE_ABI_VERSION << ", got " << abi() << ")\n";
        return 1;
    }
    std::cout << "Y++: loading Y_ module " << name() << '\n';
    const int result = run();
    if (result != 0) std::cerr << "Y++: Y_ module '" << name() << "' returned status " << result << '\n';
    return result;
}
void usage() {
    std::cout << "YLANG++ 0.2.0 - Y++ hybrid C/C++ language runtime\n"
                 "Usage:\n  ylang++ [script.ysrpp]             Run a program (no file starts the REPL)\n"
                 "  ylang++ --check <file.ysrpp>       Parse without executing\n"
                 "  ylang++ --tokens <file.ysrpp>      Display lexical tokens\n"
                 "  ylang++ --list-libs               List embedded .hlypp libraries\n"
                 "  ylang++ --show-lib <path.hlypp>   Display an embedded library\n"
                 "  ylang++ --y-module <file.ysrm>     Load a compiled Y_ module before the Y++ program\n"
                 "  ylang++ --version                 Show version\n";
}
}
int main(int argc, char **argv) {
    ypp_register_native("cpp_add", cpp_add);
    std::vector<char *> runtime_arguments;
    runtime_arguments.push_back(argv[0]);
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--y-module") {
            if (i + 1 >= argc) { std::cerr << "Y++: --y-module requires a .ysrm path\n"; return 2; }
            const std::string module_path = argv[++i];
            if (module_path.size() <= 5 || module_path.substr(module_path.size() - 5) != ".ysrm") {
                std::cerr << "Y++: module files must use the .ysrm extension\\n"; return 2;
            }
            if (load_y_module(module_path.c_str()) != 0) return 1;
        } else {
            runtime_arguments.push_back(argv[i]);
        }
    }
    argc = static_cast<int>(runtime_arguments.size());
    argv = runtime_arguments.data();
    if (argc == 2 && std::string(argv[1]) == "--version") { std::cout << "YLANG++ 0.2.0\n"; return 0; }
    if (argc == 2 && std::string(argv[1]) == "--list-libs") {
        for (size_t i = 0; i < y_embedded_library_count(); ++i) std::cout << y_embedded_library_name(i) << '\n';
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--show-lib") {
        const auto key = library_key(argv[2]);
        const auto *source = y_embedded_library(key.c_str());
        if (!source) { std::cerr << "YLANG++: embedded library not found: " << key << '\n'; return 1; }
        std::cout << source; return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--check") return ypp_runtime_check_file(argv[2]);
    if (argc == 3 && std::string(argv[1]) == "--tokens") {
        const std::string path = argv[2];
        if (path.size() <= 6 || path.substr(path.size() - 6) != ".ysrpp") {
            std::cerr << "YLANG++: source files must use .ysrpp\n"; return 2;
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) { std::cerr << "YLANG++: cannot open " << path << '\n'; return 2; }
        const std::string source((std::istreambuf_iterator<char>(input)), {});
        ypp::Lexer lexer(source);
        for (const auto &token : lexer.scan())
            std::cout << token.location.line << ':' << token.location.column << "  "
                      << ypp::tokenKindName(token.kind) << "  " << token.lexeme << '\n';
        return 0;
    }
    if (argc > 2) { usage(); return 2; }
    if (argc == 2) {
        const std::string path = argv[1];
        if (path.size() <= 6 || path.substr(path.size() - 6) != ".ysrpp") {
            std::cerr << "YLANG++: source files must use the .ysrpp extension\n"; return 2;
        }
    }
    return ypp_runtime_main(argc, argv);
}
