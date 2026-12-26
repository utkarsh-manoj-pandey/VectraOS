// where the parts of objects lie in memory
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <array>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

struct Empty {};
struct Mixed { char a; int b; char c; double d; short e; };
struct Bits { unsigned a : 3, b : 5; unsigned c : 25; char d; unsigned : 0; unsigned e : 1; };
struct Wide { uint64_t all : 64; uint64_t some : 40, rest : 24; };
class Shape { public: virtual ~Shape() = default; virtual double area() const { return 0; } protected: int id = 0; };
class Circle : public Shape { int r = 1; };
class Square : public Shape { double s = 1; char tag = 'q'; };
struct Plain { int x; char c; };
struct Below : Plain { char d; };
class Closed { int x; char c; };
struct Under : Closed { char d; };
struct Animal { int age; };
struct Swims : virtual Animal { int depth; };
struct Flies : virtual Animal { int height; };
struct Duck : Swims, Flies { int weight; };
struct Face { virtual void f() = 0; virtual ~Face() = default; };
struct Other { virtual void g() = 0; virtual ~Other() = default; };
struct Both : Face, Other { void f() override {} void g() override {} int n; };
struct EmptyBase : Empty { int x; };
struct alignas(16) Vec4 { float x, y, z, w; };
struct Holder { char c; Vec4 v; };
struct Nested { struct { int a; char b; } in; char c; std::array<short, 3> list; };
#pragma pack(push, 1)
struct Header { char magic[2]; uint32_t size; uint16_t kind; uint64_t where; };
#pragma pack(pop)
struct __attribute__((packed)) Tight { char a; int b; };
struct After { char a; int b; };
union Num { int i; double d; char text[12]; };
enum class Small : uint8_t { a, b };
struct WithEnum { Small s; Small t; int n; };
template <class T, int N> struct Buf { T data[N]; int used; };

template <class T> void show(const char* name) { std::cout << name << ' ' << sizeof(T) << ' ' << alignof(T) << '\n'; }

int main() {
    show<Empty>("Empty"), show<Mixed>("Mixed"), show<Bits>("Bits"), show<Wide>("Wide");
    show<Shape>("Shape"), show<Circle>("Circle"), show<Square>("Square");
    show<Below>("Below"), show<Under>("Under");
    show<Swims>("Swims"), show<Duck>("Duck"), show<Face>("Face"), show<Both>("Both"), show<EmptyBase>("EmptyBase");
    show<Vec4>("Vec4"), show<Holder>("Holder"), show<Nested>("Nested"), show<Header>("Header"), show<Tight>("Tight"), show<After>("After");
    show<Num>("Num"), show<WithEnum>("WithEnum"), show<Buf<char, 5>>("Buf5"), show<Buf<double, 3>>("Buf3");
    std::cout << offsetof(Mixed, b) << ' ' << offsetof(Mixed, d) << ' ' << offsetof(Mixed, e) << ' ' << offsetof(Header, size) << ' ' << offsetof(Header, where) << '\n';

    Header h{{'V', 'X'}, 0x11223344, 7, 0x0102030405060708};
    unsigned char raw[sizeof(Header)];
    std::memcpy(raw, &h, sizeof h);
    for (unsigned char b : raw) std::cout << std::hex << int(b) << ' ';
    std::cout << std::dec << '\n';
    Header back;
    std::memcpy(&back, raw, sizeof back);
    std::cout << back.magic[1] << ' ' << (back.size == h.size) << ' ' << back.kind << ' ' << (back.where == h.where) << '\n';

    std::stringstream file;
    Mixed list[3] = {{'a', 1, 'b', 1.5, 2}, {'c', 3, 'd', 2.5, 4}, {'e', 5, 'f', 3.5, 6}};
    file.write(reinterpret_cast<const char*>(list), sizeof list);
    std::cout << file.str().size() << '\n';
    file.seekg(sizeof(Mixed));
    Mixed one;
    file.read(reinterpret_cast<char*>(&one), sizeof one);
    std::cout << one.a << one.b << one.c << one.d << one.e << ' ' << file.gcount() << '\n';

    struct Node { int v; Node* next; const char* name; };
    Node a{1, nullptr, "first"}, b{2, &a, "second"}, c;
    std::memcpy(&c, &b, sizeof c);
    std::cout << c.v << ' ' << c.next->v << ' ' << c.name << '\n';
    std::memset(&c, 0, sizeof c);
    std::cout << c.v << ' ' << (c.next == nullptr) << ' ' << (c.name == nullptr) << '\n';
    Node nodes[3] = {a, b, a};
    std::memmove(nodes + 1, nodes, 2 * sizeof(Node));
    std::cout << nodes[0].v << nodes[1].v << nodes[2].v << ' ' << nodes[2].name << '\n';
    std::memset(nodes, 0, sizeof nodes);
    std::cout << nodes[1].v << (nodes[2].name == nullptr) << '\n';

    Bits bits{5, 17, 100000, 'z', 1};
    Bits copy;
    std::memcpy(&copy, &bits, sizeof bits);
    std::cout << copy.a << ' ' << copy.b << ' ' << copy.c << ' ' << copy.d << ' ' << copy.e << '\n';
    int numbers[4] = {1, -1, 256, 7};
    auto* bytes = reinterpret_cast<unsigned char*>(numbers);
    std::cout << int(bytes[0]) << ' ' << int(bytes[4]) << ' ' << int(bytes[9]) << ' ' << std::memcmp(numbers, numbers + 1, 4) / 1000 << '\n';
    std::vector<float> f(3), g{1.5f, 2.5f, 3.5f};
    std::memcpy(f.data(), g.data(), f.size() * sizeof(float));
    std::cout << f[0] + f[2] << '\n';
}
