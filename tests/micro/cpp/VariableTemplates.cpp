// Variable templates with specialisations
#include <iostream>
#include <string>
#include <vector>
template <typename T> constexpr bool is_ptr = false;
template <typename T> constexpr bool is_ptr<T*> = true;
template <class T> inline constexpr int bits = sizeof(T) * 8;
template <> inline constexpr int bits<bool> = 1;
template <typename T, typename = void> constexpr bool is_container = false;
template <typename T> constexpr bool is_container<T, std::void_t<typename T::value_type, typename T::iterator>> = true;
template <typename T> constexpr bool is_vec = false;
template <typename T, typename A> constexpr bool is_vec<std::vector<T, A>> = true;
template <int N> int counter = N;
template <typename T> void show(const T&) { std::cout << is_vec<T> << is_ptr<T> << is_container<T> << bits<int> << ' '; }
struct N {};
int main() {
    std::cout << is_ptr<int> << is_ptr<int*> << ' ' << bits<int> << ' ' << bits<bool> << ' ' << bits<char> << '\n';
    std::cout << is_container<int> << is_container<std::vector<int>> << is_container<std::string> << is_container<N> << '\n';
    show(std::vector<int>{}); show(5); int x; show(&x); counter<3>++; std::cout << counter<3> << counter<4> << '\n';
}
