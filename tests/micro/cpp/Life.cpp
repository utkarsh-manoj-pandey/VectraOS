// Small simulations: game of life, robot on a grid, dice with a fixed generator, matrix walk
#include <array>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>
constexpr int W = 16, H = 8;
using Row = std::bitset<W>;
struct Life {
    std::array<Row, H> cells{};
    int alive(int y, int x) const { return cells[(y + H) % H][(x + W) % W]; }
    int around(int y, int x) const { int n = 0; for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) if (dy || dx) n += alive(y + dy, x + dx); return n; }
    void step() {
        auto next = cells;
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { int n = around(y, x); next[y][x] = n == 3 || (n == 2 && alive(y, x)); }
        cells = next;
    }
    std::size_t count() const { std::size_t n = 0; for (auto& r : cells) n += r.count(); return n; }
};
std::ostream& operator<<(std::ostream& os, const Life& l) { for (int y = 0; y < H; ++y) { for (int x = 0; x < W; ++x) os << (l.alive(y, x) ? '#' : '.'); os << '\n'; } return os; }
enum Dir : unsigned char { North, East, South, West };
struct Robot {
    int x = 0, y = 0; Dir d = North;
    static constexpr int dx[] = {0, 1, 0, -1}, dy[] = {-1, 0, 1, 0};
    Robot& go(int n) { x += dx[d] * n; y += dy[d] * n; return *this; }
    Robot& left() { d = static_cast<Dir>((d + 3) % 4); return *this; }
    Robot& right() { d = Dir((d + 1) % 4); return *this; }
    friend std::ostream& operator<<(std::ostream& os, const Robot& r) { static const char* const n[] = {"north", "east", "south", "west"}; return os << '(' << r.x << ',' << r.y << ") facing " << n[r.d]; }
};
struct Lcg { std::uint32_t s; std::uint32_t operator()() { s = s * 1664525u + 1013904223u; return s >> 16; } };
int main() {
    Life l;
    for (auto [y, x] : {std::pair{0, 1}, {1, 2}, {2, 0}, {2, 1}, {2, 2}}) l.cells[y].set(x);
    std::cout << l << l.count() << '\n';
    for (int i = 0; i < 12; ++i) l.step();
    std::cout << l << l.count() << '\n';
    Robot r;
    std::cout << r.go(3).right().go(2).right().right().go(5) << '\n';
    for (char c : std::string("FFLFFRFRRF")) switch (c) { case 'F': r.go(1); break; case 'L': r.left(); break; case 'R': r.right(); [[fallthrough]]; default: break; }
    std::cout << r << '\n';
    Lcg g{42};
    int hist[6] = {};
    for (int i = 0; i < 6000; ++i) ++hist[g() % 6];
    for (int i = 0; i < 6; ++i) std::cout << i + 1 << ": " << std::string(hist[i] / 100, '*') << ' ' << hist[i] << '\n';
    std::mt19937 mt(12345);
    std::cout << mt() << ' ' << mt() << ' ' << std::uniform_int_distribution<int>(1, 6)(mt) << ' ';
    std::mt19937_64 m64; std::cout << m64() << '\n';
    double pi = 0; for (int k = 0; k < 2000; ++k) pi += (k % 2 ? -4.0 : 4.0) / (2 * k + 1);
    std::cout << pi << ' ' << std::round(pi * 100) / 100 << ' ' << std::floor(-2.5) << ' ' << std::trunc(-2.5) << ' ' << std::pow(2, 0.5) << ' ' << std::fmod(7.5, 2) << ' ' << std::cbrt(27) << ' ' << std::log2(1024) << ' ' << std::isnan(std::sqrt(-1.0)) << '\n';
    auto t0 = std::chrono::steady_clock::now();
    volatile long x = 0; for (int i = 0; i < 1000; ++i) x = x + i;
    auto dt = std::chrono::steady_clock::now() - t0;
    std::cout << x << ' ' << (std::chrono::duration_cast<std::chrono::seconds>(dt).count() < 2) << '\n';
}
