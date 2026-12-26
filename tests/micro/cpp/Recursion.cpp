// Two functions that call themselves many times
#include <iostream>
int gcd(int a, int b) { return b ? gcd(b, a % b) : a; }
int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
int main() { long s = 0; for (int i = 1; i < 60000; i++) s += gcd(i, 360360); std::cout << s << ' ' << fib(24) << std::endl; }
