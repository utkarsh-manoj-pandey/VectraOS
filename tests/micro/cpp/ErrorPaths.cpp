// Errors: own hierarchy, rethrow, nested, function try blocks, noexcept, scope guards, error codes, expected
#include <cmath>
#include <exception>
#include <expected>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <typeinfo>
#include <vector>
class AppError : public std::runtime_error { int code_; public: AppError(const std::string& w, int c) : std::runtime_error(w), code_(c) {} int code() const noexcept { return code_; } virtual std::string kind() const { return "app"; } };
class IoError : public AppError { std::string path_; public: IoError(std::string p) : AppError("cannot open " + p, 2), path_(std::move(p)) {} const std::string& path() const { return path_; } std::string kind() const override { return "io"; } };
struct ParseError : AppError { int line; using AppError::AppError; ParseError(const std::string& w, int l) : AppError(w + " in line " + std::to_string(l), 3), line(l) {} std::string kind() const override { return "parse"; } };
class Guard { std::function<void()> f; public: explicit Guard(std::function<void()> f) : f(std::move(f)) {} ~Guard() { if (f) f(); } void dismiss() { f = nullptr; } Guard(const Guard&) = delete; };
struct Res { std::string n; Res(std::string s) : n(std::move(s)) { std::cout << '<' << n; } ~Res() { std::cout << n << '>'; } };
void level3(int k) { Res r("3"); switch (k) { case 0: return; case 1: throw IoError("/etc/x"); case 2: throw ParseError("bad token", 7); case 3: throw std::out_of_range("range"); case 4: throw 42; case 5: throw std::string("text"); case 6: throw "literal"; case 7: throw std::make_unique<int>(5); default: throw AppError("other", k); } }
void level2(int k) { Res r("2"); try { level3(k); } catch (const ParseError& e) { std::cout << "(seen " << e.line << ")"; throw; } catch (const std::logic_error&) { std::cout << "(logic)"; std::throw_with_nested(std::runtime_error("wrapped")); } }
void explain(const std::exception& e, int depth = 0) { std::cout << std::string(depth, ' ') << e.what() << '\n'; try { std::rethrow_if_nested(e); } catch (const std::exception& in) { explain(in, depth + 1); } }
void level1(int k) { Res r("1"); try { level2(k); std::cout << " fine\n"; } catch (const IoError& e) { std::cout << ' ' << e.kind() << ' ' << e.path() << ' ' << e.code() << '\n'; } catch (AppError& e) { std::cout << ' ' << e.kind() << ' ' << e.what() << ' ' << e.code() << '\n'; } catch (const std::exception& e) { std::cout << ' '; explain(e); } catch (int i) { std::cout << " int " << i << '\n'; } catch (const std::string& s) { std::cout << " string " << s << '\n'; } catch (const char* s) { std::cout << " chars " << s << '\n'; } catch (...) { std::cout << " something\n"; } }
struct Member { int v; Member(int x) : v(x) { if (x < 0) throw std::invalid_argument("negative member"); } }; struct Holder { Member m; Holder(int x) try : m(x) { std::cout << "holder ok\n"; } catch (const std::exception& e) { std::cout << "caught in constructor: " << e.what() << '\n'; } };
int safe_div(int a, int b) { if (!b) throw std::domain_error("division by zero"); return a / b; } int f() noexcept { return 1; } int g() { return 2; }
std::expected<double, std::string> root(double x) { if (x < 0) return std::unexpected("negative: " + std::to_string(x)); return std::sqrt(x); }
int main() {
    for (int k = 0; k <= 8; ++k) level1(k); Holder h(1); try { Holder bad(-1); } catch (const std::invalid_argument& e) { std::cout << "again: " << e.what() << '\n'; }
    { Guard gd([] { std::cout << "cleanup\n"; }); Guard no([] { std::cout << "never\n"; }); no.dismiss(); std::cout << "work\n"; } std::cout << noexcept(f()) << noexcept(g()) << noexcept(1 + 1) << '\n';
    std::exception_ptr p; try { safe_div(1, 0); } catch (...) { p = std::current_exception(); } try { if (p) std::rethrow_exception(p); } catch (const std::domain_error& e) { std::cout << "later: " << e.what() << '\n'; }
    std::error_code ec = std::make_error_code(std::errc::no_such_file_or_directory); std::cout << ec.value() << ' ' << ec.message() << ' ' << bool(ec) << '\n'; try { throw std::system_error(ec, "open"); } catch (const std::system_error& e) { std::cout << e.what() << ' ' << (e.code() == std::errc::no_such_file_or_directory) << '\n'; }
    for (double x : {16.0, -1.0}) { auto r = root(x); if (r) std::cout << *r << '\n'; else std::cout << r.error() << '\n'; } std::cout << root(81).transform([](double d) { return d + 1; }).value() << ' ' << root(-4).value_or(0) << '\n'; try { root(-9).value(); } catch (const std::bad_expected_access<std::string>& e) { std::cout << e.error() << '\n'; }
    std::vector<int> v{1, 2, 3}; try { v.at(5); } catch (const std::out_of_range& e) { std::cout << e.what() << '\n'; } try { std::stoi("abc"); } catch (const std::exception& e) { std::cout << e.what() << '\n'; } try { std::stoi("99999999999"); } catch (const std::out_of_range& e) { std::cout << e.what() << '\n'; } try { std::string("abc").substr(5); } catch (const std::exception& e) { std::cout << e.what() << '\n'; }
    try { try { throw IoError("a"); } catch (AppError& e) { std::cout << typeid(e).name() << ' '; throw; } } catch (std::exception& e) { std::cout << typeid(e).name() << ' ' << (dynamic_cast<IoError*>(&e) != nullptr) << (dynamic_cast<ParseError*>(&e) != nullptr) << '\n'; } std::cout << std::uncaught_exceptions() << std::endl; throw ParseError("the end", 99);
}
