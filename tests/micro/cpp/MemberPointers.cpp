// Pointers to members and to member functions
#include <iostream>
struct A { int a = 1; int f() { return 10; } virtual int g() { return 11; } };
struct B : A { int a = 2; int f() { return 20; } int g() override { return 21; } };
int main() {
    B b;
    int A::*pa = &A::a; int B::*pb = &B::a; int B::*pc = pa;
    int (A::*fa)() = &A::f; int (B::*fb)() = &B::f; int (A::*ga)() = &A::g;
    std::cout << b.*pa << b.*pb << b.*pc << ' ' << (b.*fa)() << (b.*fb)() << (b.*ga)() << ' ' << (pa == &A::a) << (pa == nullptr) << '\n';
    B* p = &b;
    std::cout << p->*pa << (p->*fa)() << '\n';
}
