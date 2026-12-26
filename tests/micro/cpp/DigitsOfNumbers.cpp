// A stream inside of a const member function
#include <iostream>
#include <sstream>
#include <map>
#include <functional>
#include <vector>
struct A {
    int v = 3; bool neg_ = true;
    friend std::ostream& operator<<(std::ostream& os, const A& a) { return os << a.v; }
    [[nodiscard]] std::size_t digits() const { std::ostringstream s; s << *this; return s.str().size() - neg_; }
    std::size_t two() const { std::ostringstream s; s << v; return s.str().size(); }
    std::string three() const { std::ostringstream s; s << v << *this; return s.str(); }
};
int main() {
    A a;
    std::cout << a.two() << a.three() << std::endl;
    std::cout << a.digits() << std::endl;
}
