// Virtual functions, several bases, dynamic_cast
#include <iostream>
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>
using std::cout;
struct Device {
    int id;
    explicit Device(int i) : id(i) { cout << "Device(" << i << ") "; }
    virtual ~Device() { cout << "~Device "; }
    virtual std::string name() const { return "device"; }
};
struct Scanner : virtual Device {
    Scanner(int i) : Device(i) { cout << "Scanner "; }
    ~Scanner() override { cout << "~Scanner "; }
    std::string name() const override { return "scanner"; }
    virtual void scan() { cout << "scan" << id << ' '; }
};
struct Printer : virtual Device {
    Printer(int i) : Device(i + 100) { cout << "Printer "; }
    ~Printer() override { cout << "~Printer "; }
    std::string name() const override { return "printer"; }
    virtual void print() { cout << "print" << id << ' '; }
};
struct Copier final : Scanner, Printer {
    Copier() : Device(7), Scanner(1), Printer(2) { cout << "Copier\n"; }
    ~Copier() override { cout << "\n~Copier "; }
    std::string name() const override { return "copier=" + Scanner::name() + "+" + Printer::name(); }
    void print() override { cout << "copy "; Printer::print(); }
};
struct Base {
    Base() { init(); }
    virtual ~Base() { done(); }
    virtual void init() { cout << "Base::init "; }
    virtual void done() { cout << "Base::done\n"; }
    void run() { before(); work(); }
private:
    virtual void before() { cout << "[before] "; }
protected:
    virtual void work() = 0;
};
class Child : public Base {
    std::string s = "child";
public:
    Child() { init(); }
    ~Child() { done(); }
    void init() override { cout << "Child::init " << s << ' '; }
    void done() override { cout << "Child::done "; }
private:
    void before() override { cout << "[child] "; }
    void work() override { cout << "work\n"; }
};
template <class D> struct Comparable {
    friend bool operator!=(const D& a, const D& b) { return !(a == b); }
    friend bool operator>(const D& a, const D& b) { return b < a; }
    D& self() { return static_cast<D&>(*this); }
    void hello() { self().greet("crtp"); }
};
struct Money : Comparable<Money> {
    int c;
    explicit Money(int c) : c(c) {}
    bool operator==(const Money& o) const { return c == o.c; }
    bool operator<(const Money& o) const { return c < o.c; }
    void greet(const char* w) const { cout << w << ' ' << c << '\n'; }
};
template <typename... Ts> struct Overload : Ts... { using Ts::operator()...; };
struct A { int a = 1; void f() { cout << "A::f "; } void g(int) { cout << "A::g(int) "; } };
struct B : A { using A::g; int a = 2; void f() { A::f(); cout << "B::f "; } void g(const char*) { cout << "B::g(str) "; } };
struct Shape { virtual double area() const = 0; virtual ~Shape() = default; virtual std::unique_ptr<Shape> clone() const = 0; };
template <class D> struct Cloner : Shape { std::unique_ptr<Shape> clone() const override { return std::make_unique<D>(static_cast<const D&>(*this)); } };
struct Square : Cloner<Square> { double s; Square(double s) : s(s) {} double area() const override { return s * s; } };
struct Circle : Cloner<Circle> { double r; Circle(double r) : r(r) {} double area() const override { return 3 * r * r; } };
struct Animal { virtual ~Animal() = default; };
struct Dog : Animal { void bark() { cout << "woof "; } };
struct Cat : Animal {};
int main() {
    {
        Copier c;
        Device& d = c;
        Scanner* s = &c;
        cout << d.name() << ' ' << s->name() << ' ';
        s->scan();
        if (auto* p = dynamic_cast<Printer*>(s)) p->print();
        cout << (static_cast<Device*>(s) == static_cast<Device*>(static_cast<Printer*>(&c)));
    }
    cout << '\n';
    { std::unique_ptr<Base> b = std::make_unique<Child>(); b->run(); }
    Money x(5), y(7);
    cout << (x != y) << (x > y) << (y > x) << ' ';
    x.hello();
    B b;
    b.f(); b.g(1); b.g("x"); b.A::f(); cout << b.a << b.A::a << static_cast<A&>(b).a << '\n';
    std::vector<std::unique_ptr<Shape>> v;
    v.push_back(std::make_unique<Square>(2)); v.push_back(std::make_unique<Circle>(1));
    for (int i = 0; i < 2; ++i) v.push_back(v[i]->clone());
    for (auto& s : v) cout << s->area() << ' ';
    cout << '\n';
    Dog d; Cat k;
    for (Animal* a : std::initializer_list<Animal*>{&d, &k}) { if (auto* p = dynamic_cast<Dog*>(a)) p->bark(); else cout << "no dog "; cout << (typeid(*a) == typeid(Dog)) << typeid(*a).name() << ' '; }
    try { dynamic_cast<Dog&>(static_cast<Animal&>(k)); } catch (const std::bad_cast& e) { cout << e.what() << '\n'; }
    int (A::*unused)() = nullptr;
    void (B::*pm)(const char*) = &B::g;
    int A::*pa = &A::a;
    (b.*pm)("y"); cout << b.*pa << (unused == nullptr) << '\n';
}
