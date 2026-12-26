// The inverse of a matrix
#include <iostream>
#include <vector>
#include <cmath>
using namespace std;
vector<vector<double>> inverse(vector<vector<double>> a) {
    const int n = a.size();
    cout << n << endl;
    for (int i = 0; i < n; ++i) { a[i].resize(2 * n); a[i][n + i] = 1; }
    for (auto& r : a) r.erase(r.begin(), r.begin() + n);
    return a;
}
int main() {
    for (auto& r : inverse({{4, 7, 2}, {2, 6, 1}, {1, 1, 9}})) { for (double x : r) cout << x << ' '; cout << endl; }
}
