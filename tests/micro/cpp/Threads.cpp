// Threads, mutexes, conditions, futures, atomics
#include <iostream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <future>
#include <vector>
#include <queue>
#include <chrono>
#include <numeric>
using namespace std;
mutex mu; int shared_n = 0; atomic<int> at{0};
void work(int n) { for (int i = 0; i < n; i++) { lock_guard<mutex> l(mu); shared_n++; at++; } }
template <class T> class Chan { queue<T> q; mutex m; condition_variable cv; bool done = false; public: void put(T x) { { lock_guard l(m); q.push(move(x)); } cv.notify_one(); } bool get(T &x) { unique_lock l(m); cv.wait(l, [&] { return !q.empty() || done; }); if (q.empty()) return false; x = move(q.front()); q.pop(); return true; } void close() { { lock_guard l(m); done = true; } cv.notify_all(); } };
int main() {
    vector<thread> ts; for (int i = 0; i < 4; i++) ts.emplace_back(work, 100); for (auto &t : ts) t.join(); cout << shared_n << at << '\n';
    auto f = async(launch::async, [](int x) { return x * x; }, 12); cout << f.get() << '\n'; promise<string> p; auto fu = p.get_future(); thread t([&p] { this_thread::sleep_for(chrono::milliseconds(5)); p.set_value("done"); }); cout << fu.get() << '\n'; t.join();
    Chan<int> c; long sum = 0; thread prod([&] { for (int i = 1; i <= 50; i++) c.put(i); c.close(); }); thread cons([&] { int x; while (c.get(x)) sum += x; }); prod.join(); cons.join(); cout << sum << '\n';
    auto ex = async([]() -> int { throw runtime_error("in thread"); }); try { ex.get(); } catch (const exception &e) { cout << e.what() << '\n'; } packaged_task<int(int, int)> pt([](int a, int b) { return a + b; }); auto pf = pt.get_future(); pt(3, 4); cout << pf.get() << '\n';
    once_flag of; for (int i = 0; i < 3; i++) call_once(of, [] { cout << "once\n"; }); { jthread j([](stop_token st) { while (!st.stop_requested()) this_thread::yield(); }); } cout << "stopped\n"; int ex2 = 5; if (at.compare_exchange_strong(ex2, 1)) cout << "?"; else cout << ex2 << '\n'; cout << at.fetch_add(5) << at.load() << '\n';
    vector<future<int>> v; for (int i = 0; i < 5; i++) v.push_back(async([i] { return i * 10; })); int tot = 0; for (auto &x : v) tot += x.get(); cout << tot << '\n'; mutex a, b; { scoped_lock l(a, b); } unique_lock<mutex> ul(a, defer_lock); cout << ul.owns_lock() << ul.try_lock() << '\n';
}
