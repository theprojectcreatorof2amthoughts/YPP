# Y++ language syntax

Y++ is the C++-inspired member of the Y language family. It shares selected Y_ vocabulary, but has its own stream syntax, entry packages, and runtime conventions. Source programs use .ysrpp; Header Library Y++ modules use .hlypp.

## Program entry and I/O

~~~text
!#entryuse <inout>

dodef main() {
    ytd::yout || "Hello, world!" || finl;
    stat 0;
}
~~~

Top-level statements and imports are processed first. If a top-level `dodef main()` exists, Y++ invokes it automatically once initialization is complete. The automatic entry function must take no parameters. Programs may still use top-level statements without declaring `main`.

- `!#entryuse <inout>` activates the standard input/output entry package.
- `yout || expression || finl` writes a value followed by a newline.
- `yout || expression ||` writes without adding a newline.
- `yin || variable ||` reads one line into a variable without displaying a prompt.
- `yin || "prompt" || variable ||` displays a prompt, then reads one line into the variable.
- Both `yin` forms require `!#entryuse <inout>`; input is stored as a string.
- `lineread(yin || variable;)` performs the input operation and captures its result directly into the named variable, which can then be used by `yout`.
- The prompted capture form is `lineread(yin || "prompt" || variable;)`.
- `yout` accepts multiple stream segments on one line, for example `yout || "Age: " || age || finl`.
- `!#entryuse <inout>` enables `yin`, `yout`, and `lineread`.
- Other embedded entry packages are `core`, `math`, `mathx`, `string`, `strings`, `stringx`, `convert` / `conversion`, `logic`, `geometry`, `geometry3d`, `physics`, `statistics`, `testing`, and `validation`. The `string` entry loads both `strings` and `stringx`.
- `stat expression` sets the process exit status. It must be an integer from 0 through 255.
- Use `input()` or `!#inptype("prompt")` for input.

## Statements

~~~text
stash variable = expression
num integer_variable = expression
dec decimal_variable = expression
dodef function_name(parameter, ...) {
    define local_helper(parameter, ...) {
        statements;
    }
    when condition {
        statements;
    };
    statements;
}
when condition {
    statements;
}
repeatwhile condition {
    statements;
}
funemp function_name(parameter, ...) { ... }
lpdo (num index = start; condition; index = update) {
    statements;
}
give [expression]
defer cleanup_call(arguments)
escape
writescrn >^ expression
errstate <^ expression
memdesig !$buffer, size
memwrite(!$buffer, index, byte)
stash value = memread(!$buffer, index)
~~~

`defer expression;` schedules an expression (normally a cleanup function call) for the end of the current function invocation. Deferred expressions run in last-in, first-out order and still run when the function exits early with `give;` or `give expression;`. A function's deferred cleanups run after its body returns; defers registered by a cleanup function are also drained before that cleanup completes. `defer` is function-scoped, not block-scoped, and is not a substitute for deterministic object destructors or full RAII.

Within `dodef`, `define`, and `funemp` function bodies, nested control-flow blocks (`when`, `else`, `repeatwhile`, and `lpdo`) must end with a semicolon immediately after their closing brace: `};`. Function declaration closing braces do not require a semicolon. Blocks outside those function bodies do not require this semicolon. In a conditional inside a function, write `}; else {`. Brace-free `doit`/`execute`/`done` blocks are syntax errors. Legacy `.ysrc` block syntax remains unchanged. Ordinary statements may be separated by newlines or semicolons. `##` begins a line comment. `give` returns from the current function; `escape` exits the nearest active loop. Top-level value-returning functions use `dodef`; no-value functions use `funemp`, which behaves like C++ `void`. `funemp` functions may use `give;` to exit early, but `give expression;` is rejected. A `define` helper may only be declared inside a `dodef` or `funemp` function and is local to that function invocation. Class methods and constructors retain `define` inside class bodies. A `.hlypp` header library may also declare `define` helpers at file scope.

## Classes and objects

~~~text
class Counter {
    stash value = 0;

    define init(start) {
        this.value = start;
    };

    define add(amount) {
        this.value = this.value + amount;
        give this.value;
    };
};

class BonusCounter extends Counter {
    define add(amount) {
        this.value = this.value + amount * 2;
        give this.value;
    };
};

stash counter = Counter(10)
yout || counter.add(5) || finl
yout || counter.value || finl
~~~

- `class Name { ... }` declares a class.
- `class Child extends Parent { ... }` declares a single-inheritance relationship.
- `stash field = value` inside a class body initializes a per-instance field.
- `define method(parameters) { ... }` declares an instance method inside a class body.
- `define init(parameters) { ... }` is the optional constructor; class calls create instances and pass constructor arguments to `init`.
- `this.field` reads or assigns a field on the current instance.
- `object.method(arguments)` invokes a method. Child methods override inherited methods.

Class bodies initialize parent-to-child. Fields and methods currently share the instance namespace; explicit public/private/protected access control, static members, destructors, multiple inheritance, and virtual annotations are not implemented yet. Object lifetimes are managed by the runtime; deterministic RAII/destructor semantics are a future milestone.

## Values and operators

Runtime values include an internal empty value, numbers, strings, yes, no, functions, and memory buffers. Declare integer variables with `num` and decimal variables with `dec`; both are numeric values in the current runtime. Empty values and no are falsey; other values are truthy.

Operators include +, -, *, /, %, **, //, .., ==, ~=, <, <=, >, >=, both, either, and unary invert. + concatenates two strings; .. is the explicit string concatenation operator. both and either short-circuit and return operand values. The `||` token is reserved for Y++ stream output and is not the logical OR operator.

## Custom variables and directives

- `!$name` accesses a custom variable. Braced custom names may contain punctuation or spaces.
- `!#inptype("prompt")` reads one line and returns a string; end-of-file returns void.
- `!#entryuse <inout>` enables `yout` stream output and `yin` stream input.
- `!#inclib %path.hlypp%` executes an embedded .hlypp library.
- `!#libinc "path.hlypp"` executes an external .hlypp library.
- `!#adeq "path.yaq"` executes an external Adequit helper in the caller's environment.

The embedder maps a library by its filename without the .hlypp suffix. Duplicate library basenames are rejected at build time. Nested imports have a depth limit of 64.

## Built-ins

The runtime includes:
- type, tostring, tonumber, length, input
- memread, memwrite
- abs, sqrt, floor, ceil, round, pow, min, max, sin, cos, tan, log, exp, sign
- isnumber, isstring, isboolean, isvoid, isfinite, isnan
- upper, lower, contains, startswith, endswith, substring, charat, replace, repeat, reverse
- sum, average, clamp, lerp, hypot, atan2, radians, degrees

String indexing and lengths are byte-based. Memory allocation is capped at 16 MiB and loops are capped at one million iterations.

## C++ host bridge

A host C++ program includes ypp/bridge.h, registers callbacks with ypp_register_native, then starts the runtime. Native callbacks can exchange void, number, string, and boolean values. See the README for a complete example.

Y++ remains experimental and does not claim C++ source compatibility or full C++26 conformance.


## Syntax entries

Every entry-provided operation is qualified with \`ytd::\`.

- \`!#entryuse <inout>\`: enables \`ytd::yout\`, \`ytd::yin\`, and \`ytd::lineread\`.
- \`!#entryuse <filsv>\`: enables \`ytd::filsv || filename;\` to create an empty file. Use \`ytd::filsv || filename || contents;\` to write a variable or expression.
- \`!#entryuse <err>\`: enables \`ytd::yerr || message;\` to write to standard error.
- \`!#entryuse <extlib>\`: enables `lpdo` counted loops and `ytd::timeo || seconds;` delays.

The `ytd::timeo` duration may be fractional; negative, non-numeric, infinite, and greater-than-86400-second values are rejected. `lpdo` requires an initializer, condition, and assignment update. Error output does not implicitly set the process exit status. Use `stat 1;` explicitly to return failure; `stat 0;` returns success.


## Modern standard-library headers

Standard `.hlypp` libraries use the same brace-based `dodef` declarations as `.ysrpp` programs. They can also expose object-oriented APIs with `class`, per-instance `stash` fields, `define` constructors and methods, `this`, and method calls. Existing procedural helper functions remain available for compatibility. Examples include `Point2D` and `Circle2D` in `std/geometry.hlypp`, `Vector3D` and `Sphere3D` in `std/geometry3d.hlypp`, `Temperature` in `std/convert.hlypp`, `PhysicsBody` in `std/physics.hlypp`, `SamplePair` in `std/statistics.hlypp`, `MathValue` in `std/math.hlypp`, and `StringBuilder` in `std/strings.hlypp`.

Run `make test-modern-headers` to test these headers through both the interpreter and `gy++`'s LLVM runtime-compatibility path.
