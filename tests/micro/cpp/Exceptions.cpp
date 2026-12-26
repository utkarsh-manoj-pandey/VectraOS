// Exceptions, and what ends on the way out
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <memory>
using namespace std;
struct Guard { string n; Guard(string s) : n(s) { cout << "+" << n << ' '; } ~Guard() { cout << "-" << n << ' '; } };
class MyErr : public runtime_error { int c; public: MyErr(const string &m, int c) : runtime_error(m), c(c) {} int code() const { return c; } };
int f(int x) { Guard g("f" + to_string(x)); if (x == 0) throw MyErr("zero", 42); if (x < 0) throw invalid_argument("negative"); return f(x - 1); }
void rethrow() { try { f(1); } catch (const exception &e) { cout << "[" << e.what() << "] "; throw; } }
struct Bad { Guard a{"a"}; Guard b{"b"}; Bad() { throw 5; } ~Bad() { cout << "never"; } };
int noex() noexcept { return 1; }
int main() {
    try { f(2); } catch (const MyErr &e) { cout << e.what() << e.code() << '\n'; }
    try { f(-1); } catch (const logic_error &e) { cout << e.what() << '\n'; } catch (...) { cout << "??\n"; }
    try { rethrow(); } catch (MyErr &e) { cout << "outer " << e.code() << '\n'; }
    try { Bad b; } catch (int i) { cout << "int " << i << '\n'; }
    try { throw "text"; } catch (const char *s) { cout << s << '\n'; }
    try { throw string("str"); } catch (string &s) { cout << s << '\n'; }
    try { vector<int> v(3); v.at(5) = 1; } catch (exception &e) { cout << e.what() << '\n'; }
    try { stoi("abc"); } catch (invalid_argument &e) { cout << e.what() << '\n'; }
    try { stoi("99999999999"); } catch (out_of_range &e) { cout << e.what() << '\n'; }
    try { string s = "abc"; s.substr(10); } catch (out_of_range &e) { cout << e.what() << '\n'; }
    try { try { throw 1; } catch (int) { throw 2.5; } } catch (double d) { cout << d << '\n'; }
    try { Guard g("x"); auto p = make_unique<Guard>("y"); throw runtime_error("boom"); } catch (const runtime_error &e) { cout << e.what() << '\n'; }
    cout << noexcept(noex()) << noexcept(f(1)) << '\n';
    int *p = nullptr; try { if (!p) throw logic_error("null"); } catch (const exception &e) { cout << e.what() << '\n'; }
    throw MyErr("the end", 1);
}
