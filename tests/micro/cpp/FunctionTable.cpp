// A map of functions
#include <iostream>
#include <map>
#include <functional>
#include <vector>
#include <string>
struct Env { std::map<std::string, std::function<double(const std::vector<double>&)>> funcs; };
double call(Env& env, const std::string& n) {
    const auto it = env.funcs.find(n);
    std::vector<double> v{1, 2};
    return it->second(v);
}
double call2(Env& env, const std::string& n) {
    auto it = env.funcs.find(n);
    std::vector<double> v{1, 2};
    return (it->second)(v) + (*it).second(v);
}
int main() {
    Env e;
    e.funcs["sum"] = [](const std::vector<double>& v) { double s = 0; for (double x : v) s += x; return s; };
    std::cout << call2(e, "sum") << std::endl;
    std::cout << call(e, "sum") << std::endl;
    std::pair<int, std::function<int(int)>> p{1, [](int x) { return x + 1; }};
    std::cout << p.second(4) << std::endl;
}
