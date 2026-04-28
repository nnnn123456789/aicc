# AICC — Artificial Intelligence C Compiler

**Read this in:** English · [中文](README.zh.md) · [Français](README.fr.md) · [Deutsch](README.de.md) · [Español](README.es.md) · [Русский](README.ru.md) · [日本語](README.ja.md) · [한국어](README.ko.md) · [العربية](README.ar.md)

A small C compiler targeting `arm64-apple-darwin` (Apple Silicon macOS),
written from scratch and built up across ~90 incremental stages. aicc
compiles a useful subset of C — large enough that it compiles **itself**
byte-for-byte.

The compiler was conceived and implemented collaboratively between a
human driver and an AI assistant, one small stage per git commit, which
is where the "AI" in the name comes from.

---

## Quick start

```sh
make                          # build ./aicc using the system cc
make test                     # run the integration test suite
make selfhost                 # rebuild aicc with aicc twice, diff the two stages
make verify                   # full acceptance: test + selfhost + stage2 tests
make bench                    # time a self-compile (default 20 iterations)
make compile_commands.json    # emit a file clangd/IDE tooling can read
```

Continuous integration runs `make verify` on macOS arm64 for every
push / pull request (see [.github/workflows/ci.yml](.github/workflows/ci.yml)).

Compile and run a program:

```sh
./aicc hello.c -o hello.s        # or: ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

Inline mode for quick experiments:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

Add extra system-header search paths with `-I`:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

Pass `-c` to run the output through the system assembler and emit
a Mach-O object file directly:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` stops after preprocessing and prints the resulting token
stream on stdout; useful for poking at macro expansions:

```sh
./aicc -E foo.c
```

Dependency output is supported via the usual `-M` family: `-M`
prints a Makefile rule naming every file pulled in by `#include`;
`-MM` trims system headers out of that list; `-MD` does a normal
compile and *also* writes a `.d` file alongside. `-MF <file>`
overrides the output path and `-MT <target>` overrides the rule
target. Handy for `make -include .d` incremental builds.

Common Makefile flags (`-std=`, `-Wall` / `-W…`, `-f…`, `-O…`,
`-g`, `-pipe`, `-pthread`, `-ansi`, `-pedantic`, `-m…`, `-L…`,
`-l…`, `-Wl,…`, `-S`) are accepted and silently discarded so aicc
can be dropped into an existing build script without prompting a
flag-renaming pass.

A trailing "`-`" for `<file>` reads from stdin. Symmetrically,
`-o -` writes the result to stdout instead of a file. Response
files are supported too — prefix a path with `@` (as in
`aicc @build.flags foo.c`) and aicc splices the file's contents
into argv one argument per line.

---

## What aicc supports

### Types

| Category | Specifics |
|---|---|
| Scalars | `void`, `char` (1 byte), `_Bool` (1), `short` (2), `int` (4), `long` (8), `float` (4), `double` (8; `long double` also maps here). `<stdbool.h>` provides `bool`/`true`/`false`. Float constants like `3.14` or `1e6` parse to `double`, with `f`/`F` suffix for `float`. |
| Derived | pointers, arrays (multi-dimensional), function pointers |
| Aggregates | `struct` and `union` (with tags, forward declarations, recursion like `struct Cell { struct Cell *next; }`, anonymous nested `struct { ... };` / `union { ... };` whose members are reachable directly on the outer aggregate, bit-fields `int x:3;` / `unsigned x:4;` — read via shift + sign-extend (signed) or zero-extend (unsigned), written via a read-modify-write of the containing storage unit, and flexible array members `T xs[];` at the tail of a struct that contribute 0 bytes to `sizeof`) |
| Named | `typedef`, `enum` |
| Qualifiers | `const`, `volatile`, `restrict`, `inline`, `_Noreturn`, `_Thread_local` / `__thread` / `thread_local` (TLS keywords accepted, lowered to ordinary static — aicc is single-threaded), `_Alignas`, `_Atomic` / `_Atomic(T)` (all accepted, no behavioural effect — aicc is single-threaded so atomics degrade to plain ops); `signed` / `unsigned` with full unsigned semantics — zero-extending loads, `udiv`/`urem`, `lsr` for right shift, and `lo`/`ls`/`hi`/`hs` comparisons, widened with C's usual arithmetic conversions. GCC double-underscore aliases are accepted everywhere: `__const__`, `__volatile__` / `__volatile`, `__restrict__` / `__restrict`, `__signed__`, `__inline__` / `__inline`, and `__extension__` (consumed silently). `asm` / `__asm__` statements are parsed and discarded. |
| Storage classes | `static` (file- and function-scope), `extern` |
| Type inference | `auto` (C23) and `__auto_type` (GCC extension): type deduced from the initializer expression, equivalent to `typeof(initializer)`. An initializer is required. |
| Type specifier combinations | `long long`, `short int`, `int const`, etc. (order-insensitive) |

### Operators

All of `+ - * / %`, `== != < <= > >=`, `& | ^ << >>`, `&& ||` (short-circuit),
`! ~`, unary `+ -`, `&` / `*` for address/dereference, pre/post `++` and `--`,
every compound assignment (`+= -= *= /= %= &= |= ^= <<= >>=`), the comma
operator, ternary `?:`, `sizeof(expr)` and `sizeof(type)`, `_Alignof(expr)` and
`_Alignof(type)` (with `alignof` / `__alignof__` as aliases), `typeof(expr)` and `typeof(type)`
in declaration specifiers, GCC statement expressions `({ stmts; expr; })`,
C-style casts `(type)expr`, `a.b`, `a->b`, `a[i]`.

### Literals

Integer literals in decimal, `0x…` hex, `0…` octal, and GCC-style
`0b…` binary, with optional `L`/`U` suffixes (accepted but not
differentiated). Floating-point literals in decimal (`3.14`,
`1e6`) and hexadecimal-with-exponent (`0x1.8p+2`) forms; `f`/`F`
makes them `float`. C23 digit separators are accepted in every
numeric literal — `1'000'000`, `0xff'ff'ff`, `0b1010'1010`,
`1'500.0e-3` — the apostrophes are stripped at tokenisation. Character literals `'a'` including the common
escapes (`\a \b \t \n \v \f \r \0 \\ \' \"`). String literals
`"hello\n"` become anonymous globals. Adjacent string literals are
concatenated at tokenisation time (`"ab" "cd"` → `"abcd"`). Wide
and Unicode-prefixed variants are all supported — `L"…"` /
`wchar_t` map to `int` (4 bytes), `U"…"` / `char32_t` to
`unsigned int`, `u"…"` / `char16_t` to `unsigned short` (2 bytes),
and `u8"…"` stays narrow. Each code point sits little-endian in a
slot of the appropriate width. The character forms `L'c'`, `U'c'`,
`u'c'`, `u8'c'` likewise evaluate to the corresponding code point.

### Statements

`if`/`else`, `while`, `do { ... } while (cond);`, `for` (including
C99 `for (int i = 0; ...; )`), `switch`/`case`/`default` (case labels
accept any constant expression, including enum names; GCC `case LO ...
HI:` range labels are also supported), `break`,
`continue`, `goto` with labels (forward references resolved), `return`
(with or without a value), blocks `{ ... }`, expression statements,
empty statements.

GCC labels-as-values are also supported: `&&label` yields a `void *`
pointing at the label, and `goto *expr;` dispatches to it — useful
for threaded interpreter cores.

### Declarations and initializers

```c
int g = 42;                     // scalar global, evaluated at compile time
int arr[] = {1, 2, 3};          // array, size deduced
int a[10] = {[5] = 42};         // designated array initializer
int r[6] = {[0 ... 4] = 9};     // range designator (GCC extension)
char msg[] = "hello";           // char array from string literal
char *tbl[] = {"a", "b", "c"};  // array of string-literal pointers
struct Point p = {.y = 7, .x = 5};  // designated struct initializer
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // compound literal (anonymous)
f(&(struct Point){5, 7});            // compound literal, taken by address
```

Local declarations support the same brace forms (for arrays and
structs); struct brace init zero-fills first, then applies given
members. Pointer and array globals can initialise from `&var` or from
string literals, producing proper relocations.

`_Static_assert(expr, "msg");` is honored at file scope or block
scope: the expression is evaluated at parse time, and the compile
stops with `error: static assertion failed: msg` if it is zero. The
C23 message-less form `_Static_assert(expr);` and the keyword alias
`static_assert` (also C23) are both accepted.

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` selects the arm whose
association type matches `ctrl`'s type; matching is structural
(kind + pointer/array base). The other arms are parsed but
discarded. The GCC builtin `__builtin_choose_expr(const_expr, then,
else)` is similar but selects on a compile-time integer condition;
the unchosen arm is parsed but neither type-checked nor evaluated.

Variable-length arrays are supported at function scope: `T arr[n]`
where `n` is any runtime expression allocates on the stack (`sub sp,
sp, size` rounded to 16 bytes), and the allocation is cleaned up
automatically when the function returns (the epilogue resets `sp`
from `x29`). aicc lowers the VLA by rewriting the declaration into a
`T *` slot and emitting a statement-level `ND_VLA_ALLOC` that stores
the new `sp` into the slot. The practical trade-off is that
`sizeof(arr)` returns pointer size rather than the true allocation
— element access and pointer decay all work as expected. Variably-
modified parameter types like `int f(int n, int a[n])` parse too:
earlier parameters are bound into the param-list scope while the
later ones are parsed, and array parameters (fixed or VLA) decay to
`T *` on the way out, matching standard C.

Attribute specifiers are accepted in both the GCC
`__attribute__((...))` and the C23 / C++11 `[[name(...)]]` forms,
wherever vendor headers or modern C23 code place them (before a
declarator, between `struct`/`union` and the tag, after a declarator,
or at statement position for things like `[[fallthrough]];`). Most
attributes are syntactically consumed and otherwise ignored, but
two are honoured for struct types: `packed` (and `__packed__`)
removes inter-member padding and forces the struct's alignment to 1,
and `aligned(N)` (and `__aligned__(N)`) raises the struct's
alignment — and therefore its `sizeof` — to at least N. Both forms
are recognised pre-tag and post-brace, e.g.
`struct __attribute__((packed)) S { ... }` and
`struct S { ... } __attribute__((packed))`.

`_Alignas(N)` (and the equivalent `__attribute__((aligned(N)))`) on
an individual variable declaration raises that variable's storage
alignment: globals get a stronger `.p2align` directive and locals are
laid out at a stack offset rounded up to N. `#pragma pack(N)`,
`#pragma pack(push, N)`, `#pragma pack(pop)`, and `#pragma pack()`
work as a position-indexed cap on member alignment for any struct
definition that follows; the preprocessor emits a synthetic position
marker into the token stream so each struct picks up the pack value
that was active at its source position.

### Functions

Definitions, prototypes (`int f(int, int);`), and recursive calls.
Parameters up to 8 are passed in `x0`–`x7` per the Darwin arm64 ABI.
Variadic calls (e.g. `printf`) pass variadic args on the stack per
Apple's ABI, so `printf("%d\n", 42)` really calls libc `printf`.
Variadic receivers work through a built-in `va_list`/`va_start`/
`va_arg`/`va_end` (from `<stdarg.h>`).

Structs of any size may be passed and returned by value. Two paths
per AAPCS64: structs ≤ 16 bytes are split into one or two
consecutive GPRs (low 8 bytes first), and on return the caller
spills `x0`/`x1` into an x29-relative scratch. Structs > 16 bytes
take the hidden-pointer path — the caller memcpys the argument into
a caller-side buffer and passes its address as an ordinary pointer,
and for returns it hands the destination buffer to the callee in
`x8`, which the callee writes to directly before `ret`.

Float/double arguments ride in the separate `d0`–`d7` queue
(single-precision uses the `s0`–`s7` view of the same registers);
integer and float queues advance independently, and doubles come
back in `d0`.

K&R old-style function definitions are accepted too:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

The parameter list is just identifiers and the types come from
declarations between `)` and `{`; any name missing from that list
keeps the implicit `int`. Narrow integer params (`char`, `short`)
and `float` params all work — default argument promotions at the
call site (char/short → int, float → double) hand the callee
whatever it declared, and the callee reads the narrow slot back
out of the wider register.

Function pointers work end-to-end: `int (*fp)(int, int) = add;
fp(1, 2);`. Arrays of function pointers are fine too. Complex
declarators compose: `int (*p)[3]` (pointer to array), `int
*(*fp)(int *)` (pointer to function returning pointer), and even
`int (*pick())[3]` (function returning pointer to array) all
parse and run.

### Preprocessor

`#include "file"` resolves relative to the including file's directory.
`#include <file>` walks a small list of search paths (currently the
bundled `include/` directory plus an absolute path into this repo).
`#define NAME body` creates object-like macros; empty bodies still
count as "defined" (so include guards work). `#define F(a, b) body`
creates function-like macros; args are parsed at the call site with
paren-matching depth tracking, substituted positionally into the body,
and the result is rescanned for nested macro calls. A trailing `...`
in the param list makes the macro variadic — the rest of the arguments
collect into `__VA_ARGS__` and can be forwarded unchanged. `__VA_OPT__(tokens)`
(C23/GCC) expands to `tokens` when `__VA_ARGS__` is non-empty and to nothing
otherwise; zero variadic arguments are allowed without a trailing comma.
`#undef` shadows a macro
back to undefined. `#ifdef` / `#ifndef` / `#if` (full C constant-
expression: arithmetic, comparisons, `&&`/`||`/`!`, bitwise, shifts,
ternary, and `defined(X)` / `defined X`) / `#elif` / `#else` /
`#endif` with proper nesting. `#error` aborts compilation with the
message; `#warning` prints to stderr and continues; `#pragma` is
accepted but ignored.
Macro replacement is identifier-level. Backslash-newline line
continuations are spliced out before tokenisation, so multi-line
`#define` directives and long source lines both work.

A small set of predefined macros is always available: `__FILE__`
(the containing source file, as a string literal), `__LINE__` (the
current line number), `__COUNTER__` (monotonically-increasing
integer), `__DATE__` and `__TIME__` (compile-time strings); platform
tags `__APPLE__`, `__aarch64__`, `__arm64__`, `__AICC__`,
`__STDC__`, `__STDC_HOSTED__` (each defined as `1`);
`__STDC_VERSION__` (`201112L`); LP64 sizing macros
`__SIZEOF_INT__`, `__SIZEOF_LONG__`, `__SIZEOF_SHORT__`,
`__SIZEOF_POINTER__`, `__SIZEOF_SIZE_T__`, `__SIZEOF_PTRDIFF_T__`,
and `__LP64__`.

`_Pragma("...")` is parsed and ignored (equivalent to `#pragma`).
`#pragma once` is honored — the containing path is remembered, and
later `#include`s of the same file are skipped. `#include_next` is
accepted and treated as `#include`. `#line N "file"` remaps the
line/file for subsequent tokens (affects `__LINE__` / `__FILE__`
and diagnostics). C23 `#embed "file"` / `#embed <file>` reads the
given file as raw bytes and expands to a comma-separated list of
integer literals, one per byte — handy for baking binary blobs
into a `static const unsigned char buf[] = { #embed "blob" };`.

`__has_include(<foo.h>)` / `__has_include("foo.h")` routes through
the same search path as a real `#include` and returns `1` or `0`.
`__has_feature(...)` / `__has_builtin(...)` / `__has_attribute(...)`
always return `0` so compat shims that branch on them fall back to
the portable path. C99's predefined identifier `__func__` expands
to the enclosing function's name as an anonymous string literal.

A handful of GCC/clang builtins are predefined as macros so code
that peppers them through for optimisation hints still parses and
runs: `__builtin_expect(e, v)` returns `e` (no hint),
`__builtin_unreachable()` becomes `(void)0`, `__builtin_constant_p(x)`
and `__builtin_types_compatible_p(a, b)` both always return `0`
(safe fall-through for portable paths), and
`__builtin_offsetof(T, m)` uses the classic null-pointer trick.
Bit-counting and utility builtins are also provided via statement-expression
macros so they produce correct results without linking to any library:
`__builtin_popcount` / `__builtin_popcountl` / `__builtin_popcountll`
(count set bits), `__builtin_clz` / `__builtin_clzl` / `__builtin_clzll`
(leading zeros), `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`
(trailing zeros), `__builtin_ffs` / `__builtin_ffsl` / `__builtin_ffsll`
(position of least-significant 1, 1-based; 0 if input is 0),
`__builtin_parity` / `__builtin_parityl` / `__builtin_parityll`
(low bit of popcount), `__builtin_bswap16` / `__builtin_bswap32` /
`__builtin_bswap64` (byte reversal), and `__builtin_abs` /
`__builtin_labs` / `__builtin_llabs` (absolute value).
C23 `nullptr` is likewise a predefined macro expanding to
`((void*)0)`, and `<stddef.h>` provides `nullptr_t` as a typedef
for `void *`.

Command-line `-D name[=val]` and `-U name` layer onto the macro
table before preprocessing starts, matching cc/gcc conventions.

Both `#param` (stringize an argument's source text into a C string
literal) and `a ## b` (concatenate two tokens textually, then retokenise)
are supported in macro bodies.

### Bundled headers

`include/` contains trimmed-down prototypes for code that calls libc:

```
ctype.h   errno.h   inttypes.h   math.h      setjmp.h     stdarg.h
stdatomic.h stdbool.h stddef.h   stdint.h    stdio.h      stdlib.h
string.h  sys/wait.h  time.h     unistd.h
```

These are not full C99 headers — they declare only the handful of
functions/types aicc's own source (and the test helpers) reach for.
`stdin`/`stdout`/`stderr` macro-expand to Darwin's real
`__stdinp`/`__stdoutp`/`__stderrp` so the dynamic linker resolves them.
`stddef.h` also defines `offsetof(T, m)` (via the classic
`&((T*)0)->m` trick, which aicc folds to the integer offset at
codegen time).

---

## Self-hosting

`make selfhost` reproduces the 3-stage bootstrap:

```
stage-1 aicc ← cc     (system compiler bootstraps aicc)
stage2/aicc  ← aicc   (aicc compiles its own source)
stage3/aicc  ← stage2/aicc
```

and diffs the assembly from stage 2 against stage 3. They are
byte-for-byte identical — the classic compiler-correctness
fixed-point. Both self-hosted binaries also pass the full test suite
when plugged into `AICC=./stage2/aicc ./test/test.sh`.

---

## What aicc does **not** do

- **Functions**: no `inline`, no nested functions.
- **Optimisation**: no register allocator — every expression
  round-trips through the push/pop stack. A single peephole
  fuses `push();pop(reg);` into `mov reg, x0` when they're
  adjacent, and that's it. Values get sign- or zero-extended to
  64 bits on load and truncated on store. Code is large but
  correct.
- **Debug info**: DWARF line numbers only (`.file` + `.loc`
  directives per source statement, which the system assembler turns
  into a `__debug_line` table in the Mach-O). Enough for `lldb` to
  set breakpoints by C source line; variable / type info is not
  emitted.
- **Error recovery**: a top-level setjmp / longjmp around each
  file-scope declaration lets the parser keep going after an error.
  We skip forward to the next `;` / `}` sync point, resume, and
  collect up to 20 errors in one invocation before giving up.
  Recovery is intentionally coarse — nested-block errors still
  exit the enclosing declaration. On `undefined variable` aicc
  also scans the in-scope bindings for a close match by edit
  distance and adds `did you mean '…'?` when the best candidate is
  plausibly a typo. `-fdiagnostics-format=json` swaps the colored
  header/caret block for one newline-delimited JSON object per
  diagnostic, for editor and IDE integrations that prefer structured
  input.
- **Diagnostics**: errors include `path:line:col: error: ...` with
  the offending source line echoed and a `^` caret underneath.
  Colour is applied to the header and caret when stderr is a TTY
  (and suppressed by `NO_COLOR=1`). A small warnings framework is
  wired up (all four also rolled into `-Wall`): `-Wunused-variable`
  warns on named locals that are never read; `-Wshadow` warns when
  a local declaration reuses a name already in scope (global,
  parameter, or outer block); `-Wreturn-type` warns when a non-void
  function falls off the end without ever hitting a `return`
  (`main` is exempt per the C standard); `-Wformat` counts `%…`
  conversion specifiers in printf-family literal format strings
  (`printf` / `fprintf` / `sprintf` / `snprintf` / `dprintf`) and
  warns when the variadic argument count disagrees. `-Wno-<name>`
  disables an individual warning; `-Werror` promotes warnings into
  hard errors. Names starting with `_` are exempt from the
  identifier-based warnings.

---

## Project layout

```
src/           aicc source (~6 kLOC across 6 .c files + aicc.h)
  aicc.h         shared declarations: Token, Type, Node, Obj, Relocation
  tokenize.c     byte-level lexer, escape handling, BOL tracking
  preprocess.c   #include / #define / conditionals, macro expansion
  parse.c        recursive-descent parser, type checker, const-expr evaluator
  type.c         Type factories, add_type walker
  codegen.c      arm64 emitter (direct assembly, no IR)
  main.c         driver: parses args, pipes tokenize→preprocess→parse→codegen

include/         bundled minimal system headers
test/            integration tests
  test.sh          assert / assert_raw / assert_file driver
  driver.c         helper functions aicc-compiled tests link against
  programs/        whole .c programs compiled end-to-end
docs/
  architecture.md  pipeline walkthrough
CONTRIBUTING.md  workflow + the three acceptance gates
.github/
  workflows/ci.yml GitHub Actions: `make verify` on macOS arm64
Makefile         `make`, `make test`, `make selfhost`, `make verify`,
                 `make compile_commands.json`, `make clean`
```

---

## Development history

aicc is built up one commit at a time, each adding one testable
feature (a "stage"). The stages — visible in `git log` — roughly go:
integer `return` → arithmetic → recursive-descent parser → control
flow → variables → pointers → arrays → functions → types →
preprocessor → self-hosting → floats & structs by value → DWARF
line info → bundled headers → CI. Each stage's commit message
describes what it adds and, where relevant, the ABI/assembly tricks
it relies on.

To see the list:

```sh
git log --oneline --reverse
```
