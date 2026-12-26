// abs of floating point numbers
#include <cmath>
#include <iostream>
#include <vector>
using namespace std;
int main() {
    vector<vector<double>> a{{4, 7, -2}, {2, 6, 1}};
    int p = 0, r = 1, c = 0;
    cout << abs(a[r][2]) << endl;
    if (abs(a[r][c]) > abs(a[p][c])) p = r;
    if (abs(a[p][c]) < 1e-12) throw runtime_error("singular");
    swap(a[p], a[c]);
    double d = a[c][c];
    for (double& x : a[c]) x /= d;
    cout << a[0][0] << a[0][1] << endl;
}
