# aicc architecture

aicc is a single-pass C compiler that walks the source text through a
fixed pipeline and emits arm64 Darwin assembly. No intermediate
representation, no register allocator, no optimisation pass — the
design is built around clarity and the ability to self-host rather
than code quality.

```
src.c ──▶ tokenize ──▶ preprocess ──▶ parse ──▶ codegen ──▶ foo.s
          splice         macros        AST       arm64 asm
          lines          includes      types
          strings        conditionals  locals
```

## Files

| File | Role |
|------|------|
| `src/aicc.h` | All shared structs and public prototypes — Token, Type, Member, Obj, Node, Relocation, Macro. |
| `src/tokenize.c` | Splices line continuations, joins adjacent string literals, scans characters / numbers / keywords / punctuators. Runs before the preprocessor; string joining is re-run at the end of `preprocess()` so macro-expanded adjacent strings also fuse. |
| `src/preprocess.c` | `#include` resolution, macro table, `#if` constant-expression evaluator, `defined` / `__has_include` / `__has_feature` / `__has_builtin` folding, `#line` / `#pragma once` / `#include_next`, builtin macros (`__FILE__`, `__COUNTER__`, `__DATE__`, `__builtin_*`). |
| `src/parse.c` | Recursive-descent parser that produces an `Obj *prog` linked list. Also owns the type rules, compile-time constant evaluator (used by `#if` and `enum` / array size / bit-field width / `_Static_assert` / `_Generic`), and the scope chain for typedefs / tags / variables. |
| `src/type.c` | `Type` factories (`pointer_to`, `array_of`, `func_type`, `copy_type`), `is_integer` / `is_flonum` / `is_numeric`, and the `add_type` walker that back-fills `node->ty` after the parser has built a subtree. |
| `src/codegen.c` | Straight-line arm64 Darwin codegen: `gen_addr` (lvalues), `gen_expr` (rvalues), `gen_stmt`. Every expression round-trips through the stack via `push()`/`pop(reg)`; a tiny per-function pre-pass reserves x29-relative scratch slots for struct-by-value returns and large-struct arg buffers. |
| `src/main.c` | The CLI driver: argv parsing for `-I` / `-D` / `-U` / `-o` / `-c` / `-e` / `-E` / `--version` / Makefile-noise swallowing, assembler invocation for `-c`. |
| `include/` | Minimal libc headers bundled alongside aicc so `#include <stdio.h>` etc. work even without a C toolchain worth of headers on the machine. |
| `test/` | Integration tests. `test.sh` is a shell harness with `assert`, `assert_raw`, `assert_file`; `driver.c` is a small helper library every test links against; `programs/` holds end-to-end programs. |

## Pipeline in more detail

**Tokenize.** Reads the whole source buffer, joins `\`+newline`, scans
one token at a time. Each `Token` carries `loc` (into the source
buffer), `len`, `line_no`, `file`, and kind-specific fields — `val`
for integer literals, `fval` + `ty` for floats, `str` for decoded
string literals. After producing the full list, adjacent string
literals are fused; keyword-looking identifiers are converted to
`TK_KEYWORD`.

**Preprocess.** Walks the token list, handling `#include` / `#define`
/ `#ifdef` / `#if` / `#else` / `#elif` / `#endif` / `#undef` /
`#pragma` / `#error` / `#warning` / `#line`. Macro expansion is
rescanned (so nested / self-nesting macros terminate correctly). The
macro table is a simple singly-linked list — most recently defined
wins, so `-DDEBUG` layered before a conflicting built-in overrides
cleanly.

**Parse.** Recursive-descent. Built top-down: `program` → `function-
definition` / `global-variable`, with the statement / declaration
grammars below. Scopes (`VarScope`, `TagScope`, `TypedefScope`) are a
stack of linked lists with a saved pointer snapshot at function entry.

**Type.** `add_type` runs over each statement as it's produced by
the parser and fills in `node->ty` bottom-up. For binary ops it
implements simplified "usual arithmetic conversions": widen to the
bigger operand's type, let `unsigned` win on ties, and promote to
`double` / `float` if either side is floating.

**Codegen.** `emit_data` dumps every global variable's bytes and
relocations. `emit_text` emits one function at a time; the prologue
saves `x29` / `x30`, allocates the local frame, stores each incoming
argreg into the param's slot, then `gen_stmt` walks the body. All
expressions flow through `x0` for scalars, `d0` / `s0` for
floating-point, or "address of the struct" for aggregates; pushes go
into 16-byte stack slots to keep `sp` 16-aligned.

## Self-hosting loop

`make selfhost` runs the classic three-stage bootstrap:

1. stage-1 `./aicc` = `cc` compiles `src/*.c`.
2. `stage2/aicc` = stage-1 `aicc` compiles `src/*.c`.
3. `stage3/aicc` = `stage2/aicc` compiles `src/*.c`.

If stage 2's output matches stage 3's output byte-for-byte, we've hit
the classic compiler fixed-point correctness condition. The
per-commit `make verify` target additionally runs the integration
test suite under both the stage-1 and the self-hosted compiler — a
stage isn't done until *both* pass.

## What is intentionally missing

* Optimisation. Every expression round-trips through the stack.
* A real register allocator. The peephole pass only fuses an
  immediate push/pop roundtrip into a `mov`.
* Detailed diagnostics: aicc bails on the first error, there is no
  warning framework, and no colour output.

These are tracked in the "what aicc does not do" section of the main
README.
