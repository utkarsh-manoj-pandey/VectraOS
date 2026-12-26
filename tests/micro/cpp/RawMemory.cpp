// Memory without values: allocators, aligned buffers, arenas, optional of its own, uninitialized algorithms
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
struct Noisy { std::string n; Noisy(std::string s) : n(std::move(s)) { std::cout << "+" << n << ' '; } Noisy(const Noisy& o) : n(o.n + "'") { std::cout << "c" << n << ' '; } ~Noisy() { std::cout << "-" << n << ' '; } };
template <typename T> class Maybe { alignas(T) unsigned char buf[sizeof(T)]; bool has = false; T* ptr() { return reinterpret_cast<T*>(buf); } public: Maybe() = default; ~Maybe() { reset(); } template <class... A> T& emplace(A&&... a) { reset(); T* p = new (buf) T(std::forward<A>(a)...); has = true; return *p; } void reset() { if (has) ptr()->~T(), has = false; } T& operator*() { return *ptr(); } T* operator->() { return ptr(); } explicit operator bool() const { return has; } };
class Arena { std::byte* base; std::size_t cap, used = 0; public: explicit Arena(std::size_t n) : base(new std::byte[n]), cap(n) {} ~Arena() { delete[] base; } void* alloc(std::size_t n, std::size_t al) { std::size_t at = (used + al - 1) / al * al; if (at + n > cap) throw std::bad_alloc(); used = at + n; return base + at; } template <class T, class... A> T* make(A&&... a) { return new (alloc(sizeof(T), alignof(T))) T(std::forward<A>(a)...); } std::size_t size() const { return used; } };
template <class T, class Alloc = std::allocator<T>> class Vec { using Tr = std::allocator_traits<Alloc>; Alloc al; T* d = nullptr; std::size_t n = 0, cap = 0; public: ~Vec() { for (std::size_t i = 0; i < n; ++i) Tr::destroy(al, d + i); if (d) Tr::deallocate(al, d, cap); } void push(const T& x) { if (n == cap) { std::size_t c = cap ? 2 * cap : 1; T* m = Tr::allocate(al, c); std::uninitialized_copy(d, d + n, m); std::destroy(d, d + n); if (d) Tr::deallocate(al, d, cap); d = m, cap = c; } Tr::construct(al, d + n, x); ++n; } T& operator[](std::size_t i) { return d[i]; } std::size_t size() const { return n; } };
struct Point { double x, y; }; static int news = 0;
struct Pooled { int v; static void* operator new(std::size_t n) { ++news; return std::malloc(n); } static void operator delete(void* p) { --news; std::free(p); } };
int main() {
    { Maybe<Noisy> m; std::cout << bool(m); m.emplace("a"); std::cout << m->n << (*m).n.size() << bool(m) << ' '; m.emplace("b"); } std::cout << '\n';
    { Arena a(256); int* i = a.make<int>(7); Point* p = a.make<Point>(1.5, 2.5); Noisy* n = a.make<Noisy>("arena"); std::cout << *i << p->x + p->y << n->n << a.size() << ' '; n->~Noisy(); try { a.alloc(1000, 8); } catch (const std::bad_alloc& e) { std::cout << e.what(); } } std::cout << '\n';
    { Vec<std::string> v; for (const char* s : {"x", "yy", "zzz"}) v.push(s); std::cout << v.size() << v[2] << v[0] << '\n'; Vec<Noisy> w; Noisy k("k"); w.push(k); w.push(k); } std::cout << '\n';
    std::allocator<int> al; int* p = al.allocate(4); for (int i = 0; i < 4; ++i) std::construct_at(p + i, i * i); std::cout << p[3]; std::destroy_n(p, 4); al.deallocate(p, 4);
    Noisy* arr = static_cast<Noisy*>(::operator new(2 * sizeof(Noisy))); new (&arr[0]) Noisy("p"); new (arr + 1) Noisy("q"); std::cout << arr[1].n << ' '; for (int i = 1; i >= 0; --i) arr[i].~Noisy(); ::operator delete(arr); std::cout << '\n';
    Point* pts = (Point*)std::malloc(3 * sizeof(Point)); pts[1].x = 4; pts[2] = {5, 6}; std::cout << pts[1].x + pts[2].y; std::free(pts); Point** grid = (Point**)std::malloc(2 * sizeof(Point*)); grid[0] = new Point{1, 2}; grid[1] = nullptr; std::cout << grid[0]->y << (grid[1] == nullptr) << '\n'; delete grid[0]; std::free(grid);
    Pooled* a = new Pooled{5}; std::cout << news << a->v; delete a; std::cout << news << '\n'; float f = 1.5f; std::uint32_t u; std::memcpy(&u, &f, sizeof u); std::cout << std::hex << u << std::dec << ' '; std::memcpy(&f, &u, 4); std::cout << f << '\n'; int* q = new (std::nothrow) int[3]{1, 2, 3}; std::cout << (q ? q[2] : -1) << '\n'; delete[] q;
}
