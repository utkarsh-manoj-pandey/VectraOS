// Templates and the library together: variant, visit, optional, concepts, ranges, fold, CRTP, tuple
#include <algorithm>
#include <any>
#include <cmath>
#include <concepts>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <type_traits>
#include <variant>
#include <vector>
struct Circle { double r; };
struct Rect { double w, h; };
struct Tri { double a, b, c; };
using Shape = std::variant<Circle, Rect, Tri>;
template <class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
double area(const Shape& s) {
    return std::visit(overloaded{
        [](const Circle& c) { return std::numbers::pi * c.r * c.r; },
        [](const Rect& r) { return r.w * r.h; },
        [](const Tri& t) { double p = (t.a + t.b + t.c) / 2; return std::sqrt(p * (p - t.a) * (p - t.b) * (p - t.c)); }}, s);
}
template <typename T> concept Printable = requires(std::ostream& os, T x) { { os << x } -> std::same_as<std::ostream&>; };
template <Printable... Args> void print(const Args&... args) { ((std::cout << args << ' '), ...); std::cout << '\n'; }
template <std::integral T> constexpr T power(T b, unsigned e) { return e ? (e & 1 ? b : 1) * power(b * b, e / 2) : 1; }
template <typename... T> auto sum(T... x) { return (x + ... + 0); }
template <typename D> struct Counter { inline static int n = 0; Counter() { ++n; } ~Counter() { --n; } };
struct A : Counter<A> {}; struct B : Counter<B> {};
template <typename T, int N = 4> class Ring {
    T d[N]{}; int at = 0, used = 0;
public:
    void push(const T& x) { d[at] = x; at = (at + 1) % N; used = std::min(used + 1, N); }
    int size() const { return used; }
    T operator[](int i) const { return d[(at - used + i + N) % N]; }
    struct It { const Ring* r; int i; T operator*() const { return (*r)[i]; } It& operator++() { ++i; return *this; } bool operator!=(const It& o) const { return i != o.i; } };
    It begin() const { return {this, 0}; } It end() const { return {this, used}; }
};
template <typename T> std::string kind(const T&) {
    if constexpr (std::is_integral_v<T>) return "integer";
    else if constexpr (std::is_floating_point_v<T>) return "float";
    else if constexpr (std::is_same_v<T, std::string>) return "string";
    else return "other";
}
std::optional<int> parse(const std::string& s) { try { return std::stoi(s); } catch (...) { return std::nullopt; } }
auto make_counter() { return [n = 0]() mutable { return ++n; }; }
template <typename F, typename G> auto compose(F f, G g) { return [=](auto x) { return f(g(x)); }; }
int main() {
    std::vector<Shape> v{Circle{1}, Rect{2, 3}, Tri{3, 4, 5}};
    for (const auto& s : v) std::cout << s.index() << ':' << area(s) << ' ';
    std::cout << std::holds_alternative<Rect>(v[1]) << std::get<Rect>(v[1]).h << (std::get_if<Circle>(&v[1]) == nullptr) << '\n';
    try { std::get<Circle>(v[2]); } catch (const std::bad_variant_access& e) { std::cout << e.what() << '\n'; }
    print(1, "two", 3.5, std::string("four"), 'c', true);
    static_assert(power(2, 10) == 1024);
    print(power(3, 4), power(7LL, 20), sum(1, 2, 3), sum(1.5, 2), sum());
    { A a, b; B c; print(Counter<A>::n, Counter<B>::n); }
    print(A::n, B::n);
    Ring<int> r; for (int i = 1; i <= 6; ++i) r.push(i * i);
    for (int x : r) std::cout << x << ' ';
    print(r.size(), r[0], kind(1), kind(2.f), kind(std::string()), kind(r));
    print(parse("12").value_or(-1), parse("x").value_or(-1), parse("7").transform([](int x) { return x * 2; }).value());
    auto c1 = make_counter(), c2 = c1; c1(); c1();
    print(c1(), c2(), compose([](auto x) { return x + 1; }, [](auto x) { return x * 10; })(4));
    auto even = [](int x) { return x % 2 == 0; };
    for (int x : std::views::iota(1, 20) | std::views::filter(even) | std::views::transform([](int x) { return x * x; }) | std::views::take(4)) std::cout << x << ' ';
    std::vector<std::string> names{"delta", "Alpha", "charlie", "bravo"};
    std::ranges::sort(names, {}, [](const std::string& s) { return (char)std::tolower(s[0]); });
    for (auto& n : names | std::views::reverse) std::cout << n << ' ';
    std::cout << std::ranges::max(names, {}, &std::string::size) << '\n';
    std::tuple t{1, 2.5, std::string("x")};
    std::apply([](auto&&... x) { print(x...); }, t);
    auto [i, d, s] = t; i++; std::get<0>(t) += 10;
    print(i, std::get<0>(t), std::tuple_size_v<decltype(t)>, std::get<std::string>(t) == s);
    std::any a = 5; print(std::any_cast<int>(a), a.has_value(), a.type() == typeid(int)); a = std::string("any"); print(std::any_cast<std::string>(a));
    try { std::any_cast<int>(a); } catch (const std::bad_any_cast& e) { print(e.what()); }
    std::function<int(int)> fact = [&](int n) { return n < 2 ? 1 : n * fact(n - 1); };
    print(fact(10), std::invoke(&std::string::size, names[0]), std::bind(std::minus<>{}, std::placeholders::_2, 3)(1, 10));
    std::vector<int> n(10); std::iota(n.begin(), n.end(), 1);
    auto mid = std::partition(n.begin(), n.end(), even); std::sort(n.begin(), mid); std::sort(mid, n.end(), std::greater{});
    for (int x : n) std::cout << x << ' ';
    print(std::reduce(n.begin(), n.end()), *std::max_element(n.begin(), n.end()), std::all_of(n.begin(), mid, even), std::binary_search(n.begin(), mid, 6), std::lower_bound(n.begin(), mid, 5) - n.begin());
    std::rotate(n.begin(), n.begin() + 3, n.end()); std::ranges::copy(n, std::ostream_iterator<int>(std::cout, ",")); std::cout << '\n';
}
