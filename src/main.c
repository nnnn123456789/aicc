#include "aicc.h"
#include <unistd.h>
#include <sys/wait.h>

static void usage(void) {
    fprintf(stderr,
        "usage: aicc [-I <path>]... [-D <name[=val]>]... [-U <name>]...\n"
        "            [-c] [-o <file>] [-e <source> | <file> | -]\n");
    exit(1);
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

// Replace the trailing extension on `path` with `.o`. The caller
// keeps the returned buffer. Used only when `-c` runs without `-o`.
static char *replace_ext_o(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *base  = slash ? slash + 1 : path;
    const char *dot   = strrchr(base, '.');
    int keep = dot ? (int)(dot - base) : (int)strlen(base);
    char *out = calloc(keep + 3, 1);
    memcpy(out, base, keep);
    out[keep] = '.';
    out[keep + 1] = 'o';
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

int main(int argc, char **argv) {
    const char *out_path = NULL;
    const char *inline_src = NULL;
    const char *input_path = NULL;
    int c_mode = 0;

    // Seed the predefined macro table before arg parsing so that a
    // later `-D NAME=val` or `-U NAME` from the command line layers
    // on top and wins over any built-in of the same name.
    init_predefined_macros();

    int i = 1;
    while (i < argc) {
        char *a = argv[i];
        if (!strcmp(a, "-c")) {
            c_mode = 1;
            i++;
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

    // In -c mode, codegen is redirected to a scratch .s file and the
    // system assembler turns it into the final .o. If no -o was
    // given, derive the object name from the input file basename.
    char *tmp_s = NULL;
    const char *obj_path = NULL;
    if (c_mode) {
        obj_path = out_path;
        if (!obj_path) {
            if (!input_path || !strcmp(input_path, "-"))
                obj_path = "a.o";
            else
                obj_path = replace_ext_o(input_path);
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
    } else if (out_path) {
        if (!freopen(out_path, "w", stdout)) {
            fprintf(stderr, "aicc: cannot open output file: %s\n", out_path);
            exit(1);
        }
    }

    tok = preprocess(tok);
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
