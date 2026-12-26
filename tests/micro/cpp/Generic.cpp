// A small matrix, expression and event library as people write it: operators, iterators, traits, policies, SFINAE
#include <algorithm>
#include <array>
#include <cassert>
#include <deque>
#include <functional>
#include <iostream>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>
template <typename T, typename = void> struct has_size : std::false_type {};
template <typename T> struct has_size<T, std::void_t<decltype(std::declval<T>().size())>> : std::true_type {};
template <typename C> auto len(const C& c) -> typename std::enable_if<has_size<C>::value, std::size_t>::type { return c.size(); }
template <typename T> std::enable_if_t<!has_size<T>::value, std::size_t> len(const T&) { return 1; }
template <typename It> typename std::iterator_traits<It>::value_type total(It a, It b) { typename std::iterator_traits<It>::value_type s{}; while (a != b) s += *a++; return s; }
template <class K, class V> std::ostream& operator<<(std::ostream& os, const std::pair<K, V>& p) { return os << '(' << p.first << ", " << p.second << ')'; }
template <class T> void os_put(const char* s, const T& x);
template <template <class...> class C, class... A> void dump(const C<A...>& c) { const char* sep = "["; for (const auto& x : c) os_put(sep, x), sep = ", "; std::cout << "]\n"; }
template <class T> void os_put(const char* s, const T& x) { std::cout << s << x; }
class Range {
    int a, b, st;
public:
    class iterator {
        int v, st;
    public:
        using iterator_category = std::forward_iterator_tag; using value_type = int; using difference_type = std::ptrdiff_t; using pointer = const int*; using reference = int;
        iterator(int v, int st) : v(v), st(st) {}
        int operator*() const { return v; }
        iterator& operator++() { v += st; return *this; }
        iterator operator++(int) { iterator t = *this; ++*this; return t; }
        friend bool operator==(const iterator& a, const iterator& b) { return a.v >= b.v; }
        friend bool operator!=(const iterator& a, const iterator& b) { return !(a == b); }
    };
    Range(int a, int b, int st = 1) : a(a), b(b), st(st) {}
    iterator begin() const { return {a, st}; }
    iterator end() const { return {b, st}; }
};
template <typename... Args> class Signal {
    std::vector<std::pair<int, std::function<void(Args...)>>> slots; int next = 0;
public:
    int connect(std::function<void(Args...)> f) { slots.emplace_back(next, std::move(f)); return next++; }
    void disconnect(int id) { slots.erase(std::remove_if(slots.begin(), slots.end(), [id](const auto& s) { return s.first == id; }), slots.end()); }
    void operator()(Args... args) const { for (const auto& [id, f] : slots) f(args...); }
};
struct Loud { static std::string say(const std::string& s) { std::string r = s; for (char& c : r) c = std::toupper(c); return r + "!"; } };
struct Quiet { static std::string say(const std::string& s) { return "(" + s + ")"; } };
template <class Policy = Quiet> struct Greeter : private Policy { std::string name; std::string hello() const { return this->say("hello " + name); } };
template <int N> struct Fib { static constexpr long value = Fib<N - 1>::value + Fib<N - 2>::value; };
template <> struct Fib<0> { static constexpr long value = 0; }; template <> struct Fib<1> { static constexpr long value = 1; };
template <typename T> struct Type { static const char* name() { return "T"; } }; template <> struct Type<int> { static const char* name() { return "int"; } }; template <typename T> struct Type<T*> { static std::string name() { return std::string(Type<T>::name()) + "*"; } }; template <typename T, size_t N> struct Type<T[N]> { static std::string name() { return std::string(Type<T>::name()) + "[" + std::to_string(N) + "]"; } };
struct Point { int x, y; bool operator<(const Point& o) const { return std::tie(x, y) < std::tie(o.x, o.y); } bool operator==(const Point&) const = default; };
template <> struct std::hash<Point> { std::size_t operator()(const Point& p) const noexcept { return std::hash<int>()(p.x) ^ (std::hash<int>()(p.y) << 1); } };
std::ostream& operator<<(std::ostream& os, const Point& p) { return os << p.x << ':' << p.y; }
class Shape { public: virtual ~Shape() = default; virtual std::unique_ptr<Shape> clone() const = 0; virtual std::string name() const = 0; };
template <class D> class Cloneable : public Shape { public: std::unique_ptr<Shape> clone() const override { return std::make_unique<D>(static_cast<const D&>(*this)); } };
class Dot : public Cloneable<Dot> { std::string n; public: Dot(std::string n) : n(std::move(n)) {} std::string name() const override { return "dot " + n; } };
int main() {
    std::cout << len(std::string("abc")) << len(5) << len(std::vector<int>(4)) << '\n';
    int arr[] = {4, 5, 6}; std::list<double> l{.5, 1.5}; std::cout << total(std::begin(arr), std::end(arr)) << ' ' << total(l.begin(), l.end()) << ' ' << std::size(arr) << '\n';
    dump(std::vector<int>{3, 1, 2}); dump(std::set<std::string>{"b", "a"}); dump(std::map<int, char>{{2, 'x'}, {1, 'y'}});
    for (int i : Range(0, 10, 3)) std::cout << i << ' '; Range r(1, 5); std::vector<int> v(r.begin(), r.end()); std::cout << v.size() << ' ' << std::accumulate(r.begin(), r.end(), 0) << '\n';
    Signal<int, const std::string&> sig; int hits = 0; int id = sig.connect([&](int a, const std::string&) { hits += a; }); sig.connect([](int a, const std::string& s) { std::cout << s << a << ' '; });
    sig(5, "first"); sig.disconnect(id); sig(6, "second"); std::cout << hits << '\n';
    Greeter<Loud> g; g.name = "bob"; Greeter<> q; q.name = "ann"; std::cout << g.hello() << ' ' << q.hello() << ' ' << Fib<50>::value << ' ' << Type<int*>::name() << ' ' << Type<int[3]>::name() << ' ' << Type<double**>::name() << '\n';
    std::set<Point> ps{{2, 1}, {1, 5}, {1, 2}, {2, 1}}; dump(ps); std::unordered_set<Point> hs(ps.begin(), ps.end()); std::cout << hs.size() << hs.count({1, 2}) << hs.count({9, 9}) << '\n';
    std::vector<std::unique_ptr<Shape>> shapes; shapes.push_back(std::make_unique<Dot>("a")); shapes.push_back(shapes[0]->clone()); std::cout << shapes[1]->name() << ' ' << (shapes[0] != shapes[1]) << '\n';
    std::deque<int> d{1, 2, 3}; d.push_front(0); d.pop_back(); d.insert(d.begin() + 1, 9); dump(d);
    std::list<int> a{1, 3, 5}, b{2, 4}; a.merge(b); a.remove_if([](int x) { return x == 3; }); a.reverse(); auto it = std::next(a.begin()); a.splice(it, b); a.insert(it, 7); dump(a);
    std::multimap<std::string, int> mm{{"a", 1}, {"b", 2}, {"a", 3}}; auto [lo, hi] = mm.equal_range("a"); std::cout << std::distance(lo, hi) << ' ' << mm.lower_bound("b")->second << '\n';
    std::map<std::string, std::vector<int>> idx; idx["x"].push_back(1); idx["x"].push_back(2); idx.try_emplace("y", 3, 7); idx.insert_or_assign("z", std::vector<int>{}); auto n = idx.extract("y"); n.key() = "w"; idx.insert(std::move(n)); for (auto& [k, vv] : idx) std::cout << k << vv.size() << ' '; std::cout << idx.erase("q") << idx.erase("x") << '\n';
    std::array<std::array<int, 3>, 2> m{{{1, 2, 3}, {4, 5, 6}}}; int sum = 0; for (auto& row : m) for (int x : row) sum += x; std::cout << sum << ' ' << m[1][2] << ' ' << m.size() * m[0].size() << '\n';
    auto swapped = std::exchange(v, {7, 7}); std::cout << swapped.size() << v.size() << ' ' << std::is_same_v<std::common_type_t<int, double>, double> << std::is_base_of_v<Shape, Dot> << std::is_abstract_v<Shape> << std::is_convertible_v<int, double> << '\n';
}
