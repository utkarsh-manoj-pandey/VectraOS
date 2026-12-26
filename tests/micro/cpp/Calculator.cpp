// A parser and an evaluator of expressions
#include <cctype>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

enum class TokenKind { Number, Name, Op, LParen, RParen, Comma, Assign, End };
struct Token { TokenKind kind; std::string text; double value = 0; std::size_t pos = 0; };

class Lexer {
    std::string_view src_;
    std::size_t pos_ = 0;
public:
    explicit Lexer(std::string_view s) : src_(s) {}
    std::vector<Token> run() {
        std::vector<Token> out;
        while (true) {
            while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) ++pos_;
            if (pos_ >= src_.size()) break;
            char c = src_[pos_];
            std::size_t start = pos_;
            if (std::isdigit(c) || c == '.') {
                std::size_t used = 0;
                double v = std::stod(std::string(src_.substr(pos_)), &used);
                pos_ += used;
                out.push_back({TokenKind::Number, std::string(src_.substr(start, used)), v, start});
            } else if (std::isalpha(c) || c == '_') {
                while (pos_ < src_.size() && (std::isalnum(src_[pos_]) || src_[pos_] == '_')) ++pos_;
                out.push_back({TokenKind::Name, std::string(src_.substr(start, pos_ - start)), 0, start});
            } else {
                ++pos_;
                TokenKind k;
                switch (c) {
                    case '+': case '-': case '*': case '/': case '^': case '%': k = TokenKind::Op; break;
                    case '(': k = TokenKind::LParen; break;
                    case ')': k = TokenKind::RParen; break;
                    case ',': k = TokenKind::Comma; break;
                    case '=': k = TokenKind::Assign; break;
                    default: throw std::runtime_error("unexpected '" + std::string{c} + "' at " + std::to_string(start));
                }
                out.push_back({k, std::string(1, c), 0, start});
            }
        }
        out.push_back({TokenKind::End, "", 0, src_.size()});
        return out;
    }
};

struct Env {
    std::map<std::string, double> vars{{"pi", M_PI}, {"e", M_E}};
    std::map<std::string, std::function<double(const std::vector<double>&)>> funcs;
};
struct Expr {
    virtual ~Expr() = default;
    virtual double eval(Env& env) const = 0;
    virtual void print(std::ostream& os) const = 0;
};
using ExprPtr = std::unique_ptr<Expr>;
struct NumberExpr final : Expr {
    double v;
    explicit NumberExpr(double v) : v(v) {}
    double eval(Env&) const override { return v; }
    void print(std::ostream& os) const override { os << v; }
};
struct VarExpr final : Expr {
    std::string name;
    explicit VarExpr(std::string n) : name(std::move(n)) {}
    double eval(Env& env) const override {
        auto it = env.vars.find(name);
        if (it == env.vars.end()) throw std::out_of_range("unknown variable " + name);
        return it->second;
    }
    void print(std::ostream& os) const override { os << name; }
};
struct BinaryExpr final : Expr {
    char op;
    ExprPtr l, r;
    BinaryExpr(char o, ExprPtr a, ExprPtr b) : op(o), l(std::move(a)), r(std::move(b)) {}
    double eval(Env& env) const override {
        const double a = l->eval(env), b = r->eval(env);
        switch (op) {
            case '+': return a + b;
            case '-': return a - b;
            case '*': return a * b;
            case '/': if (b == 0) throw std::domain_error("division by zero"); return a / b;
            case '%': return std::fmod(a, b);
            case '^': return std::pow(a, b);
        }
        return 0;
    }
    void print(std::ostream& os) const override { os << '('; l->print(os); os << ' ' << op << ' '; r->print(os); os << ')'; }
};
struct NegExpr final : Expr {
    ExprPtr e;
    explicit NegExpr(ExprPtr x) : e(std::move(x)) {}
    double eval(Env& env) const override { return -e->eval(env); }
    void print(std::ostream& os) const override { os << "(-"; e->print(os); os << ')'; }
};
struct CallExpr final : Expr {
    std::string name;
    std::vector<ExprPtr> args;
    CallExpr(std::string n, std::vector<ExprPtr> a) : name(std::move(n)), args(std::move(a)) {}
    double eval(Env& env) const override {
        const auto it = env.funcs.find(name);
        if (it == env.funcs.end()) throw std::out_of_range("unknown function " + name);
        std::vector<double> v;
        for (const auto& a : args) v.push_back(a->eval(env));
        return it->second(v);
    }
    void print(std::ostream& os) const override {
        os << name << '(';
        for (std::size_t i = 0; i < args.size(); ++i) { if (i) os << ", "; args[i]->print(os); }
        os << ')';
    }
};
class Parser {
    std::vector<Token> t_;
    std::size_t p_ = 0;
    const Token& peek(std::size_t k = 0) const { return t_[std::min(p_ + k, t_.size() - 1)]; }
    Token take() { return t_[p_++]; }
    static int prec(const Token& t) {
        if (t.kind != TokenKind::Op) return -1;
        static const std::map<char, int> table{{'+', 1}, {'-', 1}, {'*', 2}, {'/', 2}, {'%', 2}, {'^', 4}};
        return table.at(t.text[0]);
    }
    void expect(TokenKind k, const char* what) {
        if (peek().kind != k) throw std::runtime_error(std::string("expected ") + what + " at " + std::to_string(peek().pos));
        ++p_;
    }
public:
    explicit Parser(std::vector<Token> t) : t_(std::move(t)) {}
    ExprPtr primary() {
        Token t = take();
        switch (t.kind) {
            case TokenKind::Number: return std::make_unique<NumberExpr>(t.value);
            case TokenKind::Name:
                if (peek().kind == TokenKind::LParen) {
                    take();
                    std::vector<ExprPtr> args;
                    if (peek().kind != TokenKind::RParen)
                        do args.push_back(expr()); while (peek().kind == TokenKind::Comma && (take(), true));
                    expect(TokenKind::RParen, "')'");
                    return std::make_unique<CallExpr>(t.text, std::move(args));
                }
                return std::make_unique<VarExpr>(t.text);
            case TokenKind::LParen: { auto e = expr(); expect(TokenKind::RParen, "')'"); return e; }
            case TokenKind::Op: if (t.text == "-") return std::make_unique<NegExpr>(expr(3)); [[fallthrough]];
            default: throw std::runtime_error("unexpected " + (t.text.empty() ? "end" : "'" + t.text + "'") + " at " + std::to_string(t.pos));
        }
    }
    ExprPtr expr(int min = 0) {
        ExprPtr left = primary();
        for (int p; (p = prec(peek())) >= 0 && p >= min;) {
            char op = take().text[0];
            left = std::make_unique<BinaryExpr>(op, std::move(left), expr(op == '^' ? p : p + 1));
        }
        return left;
    }
    std::pair<std::string, ExprPtr> statement() {
        std::string name;
        if (peek().kind == TokenKind::Name && peek(1).kind == TokenKind::Assign) { name = take().text; take(); }
        auto e = expr();
        expect(TokenKind::End, "end");
        return {name, std::move(e)};
    }
};

int main() {
    Env env;
    env.funcs["sin"] = [](auto& v) { return std::sin(v.at(0)); };
    env.funcs["sqrt"] = [](auto& v) { return std::sqrt(v.at(0)); };
    env.funcs["max"] = [](const std::vector<double>& v) { double m = v.at(0); for (double x : v) m = std::max(m, x); return m; };
    env.funcs["sum"] = [](const std::vector<double>& v) { double m = 0; for (double x : v) m += x; return m; };
    std::istringstream program(R"(1 + 2 * 3
x = (1 + 2) * 3
y = x ^ 2 ^ 0.5 - -x
-2 ^ 2
max(1, x, y) / sum(1, 2, 3)
sin(pi / 6) + sqrt(16) % 3
1 / (x - 9)
foo + 1
bar(1)
3 + * 4
(1 + 2
2 $ 3
sum()
1.5e3 + .25
max()
)");
    int n = 0;
    for (std::string line; std::getline(program, line);) {
        std::cout << ++n << ": ";
        try {
            auto [name, e] = Parser(Lexer(line).run()).statement();
            e->print(std::cout);
            double v = e->eval(env);
            if (!name.empty()) { env.vars[name] = v; std::cout << " -> " << name; }
            std::cout << " = " << v << '\n';
        } catch (const std::domain_error& e) { std::cout << " math error: " << e.what() << '\n'; }
        catch (const std::out_of_range& e) { std::cout << " range error: " << e.what() << '\n'; }
        catch (const std::exception& e) { std::cout << "error: " << e.what() << '\n'; }
    }
    for (auto& [k, v] : env.vars) std::cout << k << '=' << v << ' ';
    std::cout << '\n';
}
