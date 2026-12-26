// A three-dimensional vector with a spaceship
#include <cmath>
#include <complex>
#include <iostream>
#include <vector>
using namespace std;
template <class T> concept Number = is_arithmetic_v<T>;
template <Number T> struct Vec3 {
    T x, y, z;
    auto operator<=>(const Vec3&) const = default;
    template <Number U> auto operator+(const Vec3<U>& o) const -> Vec3<common_type_t<T, U>> { return {x + o.x, y + o.y, z + o.z}; }
    friend Vec3 operator*(T k, const Vec3& v) { return {k * v.x, k * v.y, k * v.z}; }
    T dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
};
template <Number T> ostream& operator<<(ostream& os, const Vec3<T>& v) { return os << '<' << v.x << ' ' << v.y << ' ' << v.z << '>'; }
int main() {
    double d = -4.5;
    vector<double> a{1, -2};
    cout << abs(d) << (abs(a[0]) > abs(a[1])) << endl;
    cout << d * a[0] << endl;
    Vec3<int> u{1, 2, 3}, v{4, 5, 6};
    cout << u + v << 3 * u << (u < v) << endl;
    a[0] -= d * a[1];
    cout << a[0] << endl;
}
