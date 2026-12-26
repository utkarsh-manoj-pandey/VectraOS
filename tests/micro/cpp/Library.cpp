// Containers and algorithms of the standard library
#include <iostream>
#include <vector>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <queue>
#include <stack>
#include <deque>
#include <list>
#include <algorithm>
#include <numeric>
#include <functional>
#include <string>
#include <array>
#include <sstream>
using namespace std;
template <typename C> void show(const string &t, const C &c) { cout << t << ':'; for (const auto &x : c) cout << ' ' << x; cout << '\n'; }
struct P { string n; int a; };
int main() {
    vector<int> v{5, 2, 8, 1, 9, 3};
    sort(v.begin(), v.end()); show("sorted", v);
    sort(v.begin(), v.end(), greater<int>()); show("desc", v);
    sort(v.rbegin(), v.rend()); show("rsort", v);
    reverse(v.begin(), v.end()); show("rev", v);
    v.insert(v.begin() + 2, 77); v.erase(v.begin()); show("ins", v);
    v.erase(remove_if(v.begin(), v.end(), [](int x) { return x % 2 == 0; }), v.end()); show("odd", v);
    cout << accumulate(v.begin(), v.end(), 0) << ' ' << *max_element(v.begin(), v.end()) << ' ' << count(v.begin(), v.end(), 77) << ' ' << (find(v.begin(), v.end(), 5) - v.begin()) << '\n';
    vector<vector<int>> g(3, vector<int>(4, 1)); g[1][2] = 9;
    for (auto &r : g) show("row", r);
    map<string, int> m; m["one"] = 1; m["two"] = 2; m["three"] = 3; m["one"] += 10;
    for (auto &[k, x] : m) cout << k << '=' << x << ' ';
    cout << m.size() << m.count("four") << (m.find("two") != m.end()) << '\n';
    for (auto it = m.begin(); it != m.end(); ++it) cout << it->first << it->second << ' ';
    cout << '\n';
    set<int> s{3, 1, 2, 3, 1}; s.insert(10); show("set", s);
    cout << *s.lower_bound(3) << ' ' << *s.upper_bound(3) << ' ' << s.count(7) << ' ' << *s.rbegin() << '\n';
    unordered_map<string, int> um; string text = "a b a c b a", w; istringstream is(text);
    while (is >> w) um[w]++;
    vector<pair<string, int>> pv(um.begin(), um.end());
    sort(pv.begin(), pv.end(), [](auto &x, auto &y) { return x.second > y.second; });
    for (auto &p : pv) cout << p.first << p.second << ' ';
    cout << '\n';
    priority_queue<int> pq; for (int x : {3, 1, 4, 1, 5}) pq.push(x);
    while (!pq.empty()) { cout << pq.top() << ' '; pq.pop(); } cout << '\n';
    priority_queue<pair<int, string>, vector<pair<int, string>>, greater<>> mq; mq.push({2, "b"}); mq.push({1, "a"}); cout << mq.top().second << '\n';
    queue<int> q; q.push(1); q.push(2); cout << q.front() << q.back() << q.size() << '\n';
    stack<char> st; for (char c : string("abc")) st.push(c); while (!st.empty()) { cout << st.top(); st.pop(); } cout << '\n';
    deque<int> d{1, 2}; d.push_front(0); d.push_back(3); show("deque", d);
    list<int> l{4, 2, 6}; l.sort(); l.push_front(1); show("list", l);
    array<int, 3> a{1, 2, 3}; cout << a.size() << a[1] << a.back() << '\n';
    vector<P> ps{{"Bob", 30}, {"Ann", 25}, {"Cid", 30}};
    stable_sort(ps.begin(), ps.end(), [](const P &x, const P &y) { return x.a < y.a; });
    for (auto &p : ps) cout << p.n << p.a << ' ';
    cout << '\n';
    vector<int> sq(5); iota(sq.begin(), sq.end(), 1); transform(sq.begin(), sq.end(), sq.begin(), [](int x) { return x * x; }); show("sq", sq);
    cout << binary_search(sq.begin(), sq.end(), 16) << (lower_bound(sq.begin(), sq.end(), 10) - sq.begin()) << all_of(sq.begin(), sq.end(), [](int x) { return x > 0; }) << '\n';
    function<int(int)> fib = [&](int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }; cout << fib(15) << '\n';
    string str = "hello world"; transform(str.begin(), str.end(), str.begin(), ::toupper); cout << str << '\n';
    vector<string> parts; stringstream ss("a,b,,c"); string item; while (getline(ss, item, ',')) parts.push_back(item); cout << parts.size() << '\n';
    tuple<int, string, double> t{1, "x", 2.5}; auto [i, j, k] = t; cout << get<1>(t) << i << j << k << '\n';
    vector<int> perm{1, 2, 3}; do { for (int x : perm) cout << x; cout << ' '; } while (next_permutation(perm.begin(), perm.end())); cout << '\n';
    multiset<int> ms{1, 1, 2}; ms.erase(ms.find(1)); cout << ms.size() << '\n';
    vector<bool> bits(5); bits[2] = true; show("bits", bits);
    v.assign({1, 1, 2, 2, 3}); v.erase(unique(v.begin(), v.end()), v.end()); show("uniq", v);
    cout << v.front() << v.back() << v.at(1) << v.capacity() << v.empty() << '\n';
    try { v.at(10); } catch (const out_of_range &e) { cout << e.what() << '\n'; }
}
