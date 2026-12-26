// every function of the C headers that small programs use, once
#include <cctype>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <unistd.h>
static int cmp(const void* a, const void* b) { int x = *(int*)a, y = *(int*)b; return (x > y) - (x < y); }
int main() {
    char b[64], c[64]; int a[6] = {4, 2, 6, 1, 3, 5};
    strcpy(b, "hello"); strcat(b, " world"); strncat(b, "!!!!", 2); printf("%s %zu\n", b, strlen(b));
    printf("%s|%s|%s|%s\n", strrchr(b, 'o'), strpbrk(b, "xyzw"), strstr(b, "wor"), strchr(b, 'z') ? "yes" : "no");
    printf("%zu %zu %d %d %d\n", strspn(b, "ehl"), strcspn(b, " "), strcasecmp("ABC", "abc"), strncasecmp("ABx", "abY", 2), strncmp("abc", "abd", 3) < 0);
    memcpy(c, b, 6); c[5] = 0; memmove(c + 1, c, 5); c[6] = 0; printf("%s %d %s\n", c, memcmp("abc", "abd", 3) < 0, (char*)memchr(b, 'w', 12));
    qsort(a, 6, sizeof a[0], cmp); int k = 5, *f = (int*)bsearch(&k, a, 6, sizeof a[0], cmp), z = 9; printf("%d %d %d\n", a[0], (int)(f - a), bsearch(&z, a, 6, 4, cmp) == NULL);
    printf("%d %ld %lld %.3f %ld %lu %.2f %.2f\n", atoi("12x"), atol("-7"), atoll("9999999999"), atof("1.5e2"), strtol("ff", NULL, 16), strtoul("077", NULL, 0), strtod("3.25abc", NULL), strtof("0.5", NULL));
    div_t d = div(17, 5); ldiv_t l = ldiv(-17, 5); printf("%d %d %ld %ld %d %ld\n", d.quot, d.rem, l.quot, l.rem, abs(-3), labs(-4L));
    printf("%d%d%d%d%d%d%d%d%d%d%d%d\n", !!isalpha('a'), !!isdigit('a'), !!isalnum('_'), !!isspace('\t'), !!isupper('A'), !!islower('A'), !!ispunct('!'), !!isprint('\n'), !!isxdigit('g'), !!iscntrl('\n'), !!isgraph(' '), !!isblank(' '));
    printf("%c%c\n", toupper('q'), tolower('Q'));
    printf("%.4f %.4f %.4f %.4f %.4f %.4f\n", sqrt(2), cbrt(27), pow(2, 0.5), exp(1), exp2(3), expm1(0.1)); printf("%.4f %.4f %.4f %.4f %.4f %.4f\n", log(10), log2(10), log10(50), log1p(0.5), sin(1), cos(1));
    printf("%.4f %.4f %.4f %.4f %.4f %.4f\n", tan(1), asin(0.5), acos(0.5), atan(1), atan2(-1, -1), sinh(1)); printf("%.4f %.4f %.4f %.4f %.4f %.4f\n", cosh(1), tanh(1), asinh(1), acosh(2), atanh(0.5), hypot(3, 4));
    printf("%g %g %g %g %g %g\n", floor(-1.5), ceil(-1.5), round(-1.5), trunc(-1.5), rint(2.5), nearbyint(3.5)); printf("%ld %lld %ld %g %g %g %g\n", lround(2.5), llround(-2.5), lrint(2.5), fmod(7.5, 2), remainder(7.5, 2), fabs(-2), fdim(5, 3));
    int e; double ip, m = frexp(10, &e), fp = modf(3.75, &ip); printf("%g %d %g %g %g %g %g %g\n", m, e, fp, ip, ldexp(1, 5), copysign(3, -1), fmax(1, 2), fmin(1, 2)); printf("%g %.4f %.4f %.4f %.4f %d %g\n", fma(2, 3, 4), erf(1), erfc(1), tgamma(4.5), lgamma(10), ilogb(9), scalbn(1, 4));
    printf("%d%d%d%d%d\n", std::isnan(NAN), std::isinf(INFINITY) != 0, std::isfinite(1.0) != 0, std::isnormal(0.0) != 0, std::signbit(-1.0) != 0); printf("%.4f %.4f %.4f %.4f %.4f\n", sqrtf(2.f), powf(2.f, 3.f), fabsf(-1.f), floorf(1.7f), sinf(1.f));
    struct tm t = {}; t.tm_year = 124, t.tm_mon = 1, t.tm_mday = 30, t.tm_hour = 12; time_t tt = mktime(&t); strftime(b, sizeof b, "%Y-%m-%d %H:%M %j %A", &t); printf("%s %d\n", b, t.tm_yday); struct tm* g = gmtime(&tt); printf("%d %d\n", g->tm_year, localtime(&tt)->tm_hour); printf("%d %.1f %s", difftime(tt, tt - 5) == 5, difftime(tt + 1, tt), asctime(&t)); printf("%d\n", clock() >= 0);
    FILE* o = fopen("cfuncs.tmp", "w"); fprintf(o, "line %d\n", 1); fputs("second line\n", o); fputc('x', o); putc('y', o); fwrite("zz\n", 1, 3, o); int bin[3] = {1, 2, 3}; fclose(o); o = fopen("cfuncs.tmp", "r"); while (fgets(b, sizeof b, o)) printf("[%.*s]", (int)strcspn(b, "\n"), b); printf(" %d\n", feof(o) != 0); rewind(o); int n; char w[16]; printf("%d ", fscanf(o, "%15s %d", w, &n)); printf("%s %d %c", w, n, fgetc(o)); fseek(o, -3, SEEK_END); long at = ftell(o); int c1 = getc(o), c2 = fgetc(o); printf("%ld %c%c", at, c1, c2); fseek(o, 0, SEEK_SET); printf(" %zu", fread(b, 1, 4, o)); b[4] = 0; printf("%s\n", b); fclose(o);
    o = fopen("cfuncs.tmp", "wb"); fwrite(bin, sizeof(int), 3, o); fclose(o); int back[3] = {}; o = fopen("cfuncs.tmp", "rb"); size_t got = fread(back, sizeof(int), 3, o); fclose(o); printf("%zu %d %d\n", got, back[0], back[2]); int r1 = rename("cfuncs.tmp", "cfuncs.tm2"), r2 = remove("cfuncs.tm2"); printf("%d %d %d\n", r1, r2, remove("cfuncs.tm2")); printf("%d\n", getenv("SURELY_NOT_SET_X") == NULL); srand(5); int r = rand(); printf("%d\n", r >= 0 && r <= RAND_MAX);
    char* s = strdup("a-b-c"); char* p = strtok(s, "-"); int cnt = 0; while (p) cnt++, p = strtok(NULL, "-"); free(s); puts("end"); putchar('0' + cnt); putchar('\n'); printf("%s %s\n", strerror(2), strncpy(c, "xyz", 4)); sprintf(b, "%c%5.1f", 'a', 2.25); puts(b); fputs("err\n", stderr); fflush(stdout); usleep(10); printf("%x %#o %e %G %i %p\n", 48879, 8, 0.0, 1e-10, 5, (void*)0); printf("%*d|%-*d|%.*f\n", 5, 1, 5, 2, 2, 3.14159); atexit([] { puts("bye"); }); exit(4);
}
