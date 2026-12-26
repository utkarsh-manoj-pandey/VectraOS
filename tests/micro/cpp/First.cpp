// The first lines of a program
#include <iostream>
#include <vector>
#include <string>
int main() {
    std::vector<int> v{1, 2, 3};
    v.push_back(4);
    int sum = 0;
    for (int x : v) sum += x;
    std::cout << "Hello, C++! " << sum << std::endl;
    std::string s = "abc";
    s += "def";
    std::cout << s << " " << s.size() << "\n";
    return 0;
}
