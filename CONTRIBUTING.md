# Contributing to aicc

aicc is built by taking small, incremental steps and committing each
one. The git history is the source of truth for how the project
evolved: one stage per commit, each stage adds a single testable
feature, each stage passes three acceptance gates.

## The three gates

Every commit on `main` must pass:

1. `make test` — the integration test suite built against the
   stage-1 aicc.
2. `make selfhost` — aicc compiles its own source; stage-2 and
   stage-3 output must be byte-identical.
3. `AICC=./stage2/aicc ./test/test.sh` — the self-hosted aicc also
   passes the full test suite. `make verify` runs all three in one
   invocation.

CI (`.github/workflows/ci.yml`) runs `make verify` on macOS arm64
for every push / pull request.

## Workflow for a new feature

1. Pick a topic — ideally one bullet from the "directions" list in
   the README or the project tracker.
2. Design the change in your head (or in a scratch note). Keep it
   small — a stage should be one concept.
3. Edit the relevant files under `src/`.
4. Add at least one integration test in `test/test.sh`
   (`assert`, `assert_raw`, or `assert_file`). Tests take negligible
   wall time; err on the side of many small asserts.
5. Run `make verify`. If it fails, fix first. Do not push red.
6. Update **all nine** README translations — if you added a user-
   visible feature, describe it in each. The pattern is a short
   paragraph near the section that already covers the related topic.
7. Commit with a title of the form `Stage NN: <topic>`, and a body
   that explains *why* the change exists and *how* the codegen /
   parser / preprocessor path is wired. Call out any pre-existing
   bugs you had to fix to make the stage work.

## Code style

* Match the surrounding indentation (4 spaces) and brace style.
* Prefer clarity over cleverness. `static` everything local to a
  file. Mention the reason in a short comment only when the *why*
  isn't obvious from reading the code.
* Don't add comments describing what a symbol does when its name
  already does that.
* Don't add error-handling for paths that can't happen. Trust your
  own data structures.

## File layout

See [`docs/architecture.md`](docs/architecture.md) for the full
pipeline layout.

* `src/` — compiler source.
* `include/` — the minimal libc headers aicc ships.
* `test/` — integration tests + driver + a few end-to-end C programs.
* `docs/` — design notes.

## Reporting bugs

Small reproducer first, then commit:

```sh
./aicc -e 'int main() { /* the thing that trips it */ }' -o /tmp/bug.s
```

Capture the shortest C source that reproduces the issue, paste the
error / mis-compilation output, and if you have a fix in mind describe
what should change.

## Licence

Same as the rest of the repository.
