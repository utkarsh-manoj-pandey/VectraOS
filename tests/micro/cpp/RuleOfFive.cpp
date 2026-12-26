// Memory by hand: rule of five, a list, a tree and a vector of its own, order of construction and destruction
#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
class Buffer {
    char* data_; std::size_t size_; static int live;
public:
    explicit Buffer(const char* s = "") : data_(nullptr), size_(0) { while (s[size_]) ++size_; data_ = new char[size_ + 1]; std::copy(s, s + size_ + 1, data_); ++live; std::cout << "+" << data_ << ' '; }
    Buffer(const Buffer& o) : data_(new char[o.size_ + 1]), size_(o.size_) { std::copy_n(o.data_, size_ + 1, data_); ++live; std::cout << "copy " << data_ << ' '; }
    Buffer(Buffer&& o) noexcept : data_(std::exchange(o.data_, nullptr)), size_(std::exchange(o.size_, 0)) { ++live; std::cout << "move " << data_ << ' '; }
    Buffer& operator=(const Buffer& o) { if (this != &o) { Buffer t(o); swap(t); } std::cout << "= "; return *this; }
    Buffer& operator=(Buffer&& o) noexcept { swap(o); std::cout << "=& "; return *this; }
    ~Buffer() { --live; std::cout << "-" << (data_ ? data_ : "null") << ' '; delete[] data_; }
    void swap(Buffer& o) noexcept { std::swap(data_, o.data_); std::swap(size_, o.size_); }
    char& operator[](std::size_t i) { if (i >= size_) throw std::out_of_range("Buffer index " + std::to_string(i)); return data_[i]; }
    const char* c_str() const { return data_; } std::size_t size() const { return size_; } static int count() { return live; }
};
int Buffer::live = 0;
template <typename T> class List {
    struct Node { T v; Node *prev, *next; }; Node *head = nullptr, *tail = nullptr; std::size_t n = 0;
public:
    class iterator {
        Node* p; friend class List;
    public:
        using iterator_category = std::forward_iterator_tag; using value_type = T; using difference_type = std::ptrdiff_t; using pointer = T*; using reference = T&;
        explicit iterator(Node* p = nullptr) : p(p) {} T& operator*() const { return p->v; } T* operator->() const { return &p->v; }
        iterator& operator++() { p = p->next; return *this; } iterator operator++(int) { auto t = *this; p = p->next; return t; } bool operator==(const iterator&) const = default;
    };
    List() = default; List(std::initializer_list<T> l) { for (const T& x : l) push_back(x); } List(const List& o) { for (Node* p = o.head; p; p = p->next) push_back(p->v); }
    List& operator=(List o) { std::swap(head, o.head); std::swap(tail, o.tail); std::swap(n, o.n); return *this; } ~List() { clear(); }
    void push_back(T v) { Node* x = new Node{std::move(v), tail, nullptr}; (tail ? tail->next : head) = x; tail = x; ++n; }
    void push_front(T v) { Node* x = new Node{std::move(v), nullptr, head}; (head ? head->prev : tail) = x; head = x; ++n; }
    iterator erase(iterator it) { Node* p = it.p; (p->prev ? p->prev->next : head) = p->next; (p->next ? p->next->prev : tail) = p->prev; iterator r(p->next); delete p; --n; return r; }
    void clear() { while (head) { Node* t = head->next; delete head; head = t; } tail = nullptr; n = 0; } std::size_t size() const { return n; } iterator begin() const { return iterator(head); } iterator end() const { return iterator(); }
};
template <typename T> class Vec {
    T* d = nullptr; std::size_t n = 0, cap = 0;
    void grow(std::size_t c) { T* m = static_cast<T*>(::operator new(c * sizeof(T))); for (std::size_t i = 0; i < n; ++i) { new (m + i) T(std::move(d[i])); d[i].~T(); } ::operator delete(d); d = m; cap = c; }
public:
    Vec() = default; Vec(const Vec&) = delete; Vec& operator=(const Vec&) = delete; ~Vec() { for (std::size_t i = n; i > 0; --i) d[i - 1].~T(); ::operator delete(d); }
    template <class... A> T& emplace_back(A&&... a) { if (n == cap) grow(cap ? cap * 2 : 2); return *new (d + n++) T(std::forward<A>(a)...); }
    T& operator[](std::size_t i) { return d[i]; } std::size_t size() const { return n; } std::size_t capacity() const { return cap; } T* begin() { return d; } T* end() { return d + n; }
};
struct Tree { int key; Tree *l = nullptr, *r = nullptr; explicit Tree(int k) : key(k) {} ~Tree() { delete l; delete r; } void add(int k) { Tree*& c = k < key ? l : r; if (c) c->add(k); else c = new Tree(k); } int height() const { return 1 + std::max(l ? l->height() : 0, r ? r->height() : 0); } template <class F> void walk(F f) const { if (l) l->walk(f); f(key); if (r) r->walk(f); } };
struct A { A() { std::cout << "A "; } ~A() { std::cout << "~A "; } }; struct B { B() { std::cout << "B "; } ~B() { std::cout << "~B "; } };
struct C : A { B b; C() { std::cout << "C "; } ~C() { std::cout << "~C "; } }; struct Thrower { A a; Thrower() { std::cout << "T "; throw std::runtime_error("no T"); } ~Thrower() { std::cout << "never "; } };
Buffer make(const char* s) { Buffer b(s); return b; } void take(Buffer b) { std::cout << "[" << b.c_str() << "] "; }
int main() {
    { Buffer a("one"), b = a; b[0] = 'O'; a = b; Buffer c = std::move(a); a = make("two"); take(c); take(std::move(c)); take(Buffer("tmp")); std::cout << Buffer::count() << '\n'; try { a[9] = 'x'; } catch (const std::out_of_range& e) { std::cout << e.what() << '\n'; } } std::cout << Buffer::count() << '\n';
    List<std::string> l{"b", "c"}; l.push_front("a"); auto m = l; m.push_back("d"); m.erase(std::next(m.begin())); l = m; for (auto& s : l) std::cout << s; for (auto it = l.begin(); it != l.end(); it++) std::cout << it->size(); std::cout << l.size() << std::distance(m.begin(), m.end()) << *std::find(l.begin(), l.end(), "c") << '\n';
    { Vec<Buffer> v; v.emplace_back("p"); v.emplace_back("q"); v.emplace_back("r"); std::cout << v.size() << v.capacity() << v[2].c_str() << '\n'; for (auto& b : v) std::cout << b.c_str(); std::cout << '\n'; } std::cout << '\n';
    Tree t(50); for (int k : {30, 70, 20, 40, 60, 80, 10}) t.add(k); t.walk([](int k) { std::cout << k << ' '; }); std::cout << t.height() << '\n';
    { C c; std::cout << "| "; } std::cout << '\n'; try { Thrower x; } catch (const std::exception& e) { std::cout << e.what() << '\n'; } A* arr = new A[2]; delete[] arr; std::cout << '\n'; Buffer* pb = new Buffer("heap"); delete pb; std::cout << Buffer::count() << '\n';
    static Buffer s("static"); Buffer last("last"); std::cout << '\n';
}
