// Simulations: priority queue of events, state machine, random numbers with a fixed seed, elevator, dijkstra, knapsack
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <sstream>
#include <stack>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
enum class State : std::uint8_t { Idle, Moving, Open }; constexpr std::string_view name(State s) { switch (s) { case State::Idle: return "idle"; case State::Moving: return "moving"; case State::Open: return "open"; } return "?"; }
std::ostream& operator<<(std::ostream& os, State s) { return os << name(s); }
struct Event { int time; std::string what; std::function<void()> run; bool operator>(const Event& o) const { return std::tie(time, what) > std::tie(o.time, o.what); } };
class Simulator { std::priority_queue<Event, std::vector<Event>, std::greater<>> q; int now_ = 0; public: void at(int dt, std::string w, std::function<void()> f) { q.push({now_ + dt, std::move(w), std::move(f)}); } int now() const { return now_; } void run() { while (!q.empty()) { Event e = q.top(); q.pop(); now_ = e.time; std::cout << std::setw(3) << now_ << ' ' << e.what << '\n'; if (e.run) e.run(); } } };
class Elevator { Simulator& sim; int floor = 0; State st = State::Idle; std::set<int> calls; void step() { if (calls.empty()) { st = State::Idle; return; } int to = *calls.begin(); if (to == floor) { calls.erase(calls.begin()); st = State::Open; sim.at(2, "doors close", [this] { step(); }); } else { st = State::Moving; floor += to > floor ? 1 : -1; sim.at(1, "floor " + std::to_string(floor), [this] { step(); }); } }
public: explicit Elevator(Simulator& s) : sim(s) {} void call(int f) { calls.insert(f); if (st == State::Idle) step(); } State state() const { return st; } };
struct Edge { int to, w; }; using Graph = std::vector<std::vector<Edge>>;
std::pair<std::vector<int>, std::vector<int>> dijkstra(const Graph& g, int s) { std::vector<int> d(g.size(), INT_MAX), from(g.size(), -1); using P = std::pair<int, int>; std::priority_queue<P, std::vector<P>, std::greater<P>> q; d[s] = 0; q.emplace(0, s); while (!q.empty()) { auto [c, u] = q.top(); q.pop(); if (c > d[u]) continue; for (auto [v, w] : g[u]) if (c + w < d[v]) { d[v] = c + w; from[v] = u; q.emplace(d[v], v); } } return {d, from}; }
int knapsack(const std::vector<std::pair<int, int>>& it, int cap) { std::vector<std::vector<int>> dp(it.size() + 1, std::vector<int>(cap + 1)); for (std::size_t i = 1; i <= it.size(); ++i) for (int c = 0; c <= cap; ++c) { dp[i][c] = dp[i - 1][c]; if (auto [w, v] = it[i - 1]; w <= c) dp[i][c] = std::max(dp[i][c], dp[i - 1][c - w] + v); } return dp.back()[cap]; }
std::optional<double> rpn(const std::string& s) { std::stack<double> st; std::istringstream is(s); std::string t; static const std::map<std::string, std::function<double(double, double)>> ops{{"+", std::plus<>{}}, {"-", std::minus<>{}}, {"*", std::multiplies<>{}}, {"/", [](double a, double b) { return a / b; }}}; while (is >> t) { if (auto it = ops.find(t); it != ops.end()) { if (st.size() < 2) return std::nullopt; double b = st.top(); st.pop(); double a = st.top(); st.pop(); st.push(it->second(a, b)); } else try { st.push(std::stod(t)); } catch (const std::invalid_argument&) { return {}; } } return st.size() == 1 ? std::optional(st.top()) : std::nullopt; }
template <std::size_t N> bool queens(std::array<int, N>& q, std::size_t row, int& count) { if (row == N) return ++count, false; for (int c = 0; c < (int)N; ++c) { bool ok = true; for (std::size_t r = 0; r < row && ok; ++r) ok = q[r] != c && std::abs(q[r] - c) != (int)(row - r); if (ok) { q[row] = c; queens(q, row + 1, count); } } return false; }
int main() {
    Simulator sim; Elevator el(sim); sim.at(0, "call 2", [&] { el.call(2); }); sim.at(3, "call 1", [&] { el.call(1); std::cout << "    " << el.state() << '\n'; }); sim.run(); std::cout << el.state() << ' ' << sim.now() << '\n';
    Graph g(6); auto link = [&g](int a, int b, int w) { g[a].push_back({b, w}); g[b].push_back({a, w}); }; link(0, 1, 7); link(0, 2, 9); link(0, 5, 14); link(1, 2, 10); link(1, 3, 15); link(2, 3, 11); link(2, 5, 2); link(3, 4, 6); link(4, 5, 9); auto [dist, from] = dijkstra(g, 0); for (int d : dist) std::cout << d << ' '; std::vector<int> path; for (int v = 4; v >= 0; v = from[v]) path.push_back(v); std::reverse(path.begin(), path.end()); for (std::size_t i = 0; i < path.size(); ++i) std::cout << (i ? "-" : "") << path[i]; std::cout << '\n';
    std::cout << knapsack({{1, 1}, {3, 4}, {4, 5}, {5, 7}}, 7) << ' ' << rpn("3 4 + 2 *").value_or(-1) << ' ' << rpn("1 +").has_value() << rpn("a b").has_value() << '\n'; std::array<int, 6> q{}; int n = 0; queens(q, 0, n); std::cout << n << " ways\n";
    std::mt19937 rng(42); std::cout << rng() << ' ' << rng() << '\n'; std::uniform_int_distribution<int> die(1, 6); std::map<int, int> hist; for (int i = 0; i < 600; ++i) ++hist[die(rng)]; int total = 0; for (auto [k, v] : hist) total += v; std::cout << hist.size() << ' ' << total << '\n'; std::vector<int> v(10); std::iota(v.begin(), v.end(), 0); std::shuffle(v.begin(), v.end(), rng); std::cout << std::accumulate(v.begin(), v.end(), 0) << ' ' << std::is_permutation(v.begin(), v.end(), std::array{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}.begin()) << '\n';
    std::unordered_map<std::string, State> m{{"a", State::Open}}; m["b"]; std::cout << m.at("a") << m["b"] << static_cast<int>(m["a"]) << ' ' << m.size() << m.contains("z") << '\n'; auto t0 = std::chrono::steady_clock::now(); auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0); std::cout << (dt.count() < 1000) << '\n';
}
