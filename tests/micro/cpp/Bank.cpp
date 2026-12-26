// A bank with accounts, inheritance, exceptions and a menu that reads commands
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

class InsufficientFunds : public std::runtime_error {
    double missing_;
public:
    InsufficientFunds(double missing) : std::runtime_error("insufficient funds"), missing_(missing) {}
    double missing() const noexcept { return missing_; }
};

struct Transaction { enum class Kind { Deposit, Withdraw, Interest } kind; double amount; std::string note; };

static const char* name(Transaction::Kind k) {
    switch (k) {
        case Transaction::Kind::Deposit: return "deposit";
        case Transaction::Kind::Withdraw: return "withdraw";
        case Transaction::Kind::Interest: return "interest";
    }
    return "?";
}

class Account {
protected:
    std::string owner_;
    double balance_ = 0;
    std::vector<Transaction> log_;
    static int next_id_;
    const int id_;
public:
    explicit Account(std::string owner, double start = 0) : owner_(std::move(owner)), balance_(start), id_(next_id_++) {}
    virtual ~Account() = default;
    Account(const Account&) = delete;
    Account& operator=(const Account&) = delete;
    int id() const { return id_; }
    const std::string& owner() const { return owner_; }
    double balance() const { return balance_; }
    virtual void deposit(double x) {
        if (x <= 0) throw std::invalid_argument("amount must be positive");
        balance_ += x;
        log_.push_back({Transaction::Kind::Deposit, x, ""});
    }
    virtual void withdraw(double x) {
        if (x > available()) throw InsufficientFunds(x - available());
        balance_ -= x;
        log_.push_back({Transaction::Kind::Withdraw, x, x > 100 ? "large" : ""});
    }
    virtual double available() const { return balance_; }
    virtual void month_end() {}
    virtual std::string type() const = 0;
    void statement(std::ostream& os) const {
        os << std::left << std::setw(10) << type() << std::right << std::setw(4) << id_ << ' ' << std::setw(8) << owner_ << std::fixed << std::setprecision(2) << std::setw(12) << balance_ << '\n';
        for (const auto& t : log_) os << "    " << std::setw(9) << name(t.kind) << std::setw(10) << t.amount << (t.note.empty() ? "" : " (" + t.note + ")") << '\n';
    }
};
int Account::next_id_ = 100;

class Savings final : public Account {
    double rate_;
public:
    Savings(std::string o, double s, double rate) : Account(std::move(o), s), rate_(rate) {}
    std::string type() const override { return "Savings"; }
    void month_end() override {
        double i = balance_ * rate_ / 12;
        balance_ += i;
        log_.push_back({.kind = Transaction::Kind::Interest, .amount = i, .note = "monthly"});
    }
};
class Checking final : public Account {
    double limit_;
public:
    Checking(std::string o, double s, double limit = 50) : Account(std::move(o), s), limit_(limit) {}
    std::string type() const override { return "Checking"; }
    double available() const override { return balance_ + limit_; }
};

class Bank {
    std::map<int, std::unique_ptr<Account>> accounts_;
public:
    template <typename T, typename... Args> T& open(Args&&... args) {
        auto a = std::make_unique<T>(std::forward<Args>(args)...);
        T& r = *a;
        accounts_.emplace(r.id(), std::move(a));
        return r;
    }
    Account& find(int id) {
        auto it = accounts_.find(id);
        if (it == accounts_.end()) throw std::out_of_range("no account " + std::to_string(id));
        return *it->second;
    }
    void transfer(int from, int to, double x) {
        Account &a = find(from), &b = find(to);
        a.withdraw(x);
        try { b.deposit(x); } catch (...) { a.deposit(x); throw; }
    }
    double total() const { return std::accumulate(accounts_.begin(), accounts_.end(), 0.0, [](double s, const auto& p) { return s + p.second->balance(); }); }
    void month_end() { for (auto& [id, a] : accounts_) a->month_end(); }
    void print() const { for (const auto& [id, a] : accounts_) a->statement(std::cout); }
    std::size_t size() const { return accounts_.size(); }
};

int main() {
    Bank bank;
    auto& alice = bank.open<Savings>("Alice", 1000, 0.05);
    auto& bob = bank.open<Checking>("Bob", 200.5);
    bank.open<Checking>("Carol", 0, 500);
    std::istringstream in("transfer 100 101 250\nwithdraw 101 490\ndeposit 102 -5\nwithdraw 102 499.99\ntransfer 100 999 1\nfoo\nwithdraw 100 12.345\nmonth\n");
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string cmd;
        ls >> cmd;
        std::cout << std::setw(2) << ++n << ": " << line << " -> ";
        try {
            int a, b; double x;
            if (cmd == "transfer" && ls >> a >> b >> x) bank.transfer(a, b, x);
            else if (cmd == "withdraw" && ls >> a >> x) bank.find(a).withdraw(x);
            else if (cmd == "deposit" && ls >> a >> x) bank.find(a).deposit(x);
            else if (cmd == "month") bank.month_end();
            else throw std::logic_error("unknown command '" + cmd + "'");
            std::cout << "ok\n";
        } catch (const InsufficientFunds& e) { std::cout << e.what() << ", " << e.missing() << " missing\n"; }
        catch (const std::logic_error& e) { std::cout << "logic error: " << e.what() << '\n'; }
    }
    bank.print();
    std::cout << bank.size() << " accounts, total " << bank.total() << ", " << alice.owner() << " " << alice.balance() << ", " << bob.owner() << ' ' << bob.available() << '\n';
}
