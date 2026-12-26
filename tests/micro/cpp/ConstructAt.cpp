// construct_at, destroy_at and allocators
#include <iostream>
#include <memory>
#include <string>
struct N { std::string n; N(std::string s) : n(s) { std::cout << "+" << n << ' '; } ~N() { std::cout << "-" << n << ' '; } };
int main() {
    std::allocator<N> al; N* d = al.allocate(2); std::construct_at(d, "a"); std::construct_at(d + 1, "b");
    std::destroy(d, d + 2); std::cout << '|'; std::construct_at(d, "c"); std::destroy_at(d); std::cout << '|'; std::construct_at(d, "e"); std::destroy_n(d, 1); std::cout << '\n';
    N* m = al.allocate(2); N k("k"); std::uninitialized_copy(&k, &k + 1, m); std::cout << m->n; std::destroy(m, m + 1);
}
