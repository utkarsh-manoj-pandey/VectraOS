// C++17 to C++23: structured bindings, optional, variant, concepts, lambdas
#include <iostream>
#include <memory>
#include <vector>
#include <string>
#include <optional>
#include <variant>
#include <any>
#include <functional>
#include <map>
#include <algorithm>
#include <string_view>
#include <tuple>
#include <utility>
using namespace std;
struct Res { int id; Res(int i) : id(i) { cout << "Res" << id << " "; } ~Res() { cout << "~Res" << id << " "; } };
optional<int> half(int x) { if (x % 2) return nullopt; return x / 2; }
struct Visitor { void operator()(int i) { cout << "int " << i << '\n'; } void operator()(const string &s) { cout << "string " << s << '\n'; } void operator()(double d) { cout << "double " << d << '\n'; } };
template <class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> overloaded(Ts...) -> overloaded<Ts...>;
struct Point { int x, y; auto operator<=>(const Point &) const = default; };
struct Buf {
    size_t n; int *p;
    Buf(size_t n) : n(n), p(new int[n]) { cout << "alloc "; }
    Buf(Buf &&o) noexcept : n(exchange(o.n, 0)), p(exchange(o.p, nullptr)) { cout << "move "; }
    Buf &operator=(Buf &&o) noexcept { if (this != &o) { delete[] p; n = exchange(o.n, 0); p = exchange(o.p, nullptr); } cout << "move= "; return *this; }
    Buf(const Buf &) = delete;
    ~Buf() { if (p) cout << "free "; delete[] p; }
};
Buf make(int n) { Buf b(n); return b; }
struct Tree { int v; shared_ptr<Tree> l, r; weak_ptr<Tree> up; };
int main() {
    { shared_ptr<Res> a = make_shared<Res>(1); { auto b = a; cout << a.use_count() << ' '; } cout << a.use_count() << '\n'; weak_ptr<Res> w = a; cout << w.expired() << w.lock()->id << '\n'; a.reset(); cout << w.expired() << '\n'; }
    { unique_ptr<Res> p(new Res(2)); auto q = move(p); cout << (p == nullptr) << q->id << (*q).id << ' '; q.reset(new Res(3)); cout << '\n'; } cout << '\n';
    if (auto h = half(10)) cout << *h << ' '; cout << half(7).has_value() << half(7).value_or(-1) << half(8).value() << '\n';
    try { half(3).value(); } catch (const bad_optional_access &e) { cout << e.what() << '\n'; }
    variant<int, string, double> v = 5; visit(Visitor{}, v); v = "hi"s; visit(Visitor{}, v); cout << v.index() << holds_alternative<string>(v) << get<string>(v) << '\n';
    v = 2.5; visit([](auto &&x) { cout << x << '\n'; }, v); if (auto *p = get_if<int>(&v)) cout << "int\n"; else cout << "no int\n"; try { get<int>(v); } catch (bad_variant_access &e) { cout << e.what() << '\n'; }
    visit(overloaded{[](int i) { cout << "i" << i; }, [](const string &s) { cout << "s" << s; }, [](double d) { cout << "d" << d; }}, v); cout << '\n';
    any a = 5; cout << any_cast<int>(a); a = string("any"); cout << any_cast<string>(a) << a.has_value() << '\n'; try { any_cast<int>(a); } catch (bad_any_cast &e) { cout << e.what() << '\n'; }
    Point p1{1, 2}, p2{1, 3}; cout << (p1 < p2) << (p1 == p2) << (p1 != p2) << ((p1 <=> p2) < 0) << '\n';
    { Buf b = make(5); Buf c = move(b); cout << b.n << c.n << ' '; b = Buf(3); cout << '\n'; } cout << '\n';
    vector<function<int(int)>> fs; for (int i = 0; i < 3; i++) fs.push_back([i](int x) { return x * i; }); for (auto &f : fs) cout << f(10) << ' '; cout << '\n';
    int n = 0; auto inc = [n]() mutable { return ++n; }; inc(); cout << inc() << n << '\n'; auto cnt = [c = 10](int d) { return c + d; }; cout << cnt(5) << '\n';
    string_view sv = "hello world"; cout << sv.substr(6) << sv.size() << sv.starts_with("hell") << sv.find('o') << '\n';
    map<string, vector<int>> m; m["a"].push_back(1); m["a"].push_back(2); m["b"]; for (const auto &[k, x] : m) cout << k << x.size() << ' '; cout << '\n';
    if (auto it = m.find("a"); it != m.end()) cout << it->second[1] << '\n';
    auto [mn, mx] = minmax({3, 1, 4, 1, 5}); cout << mn << mx << '\n'; auto t = make_tuple(1, "a", 'c'); cout << tuple_size_v<decltype(t)> << get<0>(t) << get<2>(t) << '\n';
    int q = 0; string s; tie(q, s) = make_pair(7, string("seven")); cout << q << s << '\n'; auto add = [](auto a, auto b) { return a + b; }; cout << add(1, 2.5) << add("x"s, "y") << '\n';
    auto bound = bind(add, placeholders::_1, 100); cout << bound(5) << '\n'; int arr[] = {5, 3, 9}; cout << *max_element(begin(arr), end(arr)) << size(arr) << '\n';
    auto root = make_shared<Tree>(); root->v = 1; root->l = make_shared<Tree>(Tree{2}); root->l->up = root; cout << root->l->up.lock()->v << root.use_count() << '\n'; [[maybe_unused]] int unused = 3;
    cout << [] { return "iife"; }() << ' ' << 1'000'000 << ' ' << 0b1010 << ' ' << 0x1F << ' ' << R"(raw\n"x")" << '\n'; auto lam = [&, n = 5] { return n + q; }; cout << lam() << '\n'; enum class E : char { A = 'a' }; cout << static_cast<char>(E::A) << '\n';
}
