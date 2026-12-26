// Algorithms on a pointer to a single value
#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
struct N { std::string n; N(std::string s) : n(s) { std::cout << "+" << n << ' '; } ~N() { std::cout << "-" << n << ' '; } };
int main() {
    N k("k"); int x = 5, y[3] = {}; std::copy(&x, &x + 1, y); std::cout << y[0] << (&x + 1 - &x) << (&k + 1 - &k) << std::distance(&k, &k + 1); std::for_each(&k, &k + 1, [](const N& q) { std::cout << q.n; });
    std::cout << '\n'; std::allocator<N> al; N* m = al.allocate(2); std::uninitialized_copy(&k, &k + 1, m); std::cout << m[0].n; std::uninitialized_fill(m + 1, m + 2, k); std::cout << m[1].n << m->n; std::destroy(m, m + 2);
}
#include <cmath>
#include <cstdio>
#include <cstring>
struct More { More() {
    char t[] = "a,b,,c", *save, *p = strtok_r(t, ",", &save); while (p) std::printf("<%s>", p), p = strtok_r(nullptr, ",", &save); char u[] = "x;;y", *q = u, *w; while ((w = strsep(&q, ";"))) std::printf("[%s]", w);
    std::printf(" %.3f %.3f %.3f %ld %d %zu\n", fmaxf(1.f, 2.5f), expf(1.f), (double)sqrtl(2), lroundf(2.5f), strncasecmp("HELlo", "helpx", 3), strnlen("abcdef", 4)); char b[16]; char* e = stpcpy(b, "one"); stpcpy(e, "two"); std::puts(b);
} } more;
