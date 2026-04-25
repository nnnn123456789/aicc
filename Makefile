CFLAGS = -std=c11 -g -O0 -Wall -Wno-switch
SRCS = $(wildcard src/*.c)
OBJS = $(SRCS:.c=.o)

aicc: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

$(OBJS): $(wildcard src/*.h)

test: aicc
	./test/test.sh

# Self-hosting: have the stage-1 aicc compile itself into stage2/aicc,
# then have that aicc compile itself into stage3/aicc, and verify the
# two generations produce byte-identical assembly (classic 3-stage
# bootstrap fixed-point check).
AICC_SRCS = src/main.c src/tokenize.c src/parse.c src/type.c src/codegen.c src/preprocess.c

stage2/aicc: aicc $(AICC_SRCS)
	@mkdir -p stage2
	@for f in $(AICC_SRCS); do \
	    out=stage2/`basename $${f%.c}.s`; \
	    ./aicc $$f > $$out || exit 1; \
	done
	cc -o $@ stage2/*.s

stage3/aicc: stage2/aicc
	@mkdir -p stage3
	@for f in $(AICC_SRCS); do \
	    out=stage3/`basename $${f%.c}.s`; \
	    ./stage2/aicc $$f > $$out || exit 1; \
	done
	cc -o $@ stage3/*.s

selfhost: stage3/aicc
	@for f in $(AICC_SRCS); do \
	    name=`basename $${f%.c}.s`; \
	    diff -q stage2/$$name stage3/$$name || exit 1; \
	done
	@echo "selfhost OK: stage2 and stage3 produce identical assembly"

# Full acceptance gate: stage1 passes, selfhost fixed-point holds, and
# the self-hosted stage2/aicc also passes every integration test.
verify: aicc
	@$(MAKE) --no-print-directory test
	@rm -rf stage2 stage3
	@$(MAKE) --no-print-directory selfhost
	@echo "--- stage2/aicc running the test suite ---"
	@AICC=./stage2/aicc $(MAKE) --no-print-directory test
	@echo "verify OK: stage1 tests + selfhost + stage2 tests all green"

# Emit a compile_commands.json so clangd / IDE tooling see the
# same flags the real build uses. Regenerate whenever you add or
# remove source files.
compile_commands.json:
	@printf '[\n' > $@
	@first=1; for f in $(SRCS); do \
	    if [ $$first -eq 0 ]; then printf ',\n' >> $@; fi; \
	    first=0; \
	    printf '  { "directory": "%s",\n' "$$PWD" >> $@; \
	    printf '    "file": "%s",\n' "$$PWD/$$f" >> $@; \
	    printf '    "command": "cc $(CFLAGS) -c %s -o %s/%s.o" }' \
	           "$$PWD/$$f" "$$PWD" "$${f%.c}" >> $@; \
	done
	@printf '\n]\n' >> $@
	@echo "wrote $@"

# Benchmark: time aicc compiling its own source tree. aicc is fast
# enough that a single full self-compile takes well under a second,
# so we time `BENCH_ITERS` runs (default 20) of the whole src/ tree
# and report seconds + a derived "ms per full self-compile" figure.
# Override with e.g. `make bench BENCH_ITERS=5`.
BENCH_ITERS ?= 20

bench: aicc
	@echo "Self-compile benchmark — $(BENCH_ITERS) runs of all src/*.c"
	@start=`perl -MTime::HiRes=time -e 'printf "%.6f", time'`; \
	for i in `seq 1 $(BENCH_ITERS)`; do \
	    for f in $(AICC_SRCS); do ./aicc $$f > /dev/null || exit 1; done; \
	done; \
	end=`perl -MTime::HiRes=time -e 'printf "%.6f", time'`; \
	perl -e 'my $$d = $$ARGV[1] - $$ARGV[0]; \
	         my $$n = $$ARGV[2]; \
	         printf "  %d iterations: %.3fs total\n", $$n, $$d; \
	         printf "  per self-compile: %.1f ms\n", $$d * 1000.0 / $$n;' \
	         "$$start" "$$end" "$(BENCH_ITERS)"

clean:
	rm -f aicc src/*.o tmp* compile_commands.json
	rm -rf stage2 stage3

.PHONY: test clean selfhost verify compile_commands.json bench
