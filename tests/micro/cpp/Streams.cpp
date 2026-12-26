// Reading and writing with streams
#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <string>
#include <cstdio>
#include <vector>
using namespace std;
int main() {
    int n; double d; string w, line; char c;
    cin >> n >> d >> w; cout << n << ' ' << d << ' ' << w << '\n';
    cin >> c; cout << c << '\n'; cin.ignore(); getline(cin, line); cout << '[' << line << "]\n"; getline(cin, line); cout << '[' << line << "]\n";
    vector<int> v; int x; while (cin >> x) v.push_back(x); cout << v.size() << ' ' << cin.eof() << cin.fail() << '\n';
    cin.clear(); cout << (bool)cin << '\n';
    { ofstream o("/tmp/t.txt"); o << "line one\nline two\n" << 3.5 << ' ' << 42 << endl; }
    ifstream i("/tmp/t.txt"); while (getline(i, line)) cout << line.size() << ':' << line << '\n';
    i.close(); i.open("/tmp/t.txt"); stringstream ss; ss << i.rdbuf(); cout << ss.str();
    ofstream a("/tmp/t.txt", ios::app); a << "more\n"; a.close(); ifstream j("/tmp/t.txt"); int lines = 0; while (getline(j, line)) lines++; cout << lines << '\n';
    ifstream none("/nonexistent"); cout << none.is_open() << !none << '\n';
    printf("%5d|%-5d|%05d|%x|%X|%o|%c|%s|%.2f|%e|%g|%%|%10.3f|%-10s|%+d\n", 42, 42, 42, 255, 255, 8, 'z', "str", 3.14159, 12345.678, 0.0001, 2.5, "ab", 5);
    printf("%ld %lld %lu %u %zu\n", 1L, 2LL, 3UL, 4U, sizeof(int));
    char buf[50]; snprintf(buf, sizeof buf, "%d-%s", 7, "x"); cout << buf << '\n'; sscanf("12 abc 3.5", "%d %s %lf", &n, buf, &d); cout << n << buf << d << '\n';
    cout << scientific << 12345.6789 << ' ' << setprecision(2) << 0.00012 << defaultfloat << setprecision(6) << '\n';
    cout << setw(6) << setfill('0') << 42 << setfill(' ') << ' ' << showpos << 5 << noshowpos << ' ' << uppercase << hex << 255 << dec << nouppercase << '\n';
    cout << left << setw(10) << "name" << right << setw(6) << "qty" << '\n' << setw(5) << 'c' << setw(8) << 2.5 << setw(6) << true << '\n';
    istringstream is("1 2 three 4"); int sum = 0; while (is >> x) sum += x; is.clear(); is >> w >> x; cout << sum << w << x << '\n';
    ostringstream os; os << "a" << 1 << 'b'; cout << os.str() << os.str().size() << '\n'; cerr << "err\n"; clog << "log\n";
    cout << 1.0f / 3 << ' ' << 1e100 << ' ' << 123456789.0 << ' ' << 0.1 + 0.2 << ' ' << -0.0 << ' ' << 1.0 / 0 << ' ' << 5.0e-324 << '\n';
    putchar('A'); puts("BC"); fputs("DE\n", stdout); fprintf(stderr, "%d\n", 5);
    cout << string(3, '-') << string("abc", 2) << '\n'; cout.put('x').write("yz12", 2) << endl; cout << "end" << flush; cout << '\n';
}
