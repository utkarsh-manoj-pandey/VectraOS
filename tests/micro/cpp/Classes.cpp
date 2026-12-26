// Classes: constructors, inheritance, operators, static members
#include <iostream>
#include <string>
#include <vector>
#include <memory>
using namespace std;
class Shape {
protected:
    string name;
public:
    Shape(const string &n) : name(n) { cout << "Shape(" << name << ")\n"; }
    virtual ~Shape() { cout << "~Shape(" << name << ")\n"; }
    virtual double area() const = 0;
    virtual void print() const { cout << name << " area=" << area() << '\n'; }
};
class Circle : public Shape {
    double r;
public:
    Circle(double r) : Shape("circle"), r(r) {}
    ~Circle() override { cout << "~Circle\n"; }
    double area() const override { return 3.14 * r * r; }
};
class Rect : public Shape {
    double w, h;
public:
    Rect(double w, double h) : Shape("rect"), w(w), h(h) {}
    double area() const override { return w * h; }
    void print() const override { cout << "[" << w << "x" << h << "] "; Shape::print(); }
};
class Counter {
    static int count;
    int id;
public:
    Counter() : id(++count) {}
    Counter(const Counter &o) : id(++count) { cout << "copy of " << o.id << " is " << id << '\n'; }
    ~Counter() { --count; }
    static int alive() { return count; }
    int getId() const { return id; }
};
int Counter::count = 0;
struct Vec {
    double x = 0, y = 0;
    Vec() = default;
    Vec(double x, double y) : x(x), y(y) {}
    Vec operator+(const Vec &o) const { return Vec(x + o.x, y + o.y); }
    Vec &operator+=(const Vec &o) { x += o.x; y += o.y; return *this; }
    bool operator==(const Vec &o) const { return x == o.x && y == o.y; }
    Vec operator-() const { return {-x, -y}; }
    double operator[](int i) const { return i ? y : x; }
    Vec &operator++() { ++x; return *this; }
    Vec operator++(int) { Vec t = *this; ++*this; return t; }
    friend ostream &operator<<(ostream &os, const Vec &v) { return os << '(' << v.x << ", " << v.y << ')'; }
    friend Vec operator*(double k, const Vec &v) { return {k * v.x, k * v.y}; }
};
class Stack {
    int *data; int cap, n;
public:
    explicit Stack(int c = 4) : data(new int[c]), cap(c), n(0) {}
    Stack(const Stack &o) : data(new int[o.cap]), cap(o.cap), n(o.n) { for (int i = 0; i < n; i++) data[i] = o.data[i]; }
    Stack &operator=(Stack o) { swap(data, o.data); swap(cap, o.cap); swap(n, o.n); return *this; }
    ~Stack() { delete[] data; }
    void push(int x) { if (n == cap) { int *d = new int[cap * 2]; for (int i = 0; i < n; i++) d[i] = data[i]; delete[] data; data = d; cap *= 2; } data[n++] = x; }
    int pop() { return data[--n]; }
    bool empty() const { return n == 0; }
    int size() const { return n; }
};
struct Node { int val; Node *next; Node(int v, Node *n = nullptr) : val(v), next(n) {} };
int main() {
    {
        vector<unique_ptr<Shape>> shapes;
        shapes.push_back(make_unique<Circle>(2));
        shapes.push_back(make_unique<Rect>(3, 4));
        for (const auto &s : shapes) s->print();
    }
    Shape *sp = new Rect(1, 2);
    sp->print();
    if (Circle *c = dynamic_cast<Circle *>(sp)) cout << "circle\n"; else cout << "not a circle\n";
    delete sp;
    Counter a, b; { Counter c = a; cout << Counter::alive() << '\n'; }
    cout << Counter::alive() << ' ' << b.getId() << '\n';
    Vec v(1, 2), w{3, 4};
    cout << v + w << ' ' << -v << ' ' << 2 * v << ' ' << (v == w) << ' ' << v[1] << ' ' << v++ << ' ' << ++v << '\n';
    v += w; cout << v << '\n';
    Stack s; for (int i = 0; i < 10; i++) s.push(i * i);
    Stack t = s; t.push(1000); s = t;
    while (!s.empty()) cout << s.pop() << ' ';
    cout << '\n';
    Node *head = nullptr;
    for (int i = 0; i < 5; i++) head = new Node(i, head);
    for (Node *n = head; n; n = n->next) cout << n->val << "->";
    cout << "null\n";
    while (head) { Node *n = head->next; delete head; head = n; }
}
