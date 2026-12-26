// Indexes and sizes without a sign
#include <iostream>
#include <vector>
#include <cstdint>
using namespace std;
int main() {
    vector<uint32_t> d{1};
    size_t i = 1;
    d.push_back(0);
    cout << d.size() << d[i] << endl;
    vector<uint32_t> e;
    e.push_back(uint32_t(5 % 1000));
    e.push_back(0);
    cout << e.size() << endl;
    for (size_t i = 0; i < max(e.size(), d.size()) || false; ++i) cout << i << ' ';
    for (size_t i = 0; i < 4; ++i) { if (i == e.size()) e.push_back(0); cout << e[i] << ' '; }
}
