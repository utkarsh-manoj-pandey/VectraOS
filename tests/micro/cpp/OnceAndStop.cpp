// call_once, jthread, stop tokens, compare_exchange
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <vector>
#include <future>
using namespace std;
atomic<int> at{400};
int main() {
    once_flag of; for (int i = 0; i < 3; i++) call_once(of, [] { cerr << "once\n"; });
    { jthread j([](stop_token st) { while (!st.stop_requested()) this_thread::yield(); }); cerr << "made\n"; } cerr << "stopped\n"; int ex2 = 5; if (at.compare_exchange_strong(ex2, 1)) cerr << "?"; else cerr << ex2 << '\n'; cerr << at.fetch_add(5) << at.load() << '\n';
    vector<future<int>> v; for (int i = 0; i < 5; i++) v.push_back(async([i] { return i * 10; })); int tot = 0; for (auto &x : v) tot += x.get(); cerr << tot << '\n'; mutex a, b; { scoped_lock l(a, b); } unique_lock<mutex> ul(a, defer_lock); cerr << ul.owns_lock() << ul.try_lock() << '\n';
}
