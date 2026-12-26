// Classes that inherit from their template parameter
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
struct Core { std::string name = "core"; Core() = default; Core(std::string n) : name(std::move(n)) {} void go() { std::cout << "go " << name << '\n'; } int v() const { return 1; } };
template <class Base> struct Logged : Base { using Base::Base; int calls = 0; void go() { std::cout << "log" << ++calls << ": "; Base::go(); } };
template <class Base> struct Timed : Base { using Base::Base; void go() { std::cout << "time: "; Base::go(); } int v() const { return Base::v() + 10; } };
template <class T> struct NoCheck { static void check(T) {} };
template <class T> struct PosCheck { static void check(T x) { if (x < 0) throw std::runtime_error("negative"); } };
template <class T, template <class> class Check = NoCheck> struct Safe : Check<T> { T last{}; T get(T x) { Check<T>::check(x); this->check(x); return last = x; } };
struct Loud { static std::string say(const std::string& s) { return s + "!"; } };
struct Quiet { static std::string say(const std::string& s) { return "(" + s + ")"; } };
template <class Policy = Quiet> struct Greeter : private Policy { std::string name; std::string hello() const { return this->say("hello " + name); } };
struct App : Logged<Core> { int k = 3; void run() { go(); go(); } };
int main() {
    Timed<Logged<Core>> a; a.go(); a.go(); std::cout << a.v() << ' ' << a.calls << '\n';
    Logged<Timed<Core>> b("mine"); b.go(); std::cout << b.name << b.v() << '\n';
    Safe<int> s; std::cout << s.get(-1); Safe<int, PosCheck> t; try { t.get(5); t.get(-1); } catch (const std::exception& e) { std::cout << e.what() << t.last << '\n'; }
    Greeter<Loud> g; g.name = "bob"; Greeter<> q{}; q.name = "ann"; std::cout << g.hello() << q.hello() << '\n';
    App app; app.run(); std::cout << app.calls << app.k << '\n';
    std::vector<Logged<Core>> v(2); v[1].go(); Core& c = v[1]; c.go();
}
