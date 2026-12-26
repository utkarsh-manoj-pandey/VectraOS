// sizeof and alignof of the library types on x86-64
#include <any>
#include <array>
#include <atomic>
#include <bitset>
#include <complex>
#include <deque>
#include <functional>
#include <future>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <variant>
#include <vector>
struct Person { std::string name; int age; std::optional<double> score; };
struct Tiny { bool a; std::pair<char, short> p; };
template <class T> void s() { std::cout << sizeof(T) << '/' << alignof(T) << ' '; }
int main() {
    s<std::string>(), s<std::vector<int>>(), s<std::vector<bool>>(), s<std::list<int>>(), s<std::deque<int>>(), s<std::map<int, int>>(), s<std::unordered_map<int, int>>(), s<std::set<char>>();
    std::cout << '\n';
    s<std::array<short, 3>>(), s<std::array<double, 2>>(), s<std::pair<char, int>>(), s<std::tuple<char, int, char>>(), s<std::tuple<char, short>>(), s<std::optional<int>>(), s<std::optional<char>>(), s<std::optional<std::string>>();
    std::cout << '\n';
    s<std::variant<int, char>>(), s<std::variant<std::string, double>>(), s<std::any>(), s<std::unique_ptr<int>>(), s<std::unique_ptr<int, void (*)(int*)>>(), s<std::shared_ptr<int>>(), s<std::weak_ptr<int>>(), s<std::function<int()>>();
    std::cout << '\n';
    s<std::atomic<int>>(), s<std::atomic<bool>>(), s<std::bitset<70>>(), s<std::complex<float>>(), s<std::complex<double>>(), s<std::span<int>>(), s<std::string_view>(), s<std::stringstream>(), s<std::mutex>(), s<std::thread>();
    std::cout << '\n';
    s<Person>(), s<Tiny>(), s<std::array<Tiny, 2>>(), s<std::queue<int>>(), s<std::priority_queue<int>>(), s<std::uniform_int_distribution<int>>(), s<std::mt19937>(), s<std::future<int>>();
    std::cout << '\n';
}
