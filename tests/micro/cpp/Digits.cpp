// A big number made of a vector of digits
#include <iostream>
#include <vector>
#include <cstdint>
using namespace std;
struct Q {
    vector<uint32_t> d_;
    Q(long long v) { while (v) { d_.push_back(uint32_t(v % 1000)); v /= 1000; } }
    void add(const Q &o) {
        uint32_t carry = 0;
        for (size_t i = 0; i < max(d_.size(), o.d_.size()) || carry; ++i) {
            if (i == d_.size()) d_.push_back(0);
            uint32_t sum = d_[i] + carry + (i < o.d_.size() ? o.d_[i] : 0);
            carry = sum >= 1000;
            d_[i] = carry ? sum - 1000 : sum;
        }
    }
};
int main() {
    Q a = 999, b = 2;
    a.add(b);
    for (auto x : a.d_) cout << x << ' ';
    Q c = 0;
    c.add(a);
    for (auto x : c.d_) cout << x << ' ';
    cout << '\n';
}
