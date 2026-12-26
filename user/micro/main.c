// SPDX-License-Identifier: GPL-3.0-or-later
// microjava, microcpp, microrust: one program; the name it is called by decides which language it speaks.
#include "micro.h"
#include "names.h"
#include <fcntl.h>
#include <locale.h>

#define VERSION "1.0"
char **prog_argv;
int prog_argc;

// ---- what the shared parts ask of the language at hand ------------------------------------------
val java_exception(const char *cls, const char *msg), cpp_exception(const char *cls, const char *msg),
    rust_panic(const char *msg);
val java_iter(val v), cpp_iter(val v), rust_iter(val v), cpp_copy(val v), rust_copy(val v);
bool java_next(val v, val *x), cpp_next(val v, val *x), rust_next(val v, val *x, bool back);

void throw_new(const char *cls, const char *f, ...) {
    char *b = NULL;
    va_list ap;
    if (f) {
        va_start(ap, f);
        int n = vsnprintf(NULL, 0, f, ap);
        va_end(ap);
        if (!(b = malloc((size_t)n + 1))) out_of_memory();
        va_start(ap, f);
        vsnprintf(b, (size_t)n + 1, f, ap);
        va_end(ap);
    }
    extern bool rust_simple_panic;
    if (lang == RUST) rust_simple_panic = !strncmp(f, "attempt", 7);  // "attempt to add with overflow" is a &str
    val e = lang == JAVA ? java_exception(cls, b) : lang == CPP ? cpp_exception(cls, b) : rust_panic(b);
    free(b);
    throw_val(e);
}

void bad_element(struct arr *a, val i) {
    if (lang == JAVA)
        throw_new("ArrayIndexOutOfBoundsException", "Index %lld out of bounds for length %u", (long long)i.i, a->n);
    if (lang == RUST && a->h.flag == A_DEQUE) throw_new("panic", "out of bounds access");
    if (lang == RUST)
        throw_new("panic", "index out of bounds: the len is %u but the index is %llu", a->n, (unsigned long long)i.u);
    struct str *o = str_room(100);
    str_fmt(o, "%s:%d: element %lld of an array with %u elements\n", file_name, cur_line(), (long long)i.i, a->n);
    err_out(o->s, (int)o->len);
    leave(134);
}

val copy_val(val v) { return v.t < T_STR || lang == JAVA ? v : lang == CPP ? cpp_copy(v) : rust_copy(v); }
val user_iter(val v) { return lang == JAVA ? java_iter(v) : lang == CPP ? cpp_iter(v) : rust_iter(v); }

bool user_next(val v, val *x, bool back) {
    return lang == JAVA ? java_next(v, x) : lang == CPP ? cpp_next(v, x) : rust_next(v, x, back);
}

// ---- the command line ---------------------------------------------------------------------------
static int run(void) {
    names_init();
    lex(source);
    L->parse();
    return L->run();
}

static char *read_all(int fd) {
    size_t n = 0, cap = 1 << 16;
    char *b = malloc(cap + 1);
    for (ssize_t k; b && (k = read(fd, b + n, cap - n)) > 0;)
        if ((n += (size_t)k) == cap) b = realloc(b, (cap *= 2) + 1);
    if (!b) out_of_memory();
    b[n] = 0;
    return b;
}

static void usage(int code) {
    printf(
        "Usage: %s FILE.%s [ARGUMENT…]     runs a program\n"
        "       %s -e 'CODE'              runs a line of code\n"
        "       %s < FILE                 reads the program from the input\n"
        "%s %s is the small %s of VectraOS: it runs programs at once, without compiling them, in a few megabytes of memory.\n%s\n",
        L->name, L->ext, L->name, L->name, L->title, VERSION, L->title + 6, L->help);
    exit(code);
}

int main(int argc, char **argv) {
    static const struct language *const all[] = { &java, &cpp, &rust };
    const char *me = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0], *code = NULL;
    for (int k = 0; k < 2 && !L; k++) {  // "microjava FILE" or "micro java FILE"
        for (int i = 0; i < LEN(all) && !L; i++)
            if (!strcmp(me, all[i]->name) || !strcmp(me, all[i]->name + 5)) lang = (enum language_id)i, L = all[i];
        if (!L && !k && argc > 1) me = argv[1], argc--, argv++;
        else if (!L) k = 1;
    }
    if (!L) {
        puts("Usage: microjava FILE, microcpp FILE or microrust FILE");
        return 2;
    }
    setlocale(LC_CTYPE, "C.UTF-8");
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--version") || !strcmp(argv[i], "-version")) {
            printf("%s %s\n", L->title, VERSION);
            return 0;
        }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) usage(0);
        if (!strcmp(argv[i], "-e") && i + 1 < argc) {
            code = argv[i + 1], i += 2;
            break;
        }
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        fprintf(stderr, "%s: there is no option %s; %s --help shows what there is\n", L->name, argv[i], L->name);
        return 2;
    }
    static char name[40];
    snprintf(name, sizeof name, "%s.%s", lang == JAVA ? "Main" : "main", L->ext);
    file_name = name;
    if (!code && i < argc && strcmp(argv[i], "-")) {
        int fd = open(file_name = argv[i], O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            fprintf(stderr, "%s: %s: %s\n", L->name, argv[i], strerror(errno));
            return 1;
        }
        code = read_all(fd), close(fd), i++;
    } else if (!code) {
        if (isatty(0)) usage(2);
        code = read_all(0), i++;
    }
    if (code[0] == '#' && code[1] == '!') {  // #!/usr/bin/env microjava: an empty line instead
        char *s = strdup(code);
        for (char *p = s; *p && *p != '\n'; p++) *p = ' ';
        code = s;
    }
    source = code, prog_argc = MAX(argc - i, 0), prog_argv = argv + i;
    start_vm(run);
    return 0;
}
