// Text tools: word count, Caesar, wrapping, tokens, CSV, parsing of numbers
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
std::string caesar(std::string s, int k) {
    for (char& c : s) {
        if (std::isupper(static_cast<unsigned char>(c))) c = 'A' + (c - 'A' + k + 26) % 26;
        else if (std::islower(c)) c = char('a' + (c - 'a' + k + 26) % 26);
    }
    return s;
}
std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> r;
    std::size_t from = 0, to;
    while ((to = s.find(sep, from)) != std::string_view::npos) { r.emplace_back(s.substr(from, to - from)); from = to + 1; }
    r.emplace_back(s.substr(from));
    return r;
}
std::vector<std::string> csv(const std::string& line) {
    std::vector<std::string> out(1);
    bool q = false;
    for (std::size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (q) { if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') out.back() += '"', i++; else if (c == '"') q = false; else out.back() += c; }
        else if (c == '"') q = true;
        else if (c == ',') out.emplace_back();
        else out.back().push_back(c);
    }
    return out;
}
std::string wrap(const std::string& text, std::size_t width) {
    std::istringstream in(text);
    std::ostringstream out;
    std::string w;
    std::size_t used = 0;
    while (in >> w) {
        if (used && used + 1 + w.size() > width) { out << '\n'; used = 0; }
        if (used) { out << ' '; used++; }
        out << w; used += w.size();
    }
    return out.str();
}
std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\n"), b = s.find_last_not_of(" \t\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
int main() {
    const std::string text = "the quick brown fox jumps over the lazy dog and the quick cat naps while the dog barks";
    std::map<std::string, int> count;
    std::istringstream ss(text);
    for (std::string w; ss >> w;) ++count[w];
    std::vector<std::pair<std::string, int>> v(count.begin(), count.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    for (std::size_t i = 0; i < 5; i++) std::cout << std::left << std::setw(8) << std::setfill('.') << v[i].first << std::right << std::setw(3) << v[i].second << '\n';
    std::cout << std::setfill(' ') << caesar("Hello, World!", 3) << ' ' << caesar(caesar("Hello, World!", 3), -3) << '\n';
    for (auto& p : split("a,b,,c", ',')) std::cout << '[' << p << ']';
    std::cout << '\n';
    for (auto& p : csv(R"(1,"Smith, John","said ""hi""",3.5,)")) std::cout << '<' << p << '>';
    std::cout << '\n' << wrap(text, 30) << '\n' << '|' << trim("  \t padded text \n") << '|' << '\n';
    std::string s = "racecar", r(s.rbegin(), s.rend());
    std::cout << (s == r ? "palindrome" : "no") << ' ' << std::equal(s.begin(), s.begin() + s.size() / 2, s.rbegin()) << '\n';
    std::string up; std::transform(s.begin(), s.end(), std::back_inserter(up), [](unsigned char c) { return std::toupper(c); });
    std::cout << up << ' ' << up.substr(4) << ' ' << up.find("CAR") << ' ' << up.rfind('R') << ' ' << up.compare("RACE") << ' ' << (up.starts_with("RA") && up.ends_with("AR")) << '\n';
    s.replace(0, 4, "motor"); s.insert(5, " "); s += '!'; s.erase(s.size() - 1);
    std::cout << s << ' ' << s.length() << ' ' << s.front() << s.back() << ' ' << s.c_str() << '\n';
    int n = 0; double d = 0;
    auto [ptr, ec] = std::from_chars("42abc", "42abc" + 5, n);
    std::cout << n << ' ' << (ec == std::errc()) << ' ' << std::stoi("-17") + std::stol("1000000") << ' ' << std::stod("2.5e3") << ' ' << std::stoi("ff", nullptr, 16) << ' ' << std::stoul("777", nullptr, 8) << '\n';
    try { std::stoi("abc"); } catch (const std::invalid_argument& e) { std::cout << "invalid: " << e.what() << '\n'; }
    try { std::stoi("99999999999"); } catch (const std::out_of_range& e) { std::cout << "range: " << e.what() << '\n'; }
    char buf[32]; std::strcpy(buf, "C string"); std::strcat(buf, "!");
    std::cout << buf << ' ' << std::strlen(buf) << ' ' << std::strcmp(buf, "C") << ' ' << std::strchr(buf, 's') << ' ' << sizeof buf << '\n';
    std::cout << std::count_if(text.begin(), text.end(), [](char c) { return std::string_view("aeiou").find(c) != std::string_view::npos; }) << " vowels, " << std::count(text.begin(), text.end(), ' ') << " spaces\n";
    std::vector<std::string> words{std::istream_iterator<std::string>(ss = std::istringstream("one two three two")), {}};
    std::sort(words.begin(), words.end()); words.erase(std::unique(words.begin(), words.end()), words.end());
    std::copy(words.begin(), words.end(), std::ostream_iterator<std::string>(std::cout, "; "));
    std::cout << '\n' << std::quoted("say \"x\"") << ' ' << std::hex << std::showbase << 255 << ' ' << std::oct << 8 << std::dec << ' ' << std::uppercase << std::hex << 48879 << std::nouppercase << std::dec << '\n';
    std::cout << std::scientific << std::setprecision(3) << 12345.678 << ' ' << std::defaultfloat << 0.0001 << ' ' << 1e10 << ' ' << 123456789.0 << ' ' << std::setprecision(10) << 123456789.0 << ' ' << std::showpoint << 1.5 << std::noshowpoint << ' ' << std::showpos << 5 << std::noshowpos << '\n';
}
