// Graph algorithms: BFS, DFS, Dijkstra, Kruskal, topological order, Floyd-Warshall
#include <climits>
#include <cstdio>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <queue>
#include <set>
#include <stack>
#include <tuple>
#include <unordered_map>
#include <vector>
using namespace std;
using ll = long long;
struct Edge { int to; int w; };
class Graph {
    int n;
    vector<vector<Edge>> adj;
public:
    explicit Graph(int n) : n(n), adj(n) {}
    void add(int a, int b, int w = 1, bool both = true) { adj[a].push_back({b, w}); if (both) adj[b].push_back({a, w}); }
    vector<int> bfs(int s) const {
        vector<int> d(n, -1);
        queue<int> q;
        d[s] = 0; q.push(s);
        while (!q.empty()) {
            int u = q.front(); q.pop();
            for (auto [v, w] : adj[u]) if (d[v] < 0) { d[v] = d[u] + 1; q.push(v); }
        }
        return d;
    }
    pair<vector<ll>, vector<int>> dijkstra(int s) const {
        vector<ll> d(n, LLONG_MAX);
        vector<int> p(n, -1);
        priority_queue<pair<ll, int>, vector<pair<ll, int>>, greater<>> q;
        d[s] = 0; q.emplace(0, s);
        while (!q.empty()) {
            auto [du, u] = q.top(); q.pop();
            if (du != d[u]) continue;
            for (const Edge& e : adj[u])
                if (du + e.w < d[e.to]) { d[e.to] = du + e.w; p[e.to] = u; q.emplace(d[e.to], e.to); }
        }
        return {d, p};
    }
    vector<int> dfs_order(int s) const {
        vector<bool> seen(n);
        vector<int> out;
        function<void(int)> go = [&](int u) { seen[u] = true; out.push_back(u); for (auto& e : adj[u]) if (!seen[e.to]) go(e.to); };
        go(s);
        return out;
    }
    optional<vector<int>> topo() const {
        vector<int> in(n), out;
        for (auto& l : adj) for (auto& e : l) in[e.to]++;
        set<int> ready;
        for (int i = 0; i < n; i++) if (!in[i]) ready.insert(i);
        while (!ready.empty()) {
            int u = *ready.begin();
            ready.erase(ready.begin());
            out.push_back(u);
            for (auto& e : adj[u]) if (--in[e.to] == 0) ready.insert(e.to);
        }
        if ((int)out.size() != n) return nullopt;
        return out;
    }
};
struct DSU {
    vector<int> p, sz;
    DSU(int n) : p(n), sz(n, 1) { for (int i = 0; i < n; i++) p[i] = i; }
    int find(int x) { return p[x] == x ? x : p[x] = find(p[x]); }
    bool unite(int a, int b) { a = find(a), b = find(b); if (a == b) return false; if (sz[a] < sz[b]) swap(a, b); p[b] = a; sz[a] += sz[b]; return true; }
};
template <typename T> void show(const char* what, const vector<T>& v) { cout << what << ":"; for (const auto& x : v) cout << ' ' << x; cout << '\n'; }
int main() {
    Graph g(7);
    vector<tuple<int, int, int>> es{{0, 1, 7}, {0, 3, 5}, {1, 2, 8}, {1, 3, 9}, {1, 4, 7}, {2, 4, 5}, {3, 4, 15}, {3, 5, 6}, {4, 5, 8}, {4, 6, 9}, {5, 6, 11}};
    for (auto [a, b, w] : es) g.add(a, b, w);
    show("bfs", g.bfs(0));
    show("dfs", g.dfs_order(0));
    auto [d, p] = g.dijkstra(0);
    show("dist", d);
    stack<int> path;
    for (int v = 6; v != -1; v = p[v]) path.push(v);
    cout << "path:";
    while (!path.empty()) { cout << (path.size() == p.size() ? "" : " ") << path.top(); path.pop(); }
    cout << endl;
    sort(es.begin(), es.end(), [](const auto& a, const auto& b) { return get<2>(a) < get<2>(b); });
    DSU dsu(7);
    int total = 0;
    for (const auto& [a, b, w] : es) if (dsu.unite(a, b)) { total += w; printf("  %d-%d %d\n", a, b, w); }
    printf("mst %d, set size %d\n", total, dsu.sz[dsu.find(0)]);
    Graph dag(6);
    for (auto [a, b] : initializer_list<pair<int, int>>{{5, 2}, {5, 0}, {4, 0}, {4, 1}, {2, 3}, {3, 1}}) dag.add(a, b, 1, false);
    if (auto t = dag.topo()) show("topo", *t);
    dag.add(1, 5, 1, false);
    cout << "cycle: " << boolalpha << !dag.topo().has_value() << '\n';
    const int INF = numeric_limits<int>::max() / 2, N = 4;
    int m[N][N] = {{0, 5, INF, 10}, {INF, 0, 3, INF}, {INF, INF, 0, 1}, {INF, INF, INF, 0}};
    for (int k = 0; k < N; k++) for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) m[i][j] = min(m[i][j], m[i][k] + m[k][j]);
    for (auto& row : m) { for (int x : row) if (x == INF) printf("%5s", "inf"); else printf("%5d", x); puts(""); }
    unordered_map<string, vector<string>> friends;
    friends["ann"] = {"bob", "cid"}; friends["bob"].push_back("dan");
    cout << friends.size() << friends["ann"].size() << friends.count("zoe") << friends.contains("bob") << '\n';
}
