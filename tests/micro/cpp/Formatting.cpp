// std::format, chrono, regular expressions, text and numbers
#include <iostream>
#include <string>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>
#include <regex>
#include <charconv>
#include <bitset>
#include <random>
#include <chrono>
#include <typeinfo>
#include <filesystem>
#include <fstream>
#include <bit>
#include <limits>
using namespace std;
int main() {
    string s = "The quick brown fox"; s.replace(4, 5, "slow"); cout << s << ' ' << s.rfind('o') << ' ' << s.find_first_of("aeiou") << ' ' << s.find_last_not_of("xo") << '\n'; s.insert(3, ","); s.erase(0, 1); s.push_back('!'); s.pop_back(); cout << s << s.compare("he") << (s < "zebra") << '\n';
    cout << to_string(42) + to_string(3.5) << stoi("12abc") << stod("2.5e3") << stoi("ff", nullptr, 16) << stol("-7") << '\n'; string t(5, 'x'); t.resize(7, 'y'); cout << t << t.back() << t.empty() << ' ' << t.c_str() << strlen(t.c_str()) << '\n';
    char b[20] = "hello"; strcat(b, " w"); cout << b << strlen(b) << strcmp("a", "b") << (strchr(b, 'l') - b) << '\n'; char *tok = strtok(b, " "); while (tok) { cout << tok << '.'; tok = strtok(nullptr, " "); } cout << '\n';
    regex re(R"((\w+)@(\w+)\.com)"); string text = "ann@site.com, bob@mail.com"; smatch m; if (regex_search(text, m, re)) cout << m[0] << ' ' << m[1] << ' ' << m.str(2) << ' ' << m.position() << m.size() << '\n';
    for (sregex_iterator i(text.begin(), text.end(), re), e; i != e; ++i) cout << (*i)[1] << ' '; cout << regex_replace(text, re, "<$1>") << regex_match("abc", regex("a.c")) << '\n';
    regex ws("[,\\s]+"); for (sregex_token_iterator i(text.begin(), text.end(), ws, -1), e; i != e; ++i) cout << '{' << *i << '}'; cout << '\n';
    int val = 0; auto [p, ec] = from_chars("123xyz", "123xyz" + 6, val); cout << val << (ec == errc()) << *p << '\n'; char out[20]; auto r = to_chars(out, out + 20, 255, 16); cout << string(out, r.ptr) << '\n';
    bitset<8> bs(0b10110); cout << bs << ' ' << bs.count() << bs[1] << bs.test(0) << ' ' << (bs << 1) << ' ' << bs.to_ulong() << ' ' << ~bs << '\n';
    mt19937 g(42); cout << g() << ' ' << g() << ' '; uniform_int_distribution<int> d(1, 6); for (int i = 0; i < 10; i++) cout << d(g); uniform_real_distribution<> u(0, 1); cout << ' ' << u(g) << ' '; normal_distribution<> nd(5, 2); cout << nd(g) << ' ' << nd(g) << ' '; vector<int> sh{1, 2, 3, 4, 5, 6, 7}; shuffle(sh.begin(), sh.end(), g); for (int x : sh) cout << x; cout << '\n';
    using namespace chrono; auto du = 3661s; cout << duration_cast<hours>(du).count() << duration_cast<minutes>(du).count() << ' ' << (90min).count() << ' ' << duration<double>(1500ms).count() << ' ' << (1h + 30min) / 1min << ' ' << (5ms > 4ms) << '\n';
    auto t0 = steady_clock::now(); auto el = steady_clock::now() - t0; cout << (el.count() >= 0) << '\n'; cout << typeid(int).name() << typeid(string).name() << (typeid(1) == typeid(2)) << '\n';
    namespace fs = filesystem; fs::path pa = "/usr/local/file.tar.gz"; cout << pa.filename() << pa.extension() << pa.stem() << pa.parent_path() << (pa / "x") << '\n'; fs::create_directories("/tmp/vtest/a"); { ofstream("/tmp/vtest/f.txt") << "12345"; } cout << fs::exists("/tmp/vtest/f.txt") << fs::file_size("/tmp/vtest/f.txt") << fs::is_directory("/tmp/vtest/a"); int n = 0; for (auto &x : fs::directory_iterator("/tmp/vtest")) n += x.path().filename().string().size(); cout << n << fs::remove_all("/tmp/vtest") << '\n';
    cout << popcount(255u) << bit_width(8u) << countl_zero(1u) << has_single_bit(8u) << bit_ceil(5u) << rotl(1u, 4) << '\n'; cout << numeric_limits<int>::max() << ' ' << numeric_limits<double>::epsilon() << ' ' << numeric_limits<unsigned char>::digits << '\n';
    string line = "  trim me "; line.erase(0, line.find_first_not_of(' ')); line.erase(line.find_last_not_of(' ') + 1); cout << '[' << line << ']' << count_if(line.begin(), line.end(), [](unsigned char c) { return isalpha(c); }) << '\n'; stringstream ss; ss << 5 << ' ' << 2.5; int i5; double d5; ss >> i5 >> d5; cout << i5 + d5 << '\n';
    cout << isdigit('5') / 1 % 2 << isupper('a') << (char)toupper('q') << '\n'; istringstream csv("a;b;c"); string f; while (getline(csv, f, ';')) cout << f << '|'; cout << '\n'; string big = "zyx"; sort(big.begin(), big.end()); reverse(big.begin(), big.end()); cout << big << string(big.rbegin(), big.rend()) << '\n';
    try { fs::file_size("/nope"); } catch (const fs::filesystem_error &e) { cout << e.what() << '\n'; } try { regex bad("(a"); } catch (const regex_error &e) { cout << e.what() << '\n'; }
}
