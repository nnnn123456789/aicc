#include "aicc.h"
#include <unistd.h>
#include <sys/wait.h>

#define AICC_VERSION "0.85"

static void print_help(FILE *fp) {
    fprintf(fp,
"aicc — a tiny self-hosting C compiler targeting arm64-apple-darwin\n"
"\n"
"USAGE\n"
"  aicc [options] <file>\n"
"  aicc [options] -          read source from stdin\n"
"  aicc [options] -e <code>  read inline source from the command line\n"
"  aicc @<response-file>     splice file contents into argv (one arg/line)\n"
"\n"
"MODES\n"
"  -E                preprocess only; emit token stream on stdout\n"
"  -S                emit assembly (default when neither -c nor -E given)\n"
"  -c                emit a Mach-O object file (runs system `as`)\n"
"  -o <file>         write output to <file>; `-o -` writes to stdout\n"
"\n"
"PREPROCESSOR\n"
"  -I <path>         add <path> to the system-header search list\n"
"  -D <name[=val]>   predefine a macro\n"
"  -U <name>         undefine a macro\n"
"\n"
"DEPENDENCIES\n"
"  -M                print Makefile-style deps for the input (to stdout)\n"
"  -MM               as -M but exclude system headers\n"
"  -MD               normal compile, and also write a .d dep file\n"
"  -MF <file>        override the dep output path\n"
"  -MT <target>      override the rule target in the deps output\n"
"\n"
"DIAGNOSTICS\n"
"  -Wall             enable every warning aicc can emit\n"
"  -Wunused-variable / -Wshadow / -Wreturn-type / -Wformat\n"
"                    individual toggles (each with a -Wno-… counterpart)\n"
"  -Werror           promote warnings to hard errors\n"
"  -fdiagnostics-format=json\n"
"                    emit diagnostics as newline-delimited JSON\n"
"  NO_COLOR=1        env var: suppress ANSI colour in diagnostic output\n"
"\n"
"ACCEPTED BUT IGNORED (Makefile noise)\n"
"  -std=<ver>, -f…, -O…, -g, -pipe, -pthread, -ansi, -pedantic,\n"
"  -m…, -L…, -l…, -Wl,…, -S\n"
"\n"
"OTHER\n"
"  --version, -v     print version and exit\n"
"  --help,    -h     this message\n"
"\n"
"See https://github.com/anthropics/aicc for the full README.\n");
}

static void usage(void) {
    print_help(stderr);
    exit(1);
}

static void show_version(void) {
    fprintf(stdout, "aicc %s\n", AICC_VERSION);
    exit(0);
}

// Read a `@file` response file: slurp the bytes, split by whitespace,
// and splice those tokens into argv in place of the original `@file`.
// Returns a freshly built (argc, argv) pair; on any error we just
// return the inputs unchanged so the caller can report a nicer
// diagnostic later.
static void expand_response_files(int *argc_io, char ***argv_io) {
    int argc = *argc_io;
    char **argv = *argv_io;

    // Quick scan: do we have anything to expand?
    int any = 0;
    for (int i = 1; i < argc; i++)
        if (argv[i][0] == '@') { any = 1; break; }
    if (!any) return;

    // Build a fresh argv with the @files expanded.
    int cap = argc;
    int n = 0;
    char **out = calloc(cap, sizeof(char *));
    out[n++] = argv[0];
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '@') {
            if (n >= cap) { cap *= 2; out = realloc(out, cap * sizeof(char*)); }
            out[n++] = argv[i];
            continue;
        }
        FILE *fp = fopen(argv[i] + 1, "r");
        if (!fp) {
            fprintf(stderr, "aicc: cannot open response file: %s\n",
                    argv[i] + 1);
            exit(1);
        }
        fseek(fp, 0, 2); long flen = ftell(fp); fseek(fp, 0, 0);
        char *buf = malloc(flen + 1);
        if (flen > 0) fread(buf, 1, flen, fp);
        buf[flen] = 0;
        fclose(fp);

        // Split on newlines only — each line is one argument. This
        // keeps an argument like `int main() { return 11; }` intact,
        // at the cost of requiring callers to put one arg per line.
        // Shell-style quoting is more faithful to gcc/clang but far
        // more code; we skip it for now.
        char *p = buf;
        while (*p) {
            while (*p == '\n' || *p == '\r') p++;
            if (!*p) break;
            char *start = p;
            while (*p && *p != '\n' && *p != '\r') p++;
            int len = p - start;
            // Strip trailing whitespace.
            while (len > 0 && (start[len-1] == ' ' || start[len-1] == '\t'))
                len--;
            if (len == 0) continue;
            char *tok = calloc(len + 1, 1);
            memcpy(tok, start, len);
            if (n >= cap) { cap *= 2; out = realloc(out, cap * sizeof(char*)); }
            out[n++] = tok;
        }
    }
    *argc_io = n;
    *argv_io = out;
}

// Spawn the system assembler to turn an .s file into an object file.
// Exits the aicc process if the assembler fails, so the caller
// doesn't need to treat this as recoverable.
static void run_assembler(const char *asm_path, const char *obj_path) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("aicc: fork");
        exit(1);
    }
    if (pid == 0) {
        execlp("as", "as", "-o", obj_path, asm_path, (char *)NULL);
        perror("aicc: exec as");
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("aicc: waitpid");
        exit(1);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "aicc: assembler failed\n");
        exit(1);
    }
}

// Replace the trailing extension on `path` with `new_ext`. The caller
// keeps the returned buffer. Used by `-c` / `-E` / `-S` without `-o`.
static char *replace_ext(const char *path, const char *new_ext) {
    const char *slash = strrchr(path, '/');
    const char *base  = slash ? slash + 1 : path;
    const char *dot   = strrchr(base, '.');
    int keep = dot ? (int)(dot - base) : (int)strlen(base);
    int elen = strlen(new_ext);
    char *out = calloc(keep + elen + 1, 1);
    memcpy(out, base, keep);
    memcpy(out + keep, new_ext, elen);
    return out;
}

// Handle `-D name` / `-D name=body`. Missing body defaults to "1"
// so `-DDEBUG` behaves like `#define DEBUG 1`, matching cc/gcc.
static void handle_define(const char *arg) {
    const char *eq = strchr(arg, '=');
    if (!eq) {
        add_macro_from_string(arg, "1");
        return;
    }
    int nlen = eq - arg;
    char *name = calloc(nlen + 1, 1);
    memcpy(name, arg, nlen);
    add_macro_from_string(name, eq + 1);
}

// Ensure a path ends in '/' — search_sys_header concatenates
// path + filename without inserting a separator.
static char *with_slash(const char *p) {
    int n = strlen(p);
    if (n && p[n - 1] == '/') return strdup(p);
    char *q = calloc(n + 2, 1);
    memcpy(q, p, n);
    q[n] = '/';
    return q;
}

// Emit a preprocessed token stream as text: one token at a time,
// with a newline each time tok->line_no advances so the output
// roughly mirrors the original layout.
static void print_preprocessed(Token *tok) {
    int last_line = 1;
    char *last_file = NULL;
    while (tok && tok->kind != TK_EOF) {
        if (tok->file && tok->file != last_file) {
            printf("# %d \"%s\"\n", tok->line_no, tok->file);
            last_file = tok->file;
            last_line = tok->line_no;
        }
        while (last_line < tok->line_no) {
            putchar('\n');
            last_line++;
        }
        if (!tok->at_bol) putchar(' ');
        if (tok->kind == TK_STR) {
            // Re-quote with the original source text (which already
            // includes the enclosing quotes).
            printf("%.*s", tok->len, tok->loc);
        } else {
            printf("%.*s", tok->len, tok->loc);
        }
        tok = tok->next;
    }
    putchar('\n');
}

int main(int argc, char **argv) {
    expand_response_files(&argc, &argv);

    const char *out_path = NULL;
    const char *inline_src = NULL;
    const char *input_path = NULL;
    int c_mode = 0;
    int e_mode = 0;     // -E preprocess-only
    int s_mode = 0;     // -S explicit-assembly (already default)
    int dep_mode = 0;   // 1 = -M (deps to stdout), 2 = -MM (skip sys),
                        // 3 = -MD (normal compile + write .d).
    const char *dep_file = NULL;   // -MF <file>
    const char *dep_target = NULL; // -MT <target>

    // Seed the predefined macro table before arg parsing so that a
    // later `-D NAME=val` or `-U NAME` from the command line layers
    // on top and wins over any built-in of the same name.
    init_predefined_macros();

    int i = 1;
    while (i < argc) {
        char *a = argv[i];
        if (!strcmp(a, "-c")) {
            c_mode = 1; i++;
        } else if (!strcmp(a, "-E")) {
            e_mode = 1; i++;
        } else if (!strcmp(a, "-S")) {
            s_mode = 1; i++;  // default behaviour; flag accepted
        } else if (!strcmp(a, "-I")) {
            if (i + 1 >= argc) usage();
            add_sys_include_path(with_slash(argv[i + 1]));
            i += 2;
        } else if (!strncmp(a, "-I", 2) && a[2] != '\0') {
            add_sys_include_path(with_slash(a + 2));
            i++;
        } else if (!strcmp(a, "-o")) {
            if (i + 1 >= argc) usage();
            out_path = argv[i + 1];
            i += 2;
        } else if (!strncmp(a, "-o", 2) && a[2] != '\0') {
            out_path = a + 2;
            i++;
        } else if (!strcmp(a, "-D")) {
            if (i + 1 >= argc) usage();
            handle_define(argv[i + 1]);
            i += 2;
        } else if (!strncmp(a, "-D", 2) && a[2] != '\0') {
            handle_define(a + 2);
            i++;
        } else if (!strcmp(a, "-U")) {
            if (i + 1 >= argc) usage();
            undef_macro(argv[i + 1]);
            i += 2;
        } else if (!strncmp(a, "-U", 2) && a[2] != '\0') {
            undef_macro(a + 2);
            i++;
        } else if (!strcmp(a, "-e")) {
            if (i + 1 >= argc) usage();
            inline_src = argv[i + 1];
            i += 2;
        } else if (!strcmp(a, "--version") || !strcmp(a, "-v")) {
            show_version();
        } else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            print_help(stdout);
            exit(0);
        } else if (!strncmp(a, "-std=", 5)) {
            // Accepted and ignored — aicc tracks C11 semantics
            // regardless of the requested flavour.
            i++;
        } else if (!strcmp(a, "-Wall")) {
            // Umbrella: enable all warnings aicc knows how to emit.
            warn_unused_variable = 1;
            warn_shadow          = 1;
            warn_return_type     = 1;
            warn_format          = 1;
            i++;
        } else if (!strcmp(a, "-Wunused-variable")) {
            warn_unused_variable = 1;
            i++;
        } else if (!strcmp(a, "-Wno-unused-variable")) {
            warn_unused_variable = 0;
            i++;
        } else if (!strcmp(a, "-Wshadow")) {
            warn_shadow = 1;
            i++;
        } else if (!strcmp(a, "-Wno-shadow")) {
            warn_shadow = 0;
            i++;
        } else if (!strcmp(a, "-Wreturn-type")) {
            warn_return_type = 1;
            i++;
        } else if (!strcmp(a, "-Wno-return-type")) {
            warn_return_type = 0;
            i++;
        } else if (!strcmp(a, "-Wformat")) {
            warn_format = 1;
            i++;
        } else if (!strcmp(a, "-Wno-format")) {
            warn_format = 0;
            i++;
        } else if (!strcmp(a, "-Werror")) {
            warn_error = 1;
            i++;
        } else if (!strcmp(a, "-fdiagnostics-format=json")) {
            diag_json = 1;
            i++;
        } else if (!strcmp(a, "-fdiagnostics-format=text") ||
                   !strcmp(a, "-fno-diagnostics-format=json")) {
            diag_json = 0;
            i++;
        } else if (!strcmp(a, "-M")) {
            dep_mode = 1;  // full deps incl. system
            i++;
        } else if (!strcmp(a, "-MM")) {
            dep_mode = 2;  // deps excluding system headers
            i++;
        } else if (!strcmp(a, "-MD")) {
            dep_mode = 3;  // write .d alongside normal output
            i++;
        } else if (!strcmp(a, "-MF")) {
            if (i + 1 >= argc) usage();
            dep_file = argv[i + 1];
            i += 2;
        } else if (!strcmp(a, "-MT")) {
            if (i + 1 >= argc) usage();
            dep_target = argv[i + 1];
            i += 2;
        } else if (!strncmp(a, "-W", 2) ||   // all other -W… stay Makefile-noise
                   !strncmp(a, "-f", 2) ||   // -fno-common / -fomit-frame-pointer
                   !strncmp(a, "-O", 2) ||   // -O0 / -O2 / -Os
                   !strcmp(a, "-g")    ||
                   !strcmp(a, "-pipe") ||
                   !strcmp(a, "-pthread") ||
                   !strcmp(a, "-ansi") ||
                   !strcmp(a, "-pedantic") ||
                   !strncmp(a, "-m", 2)) {
            // Silently swallow — these are Makefile noise for aicc,
            // but we must not error so real build systems just work.
            i++;
        } else if (!strncmp(a, "-L", 2) ||
                   !strncmp(a, "-l", 2) ||
                   !strncmp(a, "-Wl,", 4)) {
            // Linker args — aicc doesn't run the linker itself; accept
            // and discard so driver shims that pass them get through.
            i++;
        } else if (!strcmp(a, "-")) {
            if (input_path) usage();
            input_path = a;
            i++;
        } else if (a[0] == '-') {
            usage();
        } else {
            if (input_path) usage();
            input_path = a;
            i++;
        }
    }

    Token *tok;
    if (inline_src && !input_path) {
        tok = tokenize(strdup(inline_src));
        aicc_set_base_file("<inline>");
    } else if (input_path && !inline_src) {
        tok = tokenize_file((char *)input_path);
        aicc_set_base_file(input_path);
    } else {
        usage();
    }

    // -E: stop after preprocessing and print the token stream.
    if (e_mode) {
        // `-o -` means "write to stdout" — no freopen needed.
        if (out_path && strcmp(out_path, "-") != 0 &&
            !freopen(out_path, "w", stdout)) {
            fprintf(stderr, "aicc: cannot open output file: %s\n", out_path);
            exit(1);
        }
        tok = preprocess(tok);
        print_preprocessed(tok);
        return 0;
    }

    // In -c mode, codegen is redirected to a scratch .s file and the
    // system assembler turns it into the final .o. If no -o was
    // given, derive the object name from the input file basename.
    (void)s_mode;
    char *tmp_s = NULL;
    const char *obj_path = NULL;
    if (c_mode) {
        obj_path = out_path;
        if (!obj_path) {
            if (!input_path || !strcmp(input_path, "-"))
                obj_path = "a.o";
            else
                obj_path = replace_ext(input_path, ".o");
        }
        char tmpl[] = "/tmp/aicc-XXXXXX.s";
        int fd = mkstemps(tmpl, 2);
        if (fd < 0) { perror("aicc: mkstemps"); exit(1); }
        close(fd);
        tmp_s = strdup(tmpl);
        if (!freopen(tmp_s, "w", stdout)) {
            fprintf(stderr, "aicc: cannot open scratch %s\n", tmp_s);
            exit(1);
        }
    } else if (out_path && strcmp(out_path, "-") != 0) {
        if (!freopen(out_path, "w", stdout)) {
            fprintf(stderr, "aicc: cannot open output file: %s\n", out_path);
            exit(1);
        }
    }

    tok = preprocess(tok);

    // Dependency emission: after preprocess, walk the recorded
    // include chain and print a Makefile-style rule. For -M / -MM
    // this is the whole job; for -MD we write the `.d` file alongside
    // the normal compile.
    if (dep_mode) {
        FILE *dep_fp = stdout;
        const char *dep_path_buf = NULL;
        if (dep_mode == 3) {
            // Default .d path is <input basename>.d unless -MF was
            // specified.
            dep_path_buf = dep_file;
            if (!dep_path_buf) {
                dep_path_buf = input_path ? replace_ext(input_path, ".d")
                                          : "a.d";
            }
            dep_fp = fopen(dep_path_buf, "w");
            if (!dep_fp) { perror("aicc: dep file"); exit(1); }
        } else if (dep_file) {
            dep_fp = fopen(dep_file, "w");
            if (!dep_fp) { perror("aicc: dep file"); exit(1); }
        }

        const char *target = dep_target;
        if (!target) {
            target = input_path ? replace_ext(input_path, ".o") : "a.o";
        }
        fprintf(dep_fp, "%s:", target);
        if (input_path) fprintf(dep_fp, " %s", input_path);

        int n;
        char **paths = dep_get_paths(&n);
        for (int k = 0; k < n; k++) {
            if (dep_mode == 2 && dep_is_system(paths[k])) continue;
            fprintf(dep_fp, " \\\n  %s", paths[k]);
        }
        fprintf(dep_fp, "\n");
        if (dep_fp != stdout) fclose(dep_fp);

        // -M / -MM stop here; only -MD continues into codegen.
        if (dep_mode != 3) return 0;
    }

    Obj *prog = parse(tok);
    codegen(prog);

    if (c_mode) {
        fflush(stdout);
        fclose(stdout);
        run_assembler(tmp_s, obj_path);
        unlink(tmp_s);
    }
    return 0;
}
