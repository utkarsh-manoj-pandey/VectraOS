// Concepts in front of packs
#include <iostream>
#include <concepts>
template <typename T> concept Small = sizeof(T) <= 4;
template <std::integral... T> int a(T... x) { return (x + ... + 0); }
template <Small... T> int b(T... x) { return (x + ... + 0); }
template <typename... T> requires (Small<T> && ...) int c(T... x) { return (x + ... + 0); }
template <typename T> concept Printable = requires(std::ostream& os, T x) { { os << x } -> std::same_as<std::ostream&>; };
template <Printable T> void d(const T& x) { std::cout << x << ' '; }
template <typename... T> requires (Printable<T> && ...) void e(const T&... x) { ((std::cout << x << ' '), ...); }
int main() {
    std::cout << a(1, 2, 3) << std::endl;
    std::cout << b(1, 2, 3) << std::endl;
    std::cout << c(1, 2, 3) << std::endl;
    d(1); d("two"); d(3.5); std::cout << std::endl;
    e(1, 2.5, 'c'); std::cout << std::endl;
    e("two"); std::cout << std::endl;
}
