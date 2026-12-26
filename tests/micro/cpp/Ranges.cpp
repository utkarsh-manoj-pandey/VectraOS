// Views and ranges
#include <iostream>
#include <vector>
#include <ranges>
#include <algorithm>
#include <string>
#include <numeric>
#include <map>
#include <format>
#include <print>
#include <set>
namespace rv = std::views; namespace rg = std::ranges;
struct Emp { std::string name; int age; double pay; };
int main() {
    std::vector<int> v{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    for (int x : v | rv::filter([](int x) { return x % 2 == 0; }) | rv::transform([](int x) { return x * x; })) std::cout << x << ' ';
    std::cout << '\n';
    for (int x : v | rv::take(3)) std::cout << x; for (int x : v | rv::drop(7) | rv::reverse) std::cout << x; for (int x : rv::iota(1, 5)) std::cout << x; std::cout << '\n';
    std::vector<Emp> e{{"Bob", 30, 10.5}, {"Al", 25, 20}, {"Cy", 41, 5}};
    rg::sort(e, {}, &Emp::age); for (auto &x : e) std::cout << x.name << ' '; rg::sort(e, rg::greater{}, &Emp::pay); for (auto &x : e) std::cout << x.name << ' ';
    auto it = rg::find(e, "Cy", &Emp::name); std::cout << it->age << rg::count_if(v, [](int x) { return x > 5; }) << rg::max(v) << '\n';
    auto w = v | rv::filter([](int x) { return x > 7; }) | rg::to<std::vector>(); std::cout << w.size() << '\n';
    for (auto [i, x] : rv::enumerate(w)) std::cout << i << ':' << x << ' '; for (auto [a, b] : rv::zip(v, w)) std::cout << a * b << ' '; std::cout << '\n';
    std::string s = "one two  three"; for (auto part : s | rv::split(' ')) std::cout << '[' << std::string_view(part) << ']'; std::cout << '\n';
    std::map<std::string, int> m{{"a", 1}, {"b", 2}}; for (auto &k : m | rv::keys) std::cout << k; for (int x : m | rv::values) std::cout << x; std::cout << '\n';
    for (auto c : v | rv::chunk(4)) { for (int x : c) std::cout << x; std::cout << '|'; } for (auto c : v | rv::slide(3) | rv::take(2)) { for (int x : c) std::cout << x; std::cout << '/'; } std::cout << '\n';
    std::cout << std::format("{} {:5} {:<5}| {:^7} {:>5} {:05d} {:x} {:#b} {:.2f} {:e} {}", 1, 42, 42, "mid", 'c', 42, 255, 5, 3.14159, 12345.678, true) << '\n';
    std::cout << std::format("{1} {0} {1}", "a", "b") << std::format("{:*^{}}", "ab", 7) << std::format("{:+} {: } {:#x} {:#o} {:c}", 5, 5, 255, 8, 65) << '\n';
    std::println("{} {} {} {}", v, m, std::set{3, 1}, std::pair{1, "x"}); std::print("{:.3} {} {} {}\n", 3.14159, 1e10, 0.1, 100.0f); std::println("{:?} {:>8.3f} {:g}", "q\"\n", 2.0, 1e-7);
    std::cout << rg::fold_left(v, 0, std::plus{}) << rg::contains(v, 5) << rg::is_sorted(v) << ' ' << std::reduce(v.begin(), v.end()) << '\n';
    rg::for_each(v | rv::stride(3), [](int x) { std::cout << x << ' '; }); auto [mi, ma] = rg::minmax(v); std::cout << mi << ma << '\n'; std::vector<int> u{3, 1, 2}; rg::sort(u); rg::reverse(u); std::println("{}", u);
    auto sq = rv::iota(1) | rv::transform([](int x) { return x * x; }) | rv::take_while([](int x) { return x < 50; }); std::println("{}", sq); std::vector<std::string> ws{"x", "y", "z"}; std::println("{}", ws | rv::join_with(',') | rg::to<std::string>());
    std::println("{}", rv::cartesian_product(std::vector{1, 2}, std::vector{'a', 'b'})); auto evens = [](auto &&r) { return r | rv::filter([](int i) { return !(i & 1); }); }; std::println("{}", evens(v)); std::println("{::02}", u); std::println("{:n}", u);
}
