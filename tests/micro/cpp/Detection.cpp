// Does a type have this member? void_t and decltype
#include <iostream>
#include <string>
#include <type_traits>
#include <vector>
template <typename T, typename = void> struct has_size : std::false_type {};
template <typename T> struct has_size<T, std::void_t<decltype(std::declval<T>().size())>> : std::true_type {};
struct S { int size() const { return 1; } };
struct N {};
template <typename T, typename = void> struct has_plus : std::false_type {};
template <typename T> struct has_plus<T, decltype(void(std::declval<T>() + std::declval<T>()))> : std::true_type {};
template <typename T, typename = void> struct is_container : std::false_type {};
template <typename T> struct is_container<T, std::void_t<typename T::value_type, typename T::iterator>> : std::true_type {};
int main() {
    std::cout << has_size<S>::value << has_size<std::string>::value << has_size<std::vector<int>>::value << has_size<int>::value << has_size<N>::value << '\n';
    std::cout << has_plus<int>::value << has_plus<std::string>::value << has_plus<N>::value << has_plus<int*>::value << '\n';
    std::cout << is_container<int>::value << is_container<std::vector<int>>::value << is_container<std::string>::value << is_container<N>::value << '\n';
}
