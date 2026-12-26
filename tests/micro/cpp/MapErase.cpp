// Erasing in an unordered map
#include <iostream>
#include <unordered_map>
#include <stdexcept>
using namespace std;
int main() {
    std::unordered_map<int, int> w{{1, 1}, {10, 2}};
    w.erase(10);
    cout << "a\n";
    w[1] = 1, w[10] = 7;
    cout << "b\n";
    w.erase(10), w.erase(25);
    cout << "c\n";
    try { throw_with_nested(runtime_error("x")); } catch (exception &e) { cout << e.what() << '\n'; }
}
