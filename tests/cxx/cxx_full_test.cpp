/* cxx_full_test.cpp -- ちゃんとした C++ (HOBICOM_CXX=full、libstdc++ / 例外 / RTTI) を試す
 *   tests/cxx_test.sh が lib/newlib_min.c と一緒に組んで QEMU で動かす。最後の行が "CXX FULL OK" なら通った。
 * 試す物: 例外 (型で捕まえる、派生クラス、投げ直し、関数をまたぐ、デストラクタが走る、コンストラクタの中から、
 *         std::out_of_range など標準の例外)、RTTI (dynamic_cast / typeid)、std::string / vector / map / set /
 *         stack、istringstream (字句解析のように読む)、ostringstream / iomanip、to_string / stoi、cout、
 *         グローバルなオブジェクトのコンストラクタ、<cmath> / <ctime> などの std:: の名前 */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stack>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

extern "C" void hb_run_ctors(void);

static int fails;
template <typename T> static void check(const char *what, const T &got, const T &want)
{
    bool ok = got == want;
    std::cout << (ok ? "ok   " : "FAIL ") << what << " = " << got;
    if (!ok) { std::cout << " (want " << want << ")"; fails++; }
    std::cout << "\n";
}

/* ---- グローバル ---- */
static std::string g_name = std::string("hobi") + "com";
static std::map<std::string, int> g_table = { { "one", 1 }, { "two", 2 } };

/* ---- 例外 ---- */
struct ScriptError : std::runtime_error {
    int line;
    ScriptError(const std::string &m, int l) : std::runtime_error(m), line(l) {}
};
struct SyntaxError : ScriptError { using ScriptError::ScriptError; };

static int dtor_count;
struct Guard { ~Guard() { dtor_count++; } };

static int parse_digit(char c)
{
    Guard g;
    if (c < '0' || c > '9') throw SyntaxError(std::string("bad char '") + c + "'", 7);
    return c - '0';
}
static int parse_all(const char *s)
{
    Guard g;
    int v = 0;
    for (; *s; s++) v = v * 10 + parse_digit(*s);
    return v;
}

struct Thrower { Thrower(int x) { if (x < 0) throw std::invalid_argument("negative"); } };

/* ---- RTTI ---- */
struct Node { virtual ~Node() {} };
struct Num : Node { int v; Num(int x) : v(x) {} };
struct Add : Node { std::unique_ptr<Node> a, b; };

/* 字句解析もどき (spore は istream から読む) */
static std::vector<std::string> tokenize(std::istream &in)
{
    std::vector<std::string> out;
    std::string tok;
    while (in >> tok) out.push_back(tok);
    return out;
}

int main()
{
    hb_run_ctors();
    std::cout << "cxx_full_test\n";

    check("global string", g_name, std::string("hobicom"));
    check("global map", g_table["two"], 2);

    /* 例外 */
    std::string msg; int line = 0;
    try { parse_all("12x4"); } catch (const ScriptError &e) { msg = e.what(); line = e.line; }
    check("throw/catch base", msg, std::string("bad char 'x'"));
    check("exception member", line, 7);
    check("dtors on unwind", dtor_count, 4);   /* parse_digit 2 回 + 投げた parse_digit 1 回 + parse_all 1 回 */

    int caught = 0;
    try {
        try { throw SyntaxError("inner", 1); }
        catch (SyntaxError &) { caught += 1; throw; }
    } catch (const std::exception &e) { caught += 10; msg = e.what(); }
    check("rethrow", caught, 11);

    try { std::vector<int> v(3); (void)v.at(5); } catch (const std::out_of_range &) { caught = 100; }
    check("std::out_of_range", caught, 100);

    try { Thrower t(-1); } catch (const std::invalid_argument &e) { msg = e.what(); }
    check("throw in ctor", msg, std::string("negative"));

    try { throw 42; } catch (int x) { caught = x; }
    check("throw int", caught, 42);

    try { (void)std::stoi("zzz"); caught = 0; } catch (const std::invalid_argument &) { caught = 1; }
    check("stoi throws", caught, 1);

    /* RTTI */
    Node *n = new Num(5);
    check("dynamic_cast ok", dynamic_cast<Num *>(n) != nullptr, true);
    check("dynamic_cast null", dynamic_cast<Add *>(n) == nullptr, true);
    check("typeid", std::string(typeid(*n).name()), std::string(typeid(Num).name()));
    delete n;

    /* STL */
    std::vector<int> v;
    for (int i = 0; i < 100; i++) v.push_back(i * i);
    check("vector", v[99], 9801);
    std::map<std::string, int> m;
    std::istringstream words("the cat and the hat and the bat");
    for (auto &w : tokenize(words)) m[w]++;
    check("map count", m["the"], 3);
    check("map size", (int)m.size(), 5);
    std::set<int> s = { 5, 1, 3, 1 };
    check("set", (int)s.size(), 3);
    std::stack<std::string> st; st.push("a"); st.push("b");
    check("stack", st.top(), std::string("b"));

    std::istringstream in("x = 12 + 30.5 ;");
    std::string var, eq, plus; int a; double b;
    in >> var >> eq >> a >> plus >> b;
    check("istringstream", a + b, 42.5);

    std::ostringstream os;
    os << std::setw(5) << std::setfill('0') << 42 << " " << std::hex << 255 << " " << std::fixed << std::setprecision(2) << 3.14159;
    check("ostringstream", os.str(), std::string("00042 ff 3.14"));
    check("to_string", std::to_string(123) + std::to_string(-4), std::string("123-4"));
    check("stoi", std::stoi("  77"), 77);

    /* std:: の C の名前 */
    check("std::sqrt", (int)std::sqrt(1764.0), 42);
    check("std::strlen", (int)std::strlen("hobicom"), 7);
    std::time_t t = 0;
    std::tm *tm = std::gmtime(&t);
    check("std::gmtime", tm->tm_year, 70);
    char buf[16]; std::snprintf(buf, sizeof buf, "%d-%s", 7, "x");
    check("std::snprintf", std::string(buf), std::string("7-x"));

    std::cout << (fails ? "CXX FULL FAIL\n" : "CXX FULL OK\n") << std::flush;
    for (;;) { }
}
