// arrays of arrays, unions and bit fields the way C programs use them
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <numeric>

struct Reg {
    uint8_t low : 4;
    uint8_t high : 4;
    int step : 3;
};
union Word {
    uint32_t all;
    uint8_t byte[4];
    float f;
};
struct Board {
    char cell[3][3];
    int score[2][2];
};
static int table[4][5];
static int cube[2][3][4];

int sum(const int* p, int n) {
    int s = 0;
    while (n--) s += *p++;
    return s;
}
int trace(int (*m)[3], int n) {
    int t = 0;
    for (int i = 0; i < n; i++) t += m[i][i];
    return t;
}
template <size_t R, size_t C>
long total(const int (&m)[R][C]) {
    long t = 0;
    for (auto& row : m)
        for (int x : row) t += x;
    return t;
}

int main() {
    Reg r{9, 3, 2};
    r.low += 9, r.high--, r.step++;
    printf("%d %d %d\n", r.low, r.high, r.step);
    for (int i = 0; i < 5; i++) r.low++;
    printf("%d %zu\n", r.low, sizeof(Reg));
    Word w;
    w.f = 1.0f;
    printf("%08x %d\n", w.all, w.byte[3]);
    w.all += 0x00800000;
    printf("%.1f\n", w.f);
    w.byte[3] = 0xC0;
    printf("%.1f %08x\n", w.f, w.all);
    int k = 0;
    for (auto& row : table)
        for (int& x : row) x = ++k;
    int* first = &table[0][0];
    printf("%d %d %d\n", first[7], *(first + 19), sum(first, 20));
    std::cout << std::accumulate(first, first + 20, 0) << ' ' << *std::max_element(&table[0][0], &table[0][0] + 20) << '\n';
    std::reverse(&table[0][0], &table[0][0] + 4 * 5);
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 5; j++) printf("%3d", table[i][j]);
        puts("");
    }
    std::fill(&table[1][0], &table[3][0], 7);
    std::cout << table[1][0] << table[2][4] << ' ' << table[3][0] << ' ' << (&table[2][1] - &table[0][3]) << '\n';
    memset(cube, 0, sizeof cube);
    cube[1][2][3] = 5;
    int* c = &cube[0][0][0];
    printf("%d %d\n", c[23], c[22]);
    c[4] = 8;
    printf("%d %zu %zu\n", cube[0][1][0], sizeof cube, sizeof cube[0]);
    int copy[2][3][4];
    memcpy(copy, cube, sizeof cube);
    cube[0][1][0] = 1;
    printf("%d %d %d\n", copy[0][1][0], (&copy[0][0][0])[23], memcmp(copy, cube, sizeof cube) != 0);
    int m[3][3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
    int flat[2][3] = {1, 2, 3, 4};
    printf("%d %d %d %ld %ld\n", trace(m, 3), flat[1][0], flat[1][2], total(m), total(flat));
    int(*row)[3] = m;
    row++;
    printf("%d %d %d\n", (*row)[1], row[1][2], **row);
    Board b{}, d;
    memset(b.cell, '.', sizeof b.cell);
    b.cell[1][1] = 'X', b.score[1][0] = 3;
    d = b;
    d.cell[0][0] = 'O';
    printf("%.9s %.9s %d %d\n", &b.cell[0][0], &d.cell[0][0], (&d.score[0][0])[2], b.cell[0][0] == '.');
    double grid[2][2] = {{0.5, 1.5}, {2.5, 3.5}};
    double* g = grid[0];
    printf("%.1f %.1f\n", g[3], g[0] + *(g + 2));
    std::sort(&m[0][0], &m[0][0] + 9, [](int a, int b) { return a > b; });
    printf("%d %d %d\n", m[0][0], m[1][1], m[2][2]);
    std::swap(m[0], m[2]);
    printf("%d %d %d\n", m[0][0], m[2][0], (&m[0][0])[8]);
    const char* names[2][2] = {{"a", "b"}, {"c", "d"}};
    const char** q = &names[0][0];
    printf("%s%s%s\n", q[0], q[3], names[1][0]);
    char lines[3][8] = {"one", "two", "three"};
    printf("%s %s %c %zu\n", lines[1], lines[2], lines[0][1], strlen(lines[2]));
    strcpy(lines[0], "zero");
    std::cout << lines[0] << ' ' << sizeof lines / sizeof *lines << '\n';
}
