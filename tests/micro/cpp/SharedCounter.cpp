// Threads that count together
#include <iostream>
#include <thread>
#include <mutex>
#include <atomic>
#include <vector>
#include <future>
using namespace std;
mutex mu; int shared_n = 0; atomic<int> at{0};
void work(int n) { for (int i = 0; i < n; i++) { lock_guard<mutex> l(mu); shared_n++; at++; } }
int main() {
    vector<thread> ts; for (int i = 0; i < 4; i++) ts.emplace_back(work, 100); for (auto &t : ts) t.join(); cerr << shared_n << at << '\n';
    auto ex = async([]() -> int { throw runtime_error("in thread"); }); try { ex.get(); } catch (const exception &e) { cerr << e.what() << '\n'; }
    packaged_task<int(int, int)> pt([](int a, int b) { return a + b; }); auto pf = pt.get_future(); pt(3, 4); cerr << pf.get() << '\n';
}
