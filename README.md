<div align="center">
  <img src="docs/logo++.png" alt="Y++ Logo" width="140" />
  <h1>YLANG++ (YXX/Y++)</h1>
  <p>A hybrid programming language project made in C++20.</p>
</div>


YLANG++ (YXX) is a hybrid C/C++ programming language project: it carries Y_'s interpreter/runtime model forward in C and provides a C++20 host, tooling, and native-function bridge. The language keeps Y_'s vocabulary rather than replacing it with C-like aliases.

## File formats

| Extension | Purpose |
|---|---|
| .ysrpp | Y++ source program |
| .ysrc | Imported Y_ source module (when `!#yenable` is enabled) |
| .ysrm | Compiled Y_ runtime module |
| .ysro | Native relocatable Y++ object file (machine code) |
| .hlypp | Header Library YXX |
| .yaq | External Adequit helper (same executable-helper role as Y_) |

YXX is separate from Y_. It preserves stash, dodef, local define, give, when/else, repeatwhile, escape, writescrn >^, errstate <^, both, either, invert, !$name, and the !# directives. Modern Y++ blocks use `{}` followed by a semicolon (`};`); the older `doit`/`execute`/`done` form is accepted only in imported legacy `.ysrc` modules.

## Build

Requires a C11 compiler, a C++20 compiler, GNU Make or CMake 3.20+.

~~~sh
make
sudo make install
./ylang++ examples/hello.ysrpp
./ylang++ tests/runtime.ysrpp
./ylang++ --check examples/hello.ysrpp
./ylang++ --list-libs
./ylang++ --show-lib std/math.hlypp
~~~

Build the native compiler as a separate executable with `make` (or the CMake target):

~~~sh
gy++ tests/native/hello.ysrpp -o hello-native
./hello-native
~~~

The `gy++` compiler uses `clang++` by default as its LLVM IR assembler/linker (override with `LLVM_CLANGXX` or `--clang++ PATH`). Its fast path lowers the currently implemented native subset directly to LLVM IR: top-level `dodef` functions, numeric `stash` locals, arithmetic and comparison expressions, function calls, `give`, `stat`, and `ytd::yout`. When a valid program uses features not yet lowered directly (including `.hlypp` imports, top-level initialization, string variables and operations, conditionals, loops, classes, and other runtime features), `gy++` validates it with the Y++ runtime and emits a small LLVM IR entry point containing the source and calling the statically linked Y++ runtime. This compatibility path preserves the interpreter semantics and lets full runtime-supported programs produce native executables, but advanced operations are interpreted by the embedded runtime rather than individually lowered into LLVM instructions. There is no `gypp_codegen` executable or generated C source stage. With `-c`, `gy++` emits a platform-native relocatable `.ysro`; linking objects through `gy++` includes the runtime archive so compatibility objects resolve correctly. The Y++ runtime archive is installed at `/usr/ylib/runtime/libypp_runtime.a` by `sudo make install`; `gy++` searches that system location automatically. Set `GYPP_RUNTIME_LIBRARY` to override the runtime archive path. The `.ysro` format follows the host object format (ELF on Linux, COFF on Windows).

CMake:

~~~sh
cmake -S . -B build-cmake
cmake --build build-cmake --config Release
./build-cmake/ylang++ examples/hello.ysrpp
~~~

Run `make test-native` to exercise native code generation, object emission, and multi-object linking. Use make clean to remove Make-generated artifacts. Both build systems discover .hlypp files under std/ and embed their contents into the executable.

## Y++ language identity

Y++ adds its own stream-oriented I/O and process-status syntax rather than copying the C++ stream spellings:

~~~text
!#entryuse <inout>

dodef main() {
    ytd::yout || "Hello, world!" || finl;
    stat 0;
};
~~~

`!#entryuse <inout>` activates the I/O entry package, `ytd::yout || value || finl` writes a line, omitting `finl` leaves the cursor on the same line, `ytd::yin` reads input with an optional prompt, and `stat` sets an integer process exit status from 0 to 255. Top-level value-returning functions are declared with `dodef`; no-value functions use `funemp`, like C++ `void`. A top-level `dodef main()` or `funemp main()` is automatically invoked after imports and top-level initialization. `define` declares a nested helper inside either function, a class method, or a file-scope helper in a `.hlypp` header library. A `funemp` function may use `give;` for an early exit but cannot return a value. See [the grammar guide](docs/GRAMMAR.md) for the mandatory brace rules.

Y++ also exposes embedded standard libraries through `!#entryuse`: `core`, `math`, `mathx`, `string`, `strings`, `stringx`, `convert` (or `conversion`), `logic`, `geometry`, `geometry3d`, `physics`, `statistics`, `testing`, and `validation`. These load the matching embedded `.hlypp` helpers into the current program environment. `string` loads both string helper libraries. See [the entry package example](examples/entryuse.ysrpp).

## Classes and objects

Y++ supports classes, per-instance fields, methods, constructors, single inheritance, and dynamic method dispatch:

~~~text
class Counter {
    stash value = 0;

    define init(start) {
        this.value = start;
    }

    define add(amount) {
        this.value = this.value + amount;
        give this.value;
    }
};

stash counter = Counter(10)
yout || counter.add(5) || finl
~~~

Use `class Child extends Parent` for single inheritance. The inherited class body initializes the same object before the child body, and child methods can override inherited methods. `this.member` accesses the current instance. See [the grammar guide](docs/GRAMMAR.md) for current limits.

## Runtime capabilities

The Y_ interpreter core has been ported into YXX's C runtime and linked into a C++20 executable. It provides:
- Values: void, number, string, boolean, function, and memory.
- Nested environments, lexical closures, top-level `dodef` and `funemp` functions, function-local `define` helpers, recursion, and give.
- Brace-delimited `when` / `else` conditionals and `repeatwhile` loops, plus `escape`.
- writescrn >^ and errstate <^.
- Custom variables using !$name and braced custom names.
- Stream input with `yin || variable ||` and optional prompts with `yin || "prompt" || variable ||`.
- Input capture with `lineread(yin || variable;)`, which stores the input in the named variable for later use by `yout`.
- Embedded !#inclib %path.hlypp%, external !#libinc "path.hlypp", and external !#adeq "path.yaq" imports.
- Checked byte buffers using memdesig, memread, and memwrite (up to 16 MiB).
- Y_'s math, geometry, numeric conversion, predicates, aggregation, and string built-ins.
- A persistent interactive prompt when ylang++ is run without a source file.
- Import-depth and loop-iteration limits.

The original Y_ runtime's semantics and vocabulary are retained. YXX-specific file extensions are used for source and header libraries.

## Y_ module interoperability

Y++ can load a separately compiled Y_ module (`.ysrm`) before running a `.ysrpp` program. The module is built by Y_ with `gyy --module`; it is a loadable native library containing the Y_ runtime and the selected Y_ source modules. Y++ loads it through a small versioned C ABI (`y_module_abi_version`, `y_module_name`, and `y_module_run`). The Y_ module executes with its own Y_ runtime environment; it is not parsed as Y++ and does not share Y++ variables or objects. This first ABI milestone provides reliable module loading and execution. Cross-language value/function exports and shared object marshalling remain future work.

Example:

~~~sh
# In the Y_ repository
gyy --module examples/interop_module.ysrc -o interop_module.ysrm

# In the YPP repository
./ylang++ --y-module ./interop_module.ysrm examples/interop_host.ysrpp
~~~

The `.ysrm` file is a platform-native shared library, so build it for the same operating system and architecture as the Y++ host. On Linux it is loaded with the platform dynamic loader; on Windows it is loaded as a DLL.

## C++ interoperability

The public C-compatible bridge is include/ypp/bridge.h. A C++ host can register functions before starting the interpreter:

~~~cpp
#include "ypp/bridge.h"

extern "C" int add_native(const YPPValue *args, size_t count,
                      YPPValue *result, char *error, size_t error_capacity) {
    if (count != 2 || args[0].kind != YPP_VALUE_NUMBER ||
        args[1].kind != YPP_VALUE_NUMBER) {
        (void)error;
        (void)error_capacity;
        return 0;
    }
    result->kind = YPP_VALUE_NUMBER;
    result->number_value = args[0].number_value + args[1].number_value;
    return 1;
}

int main(int argc, char **argv) {
    ypp_register_native("add_native", add_native);
    return ypp_runtime_main(argc, argv);
}
~~~

Registered host functions are callable from YXX source like ordinary functions. Supported bridge values are void, number, string, and boolean. String results are copied by the runtime before the callback returns. The bundled CLI registers cpp_add as a working example.

This is a host-function ABI bridge, not a general C++ header parser or automatic binding generator. The interpreter continues to use the Y++ runtime; `gy++` is a separate ahead-of-time native compiler that emits LLVM IR for the currently supported source subset. General C++ class/object marshalling remains future work.

## Library behavior

!#inclib %std/math.hlypp% resolves the embedded library by its filename (math) and executes it in the caller's environment. !#libinc "std/strings.hlypp" reads an external .hlypp file and executes it in the current environment. .hlypp replaces .hly for YXX; .yaq remains the external Adequit extension.

## Examples and tests

- examples/hello.ysrpp demonstrates automatic `dodef main()`, a local `define` helper, conditionals, output, and an embedded library.
- tests/runtime.ysrpp exercises runtime evaluation, recursion, loops, strings, memory, imports, and the C++ host bridge.
- .github/workflows/build.yml builds with both Make and CMake and runs smoke tests.

YXX is experimental. It does not claim C++ language compatibility, static type checking, or a C++ parser. Native compiler coverage is still narrower than interpreter coverage; unsupported constructs are rejected until their LLVM lowering is implemented.


## Y++ syntax entries

Every entry-provided operation uses the \`ytd::\` prefix.

- \`!#entryuse <inout>\` enables \`ytd::yout\`, \`ytd::yin\`, and \`ytd::lineread\`.
- \`!#entryuse <filsv>\` enables \`ytd::filsv || filename;\` to create an empty file. Add a second stream segment to write a variable or expression: \`ytd::filsv || filename.txt || contents;\`.
- \`!#entryuse <err>\` enables \`ytd::yerr\` to write to standard error.

\`ytd::yerr\` only prints the message. It does not change the process status or stop execution; use \`stat 1;\` explicitly to return failure and \`stat 0;\` for success. Existing unqualified stream spellings remain accepted for compatibility.
