// Functions that exist only for some types
#include <iostream>
#include <string>
#include <vector>
template <typename T, typename = void> struct has_size : std::false_type {};
template <typename T> struct has_size<T, std::void_t<decltype(std::declval<T>().size())>> : std::true_type {};
template <typename C> auto len(const C& c) -> typename std::enable_if<has_size<C>::value, std::size_t>::type { return c.size(); }
template <typename T> std::enable_if_t<!has_size<T>::value, std::size_t> len(const T&) { return 1; }
template <typename T, std::enable_if_t<std::is_integral_v<T>, int> = 0> const char* what(T) { return "int"; }
template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0> const char* what(T) { return "float"; }
template <typename T, typename = std::enable_if_t<std::is_class_v<T>>> const char* what(const T&) { return "class"; }
int main() {
    std::cout << what(1) << what(2.0f) << what(std::string()) << '\n';
    std::cout << len(std::string("abc")) << len(5) << len(std::vector<int>(4)) << '\n';
}
