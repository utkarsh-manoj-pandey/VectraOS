// A cache that forgets what was not used for longest
#include <functional>
#include <iostream>
#include <iterator>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

template <typename Key, typename Value, typename Hash = std::hash<Key>>
class LruCache {
    using Item = std::pair<const Key, Value>;
    using List = std::list<Item>;
public:
    using iterator = typename List::const_iterator;
    explicit LruCache(std::size_t capacity) : capacity_{capacity} {}
    template <typename K, typename V>
    void put(K&& key, V&& value) {
        if (auto it = index_.find(key); it != index_.end()) {
            it->second->second = std::forward<V>(value);
            items_.splice(items_.begin(), items_, it->second);
            return;
        }
        if (items_.size() == capacity_) {
            if (onEvict_) onEvict_(items_.back().first, items_.back().second);
            index_.erase(items_.back().first);
            items_.pop_back();
        }
        items_.emplace_front(std::forward<K>(key), std::forward<V>(value));
        index_[items_.front().first] = items_.begin();
    }
    std::optional<Value> get(const Key& key) {
        auto it = index_.find(key);
        if (it == index_.end()) { ++misses_; return std::nullopt; }
        ++hits_;
        items_.splice(items_.begin(), items_, it->second);
        return it->second->second;
    }
    void onEvict(std::function<void(const Key&, const Value&)> f) { onEvict_ = std::move(f); }
    [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
    iterator begin() const { return items_.begin(); }
    iterator end() const { return items_.end(); }
    double ratio() const { return hits_ + misses_ ? double(hits_) / (hits_ + misses_) : 0.0; }
private:
    std::size_t capacity_;
    List items_;
    std::unordered_map<Key, typename List::iterator, Hash> index_;
    std::function<void(const Key&, const Value&)> onEvict_;
    int hits_ = 0, misses_ = 0;
};

struct Point {
    int x{}, y{};
    bool operator==(const Point&) const = default;
};
template <> struct std::hash<Point> {
    std::size_t operator()(const Point& p) const noexcept { return std::hash<int>{}(p.x) * 31 + std::hash<int>{}(p.y); }
};

template <typename T>
class Node {
public:
    T data;
    std::unique_ptr<Node> next;
    explicit Node(T d, std::unique_ptr<Node> n = nullptr) : data(std::move(d)), next(std::move(n)) {}
};
template <typename T>
class LinkedList {
    std::unique_ptr<Node<T>> head_;
    std::size_t n_ = 0;
public:
    class Iterator {
        Node<T>* cur_;
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = T*;
        using reference = T&;
        explicit Iterator(Node<T>* n = nullptr) : cur_(n) {}
        reference operator*() const { return cur_->data; }
        pointer operator->() const { return &cur_->data; }
        Iterator& operator++() { cur_ = cur_->next.get(); return *this; }
        Iterator operator++(int) { auto t = *this; ++*this; return t; }
        friend bool operator==(const Iterator& a, const Iterator& b) { return a.cur_ == b.cur_; }
        friend bool operator!=(const Iterator& a, const Iterator& b) { return !(a == b); }
    };
    LinkedList() = default;
    LinkedList(std::initializer_list<T> l) { for (auto it = std::rbegin(l); it != std::rend(l); ++it) push_front(*it); }
    void push_front(T v) { head_ = std::make_unique<Node<T>>(std::move(v), std::move(head_)); ++n_; }
    void reverse() {
        std::unique_ptr<Node<T>> prev;
        while (head_) {
            auto next = std::move(head_->next);
            head_->next = std::move(prev);
            prev = std::move(head_);
            head_ = std::move(next);
        }
        head_ = std::move(prev);
    }
    template <typename Pred> std::size_t remove_if(Pred p) {
        std::size_t removed = 0;
        std::unique_ptr<Node<T>>* cur = &head_;
        while (*cur) {
            if (p((*cur)->data)) { *cur = std::move((*cur)->next); ++removed; }
            else cur = &(*cur)->next;
        }
        n_ -= removed;
        return removed;
    }
    Iterator begin() const { return Iterator(head_.get()); }
    Iterator end() const { return Iterator(); }
    auto size() const { return n_; }
};

int main() {
    LruCache<std::string, int> c(3);
    c.onEvict([](const std::string& k, int v) { std::cout << "evict " << k << '=' << v << '\n'; });
    c.put("one", 1); c.put("two", 2); c.put("three", 3);
    std::cout << c.get("one").value_or(-1) << ' ' << c.get("zero").value_or(-1) << '\n';
    c.put("four", 4);
    c.put(std::string("two"), 22);
    c.put("four", 44);
    for (const auto& [k, v] : c) std::cout << k << ':' << v << ' ';
    std::cout << c.size() << ' ' << c.ratio() << '\n';
    LruCache<Point, std::string> p(2);
    p.put(Point{1, 2}, "a"); p.put(Point{3, 4}, "b"); p.put(Point{1, 2}, "c"); p.put(Point{5, 6}, "d");
    for (auto& [k, v] : p) std::cout << '(' << k.x << ',' << k.y << ")=" << v << ' ';
    std::cout << (p.get({3, 4}) ? "there" : "gone") << '\n';
    LinkedList<std::string> l{"alpha", "beta", "gamma", "delta"};
    l.push_front("first");
    l.reverse();
    for (auto& s : l) { s += '!'; std::cout << s << ' '; }
    std::cout << l.size() << '\n';
    std::cout << l.remove_if([](const std::string& s) { return s.size() == 6; }) << " removed, " << l.size() << " left:";
    for (auto it = l.begin(); it != l.end(); it++) std::cout << ' ' << it->size() << *it;
    std::cout << '\n' << std::distance(l.begin(), l.end()) << '\n';
}
