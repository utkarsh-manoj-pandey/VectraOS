// Own containers with raw pointers: linked list, binary search tree, hash table, heap, smart pointer
#include <cassert>
#include <cstddef>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
template <typename T> class List {
    struct Node { T v; Node* next; };
    Node* head = nullptr; Node** tail = &head; std::size_t n = 0;
public:
    List() = default;
    List(std::initializer_list<T> l) { for (const T& x : l) push(x); }
    List(const List& o) { for (Node* p = o.head; p; p = p->next) push(p->v); }
    List(List&& o) noexcept { swap(o); }
    List& operator=(List o) { swap(o); return *this; }
    ~List() { while (head) { Node* p = head; head = p->next; delete p; } }
    void swap(List& o) noexcept { std::swap(head, o.head); std::swap(tail, o.tail); std::swap(n, o.n); if (!head) tail = &head; if (!o.head) o.tail = &o.head; }
    void push(T x) { *tail = new Node{std::move(x), nullptr}; tail = &(*tail)->next; ++n; }
    void reverse() { Node *p = nullptr, *c = head; tail = head ? &head->next : &head; while (c) { Node* t = c->next; c->next = p; p = c; c = t; } head = p; }
    std::size_t size() const { return n; }
    class iterator { Node* p; public: explicit iterator(Node* p) : p(p) {} T& operator*() const { return p->v; } T* operator->() const { return &p->v; } iterator& operator++() { p = p->next; return *this; } iterator operator++(int) { auto t = *this; ++*this; return t; } bool operator==(const iterator&) const = default; };
    iterator begin() const { return iterator(head); } iterator end() const { return iterator(nullptr); }
};
template <typename K, typename V> class Tree {
    struct Node { K k; V v; Node *l = nullptr, *r = nullptr; Node(K k, V v) : k(k), v(v) {} };
    Node* root = nullptr;
    static void drop(Node* p) { if (p) { drop(p->l); drop(p->r); delete p; } }
    static int height(const Node* p) { return p ? 1 + std::max(height(p->l), height(p->r)) : 0; }
    template <typename F> static void walk(const Node* p, F& f) { if (!p) return; walk(p->l, f); f(p->k, p->v); walk(p->r, f); }
    static Node* erase(Node* p, const K& k) {
        if (!p) return p;
        if (k < p->k) p->l = erase(p->l, k);
        else if (p->k < k) p->r = erase(p->r, k);
        else if (!p->l || !p->r) { Node* c = p->l ? p->l : p->r; delete p; return c; }
        else { Node* m = p->r; while (m->l) m = m->l; p->k = m->k; p->v = m->v; p->r = erase(p->r, m->k); }
        return p;
    }
public:
    Tree() = default; Tree(const Tree&) = delete; ~Tree() { drop(root); }
    V& operator[](const K& k) { Node** p = &root; while (*p) { if (k < (*p)->k) p = &(*p)->l; else if ((*p)->k < k) p = &(*p)->r; else return (*p)->v; } *p = new Node(k, V()); return (*p)->v; }
    const V* find(const K& k) const { for (const Node* p = root; p;) { if (k < p->k) p = p->l; else if (p->k < k) p = p->r; else return &p->v; } return nullptr; }
    void erase(const K& k) { root = erase(root, k); }
    int height() const { return height(root); }
    template <typename F> void each(F f) const { walk(root, f); }
};
class Table {
    static constexpr int B = 8;
    struct Item { std::string k; int v; Item* next; } *b[B] = {};
    static unsigned hash(const std::string& s) { unsigned h = 5381; for (unsigned char c : s) h = h * 33 ^ c; return h; }
public:
    ~Table() { for (auto*& p : b) while (p) { auto* n = p->next; delete p; p = n; } }
    int& at(const std::string& k) { auto& h = b[hash(k) % B]; for (Item* p = h; p; p = p->next) if (p->k == k) return p->v; h = new Item{k, 0, h}; return h->v; }
    int longest() const { int m = 0; for (auto* p : b) { int n = 0; for (; p; p = p->next) n++; if (n > m) m = n; } return m; }
};
template <typename T> class Ptr {
    T* p; int* c;
public:
    explicit Ptr(T* p = nullptr) : p(p), c(new int(1)) {} Ptr(const Ptr& o) : p(o.p), c(o.c) { ++*c; }
    Ptr& operator=(const Ptr& o) { if (this != &o) { this->~Ptr(); p = o.p; c = o.c; ++*c; } return *this; }
    ~Ptr() { if (--*c == 0) { delete p; delete c; } }
    T& operator*() const { return *p; } T* operator->() const { return p; } int count() const { return *c; } explicit operator bool() const { return p; }
};
struct Noisy { int id; Noisy(int i) : id(i) { std::cout << "+" << id << ' '; } ~Noisy() { std::cout << "-" << id << ' '; } };
void heapify(int* a, int n, int i) { for (;;) { int m = i, l = 2 * i + 1; if (l < n && a[l] > a[m]) m = l; if (l + 1 < n && a[l + 1] > a[m]) m = l + 1; if (m == i) return; std::swap(a[i], a[m]); i = m; } }
void heap_sort(int* a, int n) { for (int i = n / 2; i--;) heapify(a, n, i); while (n > 1) { std::swap(a[0], a[--n]); heapify(a, n, 0); } }
int main() {
    List<std::string> a{"one", "two", "three"}, b = a, c;
    b.push("four"); b.reverse(); b.push("zero"); c = std::move(a);
    for (auto& s : b) std::cout << s << ' ';
    std::cout << a.size() << b.size() << c.size() << ' ' << c.begin()->length() << '\n';
    Tree<int, std::string> t;
    for (int k : {50, 30, 70, 20, 40, 60, 80, 35}) t[k] = "n" + std::to_string(k);
    t.erase(30); t.erase(50); t.erase(99);
    t.each([](int k, const std::string& v) { std::cout << k << '=' << v << ' '; });
    std::cout << t.height() << ' ' << (t.find(35) ? *t.find(35) : "none") << ' ' << (t.find(30) ? "found" : "gone") << '\n';
    Table h; for (const char* w : {"a", "b", "c", "a", "d", "a", "e", "b"}) h.at(w)++;
    std::cout << h.at("a") << h.at("b") << h.at("z") << ' ' << (h.longest() < 5) << '\n';
    { Ptr<Noisy> p(new Noisy(1)), q = p; { Ptr<Noisy> r(new Noisy(2)); r = q; std::cout << p.count() << r->id << ' '; } std::cout << p.count() << (*q).id << (q ? "y" : "n") << ' '; }
    std::cout << '\n';
    int x[] = {5, 2, 9, 1, 5, 6, -3, 8}; const int n = sizeof x / sizeof *x;
    heap_sort(x, n); for (int* p = x; p != x + n; ++p) std::cout << *p << (p + 1 < x + n ? "," : "\n");
    int** m = new int*[3]; for (int i = 0; i < 3; ++i) { m[i] = new int[3]{}; for (int j = 0; j < 3; ++j) m[i][j] = i * j; }
    std::cout << m[2][2] + *(*(m + 1) + 2) << ' '; for (int i = 0; i < 3; ++i) delete[] m[i]; delete[] m;
    char s[] = "pointer"; for (char *p = s, *e = s + sizeof s - 2; p < e; ++p, --e) { char k = *p; *p = *e; *e = k; } std::cout << s << ' ' << (void*)nullptr << ' ' << &x[3] - x << '\n';
    int v = 5; int& ref = v; const int* cp = &v; int* const pc = &v; ref++; *pc += 2; std::cout << v << *cp << ' ' << (cp == pc) << '\n';
    assert(v == 8);
}
