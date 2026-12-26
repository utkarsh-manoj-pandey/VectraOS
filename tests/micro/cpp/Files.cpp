// Files, streams, formatting, dates of a fixed moment, exceptions while objects end
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <print>
#include <set>
#include <sstream>
#include <string>
#include <vector>
namespace fs = std::filesystem;
struct Student { std::string name; int age; double grade; };
std::istream& operator>>(std::istream& in, Student& s) { return in >> s.name >> s.age >> s.grade; }
std::ostream& operator<<(std::ostream& out, const Student& s) { return out << std::format("{:<8}|{:>3}|{:6.2f}", s.name, s.age, s.grade); }
template <> struct std::formatter<Student> : std::formatter<std::string> { auto format(const Student& s, auto& ctx) const { return std::formatter<std::string>::format(s.name + "!", ctx); } };
struct Guard { const char* n; ~Guard() { std::cout << "~" << n << ' '; } };
void deep(int n) { Guard g{n == 2 ? "two" : n == 1 ? "one" : "zero"}; if (!n) throw std::runtime_error("bottom"); deep(n - 1); }
int main() {
    const fs::path dir = fs::temp_directory_path() / ("vx_files_" + std::to_string(std::time(nullptr) % 100000));
    fs::create_directories(dir / "sub");
    { std::ofstream f(dir / "in.txt"); f << "Ann 21 1.7\nBob 34 2.35\nCy 19 3\n"; }
    std::vector<Student> v;
    { std::ifstream f(dir / "in.txt"); Student s; while (f >> s) v.push_back(s); std::cout << f.eof() << f.fail() << v.size() << '\n'; }
    for (auto& s : v) std::cout << s << '\n';
    std::ofstream(dir / "in.txt", std::ios::app) << "Di 40 1.0\n";
    std::ifstream f(dir / "in.txt"); std::string line; int n = 0; while (std::getline(f, line)) n += line.size(); std::cout << n << ' ' << fs::file_size(dir / "in.txt") << '\n';
    f.clear(); f.seekg(0); std::getline(f, line, ' '); std::cout << line << ' ' << f.tellg() << '\n';
    std::fstream b(dir / "sub/bin", std::ios::out | std::ios::binary); int data[] = {1, 256, 65536}; b.write(reinterpret_cast<const char*>(data), sizeof data); b.close();
    std::ifstream bi(dir / "sub/bin", std::ios::binary); int back[3]{}; bi.read(reinterpret_cast<char*>(back), sizeof back); std::cout << back[0] + back[1] + back[2] << ' ' << bi.gcount() << '\n';
    std::set<std::string> seen; for (auto& e : fs::recursive_directory_iterator(dir)) seen.insert(e.path().filename().string() + (e.is_directory() ? "/" : "")); for (auto& s : seen) std::cout << s << ' ';
    fs::rename(dir / "in.txt", dir / "out.txt"); fs::copy_file(dir / "out.txt", dir / "c.txt"); std::cout << fs::exists(dir / "in.txt") << fs::exists(dir / "c.txt") << ' ' << (dir / "out.txt").extension() << ' ' << (dir / "out.txt").stem().string() << ' ' << fs::remove_all(dir) << '\n';
    std::ifstream none("/does/not/exist"); std::cout << !none << none.is_open() << '\n';
    std::cout << std::format("{:08.3f}|{:+d}|{:#x}|{:#010b}|{:^9}|{:*<6}|{:>{}}|{}|{:c}|{:e}", 3.14159, 7, 255, 5, "mid", "ab", "r", 4, true, 'z', 12345.678) << '\n';
    std::cout << std::format("{0} {1} {0} {{}} {2}", 1, 2.0, v[0]) << '\n';
    std::print("{} {:.3} {}\n", 1.0f / 3, 2.0 / 3, 1e100); std::println("{}", 5);
    std::tm t{}; t.tm_year = 126; t.tm_mon = 11; t.tm_mday = 24; t.tm_hour = 18; t.tm_min = 5; char buf[64]; std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M %j", &t); std::cout << buf << ' ' << std::put_time(&t, "%d.%m.%y") << '\n';
    try { deep(2); } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
    try { try { throw std::out_of_range("inner"); } catch (std::exception& e) { std::throw_with_nested(std::runtime_error("outer")); } } catch (const std::exception& e) { std::cout << e.what(); try { std::rethrow_if_nested(e); } catch (const std::exception& i) { std::cout << " <- " << i.what() << '\n'; } }
    try { std::vector<int> x(3); x.at(5) = 1; } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
    try { throw 42; } catch (int x) { std::cout << x; } catch (...) { std::cout << "?"; }
    std::printf(" %5.1f|%-5s|%05d|%x|%c|%%|%s\n", 2.25, "ab", 42, 255, 'q', std::string("str").c_str());
    std::istringstream mixed("12 0x1f 3.5 word"); int i, h; double d; std::string w; mixed >> i >> std::hex >> h >> std::dec >> d >> w; std::cout << i + h << d << w << ' ' << mixed.eof() << '\n';
    int bad; std::istringstream e("x1"); if (!(e >> bad)) { e.clear(); char c; e >> c >> bad; std::cout << c << bad << '\n'; }
    std::atexit([] { std::cout << "bye\n"; }); std::exit(3);
}
