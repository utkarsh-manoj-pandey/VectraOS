// Big integers with all operators
#include <algorithm>
#include <compare>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

class BigInt {
public:
    BigInt() : neg_(false) {}
    BigInt(long long v) : neg_(v < 0) {
        unsigned long long u = neg_ ? 0ULL - static_cast<unsigned long long>(v) : v;
        while (u) { d_.push_back(static_cast<uint32_t>(u % BASE)); u /= BASE; }
    }
    explicit BigInt(const std::string& s) : neg_(false) {
        std::size_t start = 0;
        if (!s.empty() && (s[0] == '-' || s[0] == '+')) { neg_ = s[0] == '-'; start = 1; }
        if (start == s.size()) throw std::invalid_argument("BigInt: empty number");
        for (std::size_t end = s.size(); end > start;) {
            std::size_t begin = end >= start + 9 ? end - 9 : start;
            uint32_t part = 0;
            for (std::size_t i = begin; i < end; ++i) {
                if (s[i] < '0' || s[i] > '9') throw std::invalid_argument("BigInt: bad digit '" + std::string(1, s[i]) + "'");
                part = part * 10 + (s[i] - '0');
            }
            d_.push_back(part);
            end = begin;
        }
        trim();
    }
    BigInt operator-() const { BigInt r = *this; if (!r.d_.empty()) r.neg_ = !r.neg_; return r; }
    BigInt& operator+=(const BigInt& o) {
        if (neg_ == o.neg_) add(o);
        else if (cmpAbs(o) >= 0) sub(o);
        else { BigInt t = o; t.sub(*this); *this = std::move(t); }
        return *this;
    }
    BigInt& operator-=(const BigInt& o) { return *this += -o; }
    BigInt& operator*=(const BigInt& o) { *this = *this * o; return *this; }
    friend BigInt operator+(BigInt a, const BigInt& b) { a += b; return a; }
    friend BigInt operator-(BigInt a, const BigInt& b) { a -= b; return a; }
    friend BigInt operator*(const BigInt& a, const BigInt& b) {
        BigInt r;
        r.d_.assign(a.d_.size() + b.d_.size(), 0);
        for (std::size_t i = 0; i < a.d_.size(); ++i) {
            uint64_t carry = 0;
            for (std::size_t j = 0; j < b.d_.size() || carry; ++j) {
                uint64_t cur = r.d_[i + j] + carry + (j < b.d_.size() ? uint64_t(a.d_[i]) * b.d_[j] : 0);
                r.d_[i + j] = static_cast<uint32_t>(cur % BASE);
                carry = cur / BASE;
            }
        }
        r.neg_ = a.neg_ != b.neg_;
        r.trim();
        return r;
    }
    std::pair<BigInt, uint32_t> divmod(uint32_t m) const {
        if (m == 0) throw std::domain_error("division by zero");
        BigInt q = *this;
        uint64_t rem = 0;
        for (auto it = q.d_.rbegin(); it != q.d_.rend(); ++it) {
            uint64_t cur = rem * BASE + *it;
            *it = static_cast<uint32_t>(cur / m);
            rem = cur % m;
        }
        q.trim();
        return {q, static_cast<uint32_t>(rem)};
    }
    std::strong_ordering operator<=>(const BigInt& o) const {
        if (neg_ != o.neg_) return neg_ ? std::strong_ordering::less : std::strong_ordering::greater;
        int c = cmpAbs(o);
        if (neg_) c = -c;
        return c <=> 0;
    }
    bool operator==(const BigInt& o) const = default;
    friend std::ostream& operator<<(std::ostream& os, const BigInt& b) {
        if (b.d_.empty()) return os << '0';
        std::ostringstream ss;
        if (b.neg_) ss << '-';
        ss << b.d_.back();
        for (std::size_t i = b.d_.size() - 1; i-- > 0;) ss << std::setw(9) << std::setfill('0') << b.d_[i];
        return os << ss.str();
    }
    friend std::istream& operator>>(std::istream& is, BigInt& b) {
        std::string s;
        if (is >> s) b = BigInt(s);
        return is;
    }
    [[nodiscard]] std::size_t digits() const { std::ostringstream s; s << *this; return s.str().size() - neg_; }
private:
    static constexpr uint32_t BASE = 1'000'000'000;
    std::vector<uint32_t> d_;
    bool neg_;
    void trim() { while (!d_.empty() && d_.back() == 0) d_.pop_back(); if (d_.empty()) neg_ = false; }
    int cmpAbs(const BigInt& o) const {
        if (d_.size() != o.d_.size()) return d_.size() < o.d_.size() ? -1 : 1;
        for (std::size_t i = d_.size(); i-- > 0;) if (d_[i] != o.d_[i]) return d_[i] < o.d_[i] ? -1 : 1;
        return 0;
    }
    void add(const BigInt& o) {
        uint32_t carry = 0;
        for (std::size_t i = 0; i < std::max(d_.size(), o.d_.size()) || carry; ++i) {
            if (i == d_.size()) d_.push_back(0);
            uint32_t sum = d_[i] + carry + (i < o.d_.size() ? o.d_[i] : 0);
            carry = sum >= BASE;
            d_[i] = carry ? sum - BASE : sum;
        }
    }
    void sub(const BigInt& o) {
        int32_t borrow = 0;
        for (std::size_t i = 0; i < o.d_.size() || borrow; ++i) {
            int64_t cur = int64_t(d_[i]) - borrow - (i < o.d_.size() ? o.d_[i] : 0);
            borrow = cur < 0;
            d_[i] = static_cast<uint32_t>(borrow ? cur + BASE : cur);
        }
        trim();
    }
};

BigInt factorial(int n) { BigInt r = 1; for (int i = 2; i <= n; ++i) r *= i; return r; }
BigInt power(BigInt b, unsigned e) { BigInt r = 1; while (e) { if (e & 1) r *= b; b *= b; e >>= 1; } return r; }

int main() {
    std::cout << "30! = " << factorial(30) << '\n';
    std::cout << "2^200 = " << power(2, 200) << '\n';
    BigInt a("123456789012345678901234567890"), b("-987654321098765432109876543210");
    std::cout << a + b << '\n' << a - b << '\n' << a * b << '\n';
    std::cout << std::boolalpha << (a < b) << (a > b) << (a == a) << (a != b) << (-a < a) << '\n';
    auto [q, r] = a.divmod(97);
    std::cout << q << " rest " << r << '\n';
    BigInt f0 = 0, f1 = 1;
    for (int i = 0; i < 150; ++i) { BigInt t = f0 + f1; f0 = std::move(f1); f1 = std::move(t); }
    std::cout << "fib(150) = " << f0 << " (" << f0.digits() << " digits)\n";
    for (const char* bad : {"12x4", "", "-"}) {
        try { std::cout << BigInt(std::string(bad)) << '\n'; }
        catch (const std::invalid_argument& e) { std::cout << "error: " << e.what() << '\n'; }
    }
    std::istringstream in("42 -000017 99999999999999999999");
    std::vector<BigInt> v;
    for (BigInt x; in >> x;) v.push_back(x);
    std::ranges::sort(v);
    for (const auto& x : v) std::cout << x << ' ';
    std::cout << '\n' << *std::max_element(v.begin(), v.end()) << ' ' << BigInt(-5) + 5 << '\n';
    try { a.divmod(0); } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
}
