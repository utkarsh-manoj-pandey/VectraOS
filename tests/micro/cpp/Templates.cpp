// Function and class templates, specialisations, packs
#include <iostream>
#include <string>
#include <vector>
#include <type_traits>
#include <concepts>
#include <utility>
using namespace std;
template <typename T> T biggest(T a, T b) { return a > b ? a : b; }
template <> const char *biggest<const char *>(const char *a, const char *b) { return string(a) > b ? a : b; }
template <class T, int N> class Fixed {
    T d[N]{}; int n = 0;
public:
    void add(const T &x) { if (n < N) d[n++] = x; }
    int size() const { return n; }
    static constexpr int cap = N;
    T &operator[](int i) { return d[i]; }
    template <class F> void each(F f) const { for (int i = 0; i < n; i++) f(d[i]); }
};
template <typename T> struct Node { T v; Node *l = nullptr, *r = nullptr; };
template <typename T> class Tree {
    Node<T> *root = nullptr;
    void ins(Node<T> *&n, const T &v) { if (!n) n = new Node<T>{v}; else if (v < n->v) ins(n->l, v); else ins(n->r, v); }
    template <typename F> void walk(Node<T> *n, F &f) { if (n) { walk(n->l, f); f(n->v); walk(n->r, f); } }
    void clear(Node<T> *n) { if (n) { clear(n->l); clear(n->r); delete n; } }
public:
    ~Tree() { clear(root); }
    void insert(const T &v) { ins(root, v); }
    template <typename F> void each(F f) { walk(root, f); }
};
template <typename... A> void print(const A &...a) { ((cout << a << ' '), ...); cout << '\n'; }
int sum() { return 0; }
template <typename T, typename... R> T sum(T a, R... r) { return a + sum(r...); }
template <int N> struct Fact { static const int value = N * Fact<N - 1>::value; };
template <> struct Fact<0> { static const int value = 1; };
constexpr int fibc(int n) { return n < 2 ? n : fibc(n - 1) + fibc(n - 2); }
template <typename T> concept Number = is_arithmetic_v<T>;
template <Number T> T twice(T x) { return x * 2; }
template <typename T> string kind(T) { if constexpr (is_integral_v<T>) return "int"; else if constexpr (is_floating_point_v<T>) return "float"; else return "other"; }
template <typename T, typename U> auto mul(T a, U b) -> decltype(a * b) { return a * b; }
template <typename T> struct Traits { static string name() { return "?"; } };
template <> struct Traits<int> { static string name() { return "int"; } };
template <typename T> struct Traits<T *> { static string name() { return Traits<T>::name() + "*"; } };
template <typename T> struct Traits<vector<T>> { static string name() { return "vector<" + Traits<T>::name() + ">"; } };
template <class T> using Vec = vector<T>;
template <class D> struct Base { void hi() { static_cast<D *>(this)->impl(); } };
struct Der : Base<Der> { void impl() { cout << "crtp\n"; } };
template <class T> T &&fwd(remove_reference_t<T> &x) { return static_cast<T &&>(x); }
void which(int &) { cout << "lvalue "; } void which(int &&) { cout << "rvalue "; }
template <class T> void pass(T &&x) { which(forward<T>(x)); }
int main() {
    cout << biggest(3, 7) << ' ' << biggest(2.5, 1.5) << ' ' << biggest(string("a"), string("b")) << ' ' << biggest("x", "abc") << ' ' << biggest<double>(3, 4.5) << '\n';
    Fixed<int, 3> f; for (int i = 0; i < 5; i++) f.add(i * 10); f[1] = 99;
    f.each([](int x) { cout << x << ' '; }); cout << f.size() << Fixed<int, 3>::cap << '\n';
    Tree<string> t; for (auto s : {"pear", "apple", "fig"}) t.insert(s); t.each([](const string &s) { cout << s << ' '; }); cout << '\n';
    print(1, "two", 3.5, 'c'); cout << sum(1, 2, 3, 4) << ' ' << Fact<5>::value << ' ' << fibc(10) << '\n';
    cout << twice(4) << ' ' << twice(1.5) << ' ' << kind(1) << kind(1.0) << kind("s") << ' ' << mul(2, 1.5) << '\n';
    cout << Traits<int>::name() << ' ' << Traits<double>::name() << ' ' << Traits<int **>::name() << ' ' << Traits<vector<int *>>::name() << '\n';
    Vec<int> v{1, 2}; cout << v.size() << '\n'; Der d; d.hi();
    int x = 1; pass(x); pass(5); pass(move(x)); cout << '\n';
    static_assert(sizeof(int) == 4); static_assert(is_same_v<decltype(x), int>, "no");
    auto gen = []<typename T>(T a) { return a + a; }; cout << gen(3) << gen(string("ab")) << '\n';
    cout << is_same_v<int, long> << is_same<int, int>::value << is_base_of_v<Base<Der>, Der> << is_pointer_v<int *> << '\n';
}
