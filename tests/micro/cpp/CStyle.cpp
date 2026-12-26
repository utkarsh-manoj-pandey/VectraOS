// C as it is written in C++ files: malloc, strings, qsort, unions, bit fields, function pointers, scanf, goto
#include <cassert>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define SQUARE(x) ((x) * (x))
#define STR(x) #x
#define XSTR(x) STR(x)
#define CAT(a, b) a##b
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define LOG(fmt, ...) printf("[%s:%d] " fmt "\n", __func__, __LINE__, ##__VA_ARGS__)
#define FOREACH(i, n) for (int i = 0; i < (n); i++)
#ifndef VERSION
#define VERSION 3
#endif
#if VERSION > 2 && defined(MAX)
static const char* const edition = "new";
#elif VERSION == 2
static const char* const edition = "old";
#else
#error no version
#endif
typedef struct node { int value; struct node* next; } node_t;
typedef int (*op_fn)(int, int);
static int add(int a, int b) { return a + b; } static int sub(int a, int b) { return a - b; } static int mul(int a, int b) { return a * b; }
enum { RED, GREEN = 5, BLUE };
union Number { int i; float f; unsigned char b[4]; };
struct Flags { unsigned ready : 1; unsigned mode : 3; int level : 4; };
static node_t* push(node_t* head, int v) { node_t* n = (node_t*)malloc(sizeof(node_t)); if (!n) exit(1); n->value = v; n->next = head; return n; }
static node_t* reverse(node_t* h) { node_t* p = NULL; while (h) { node_t* n = h->next; h->next = p; p = h; h = n; } return p; }
static int cmp_int(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }
static int cmp_str(const void* a, const void* b) { return strcmp(*(const char**)a, *(const char**)b); }
static int sum(int n, ...) { va_list ap; va_start(ap, n); int s = 0; for (int i = 0; i < n; i++) s += va_arg(ap, int); va_end(ap); return s; }
static void swap(int* a, int* b) { int t = *a; *a = *b; *b = t; }
static char* trim(char* s) { while (isspace((unsigned char)*s)) s++; char* e = s + strlen(s); while (e > s && isspace((unsigned char)e[-1])) *--e = 0; return s; }
extern "C" int c_function(int x) { static int calls; return ++calls * x; }
int main(int argc, char** argv) {
    (void)argv; printf("%d %s %s %s\n", argc, edition, XSTR(VERSION), STR(a + b));
    int CAT(var, 1) = 7; printf("%d %d %d\n", MAX(var1, 3), SQUARE(var1 + 1), (int)ARRAY_SIZE("hello"));
    LOG("start"); LOG("values %d %s", 5, "x");
    node_t* list = NULL; FOREACH(i, 5) list = push(list, i * i); list = reverse(list);
    for (node_t* p = list; p; p = p->next) printf("%d%s", p->value, p->next ? "->" : "\n");
    while (list) { node_t* n = list->next; free(list); list = n; }
    op_fn ops[] = {add, sub, mul}; const char* names = "+-*"; for (size_t i = 0; i < ARRAY_SIZE(ops); i++) printf("8%c3=%d ", names[i], ops[i](8, 3)); putchar('\n');
    int a[] = {5, 2, 9, 1, 7}; qsort(a, 5, sizeof(int), cmp_int); for (int i = 0; i < 5; i++) printf("%d ", a[i]); int key = 7; int* f = (int*)bsearch(&key, a, 5, sizeof(int), cmp_int); printf("found at %ld\n", (long)(f - a));
    const char* w[] = {"pear", "fig", "apple"}; qsort(w, 3, sizeof(char*), cmp_str); printf("%s %s %s\n", w[0], w[1], w[2]);
    union Number u; u.f = 1.0f; printf("%08x %d\n", u.i, u.b[3]); struct Flags g = {1, 5, -3}; g.mode += 4; printf("%u %u %d %d\n", g.ready, g.mode, g.level, BLUE);
    printf("%5d|%-5d|%05d|%+d|%x|%X|%#x|%o|%c|%%|%s|%.3s|%10s|%-10s|\n", 42, 42, 42, 42, 255, 255, 255, 8, 'A', "str", "string", "right", "left");
    printf("%f %.2f %e %g %g %10.3f|%-10.2f|%ld %lu %lld %zu %hhd\n", 3.14159, 2.5, 12345.678, 0.0001, 1e10, 2.71828, 1.5, 123456789L, 5UL, -7LL, sizeof(int), (char)300);
    char buf[64]; snprintf(buf, sizeof buf, "%s-%03d", "id", 7); printf("%s %zu\n", buf, strlen(buf)); strcat(buf, "!"); strncpy(buf + 10, "abcdef", 3); buf[13] = 0; printf("%s %s %d\n", buf, buf + 10, strncmp("abc", "abd", 2));
    char text[] = "  one,two;three  "; char* t = trim(text); for (char* tok = strtok(t, ",;"); tok; tok = strtok(NULL, ",;")) printf("<%s>", tok); putchar('\n');
    printf("%s %s %d %d\n", strchr("hello", 'l'), strstr("find the needle", "the"), (int)strspn("123abc", "0123456789"), strcmp("a", "b") < 0);
    char* end; long l = strtol("0x1fz", &end, 16); printf("%ld %s %d %.2f\n", l, end, atoi(" 42abc"), atof("2.75x")); printf("%d\n", sum(4, 1, 2, 3, 4));
    int x = 1, y = 2; swap(&x, &y); printf("%d %d\n", x, y); int m[3][4]; for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) m[i][j] = i * j; int* p = &m[0][0]; printf("%d %d %zu\n", p[11], *(*(m + 2) + 3), sizeof m / sizeof m[0]);
    int* d = (int*)calloc(4, sizeof(int)); d[2] = 5; d = (int*)realloc(d, 8 * sizeof(int)); d[7] = 1; printf("%d %d %d\n", d[0], d[2], d[7]); free(d);
    char* s = strdup("copy"); s[0] = toupper(s[0]); puts(s); free(s); int n, k; char word[16]; if (sscanf("12 apples 7", "%d %15s %d", &n, word, &k) == 3) printf("%d %s %d\n", n, word, k);
    int i = 0; again: if (i < 3) { printf("%d ", i++); goto again; } puts("done"); unsigned char bytes[4]; int v = 0x01020304; memcpy(bytes, &v, 4); printf("%d %d\n", bytes[0], bytes[3]); memset(bytes, 0xff, 2); printf("%d %d\n", bytes[1], memcmp(bytes, bytes + 1, 1));
    int c1 = c_function(2), c2 = c_function(2); printf("%d %d\n", c1, c2); assert(x == 2); errno = 0; FILE* no = fopen("/no/such/file", "r"); if (!no) printf("%s\n", strerror(errno)); do { if (x) break; puts("never"); } while (0);
    printf("%s\n", INT_MAX + 1u == 2147483648u ? "wraps" : "?"); struct { int a, b; } anon = {.a = 1, .b = 2}; printf("%d\n", anon.a + anon.b); return x == 2 ? 3 : 0;
}
