/* cxx_test.cpp -- 軽い C++ (build.sh の C++ の経路、lib/cxxrt.cpp、ddr3.ld の .ctors) を試す
 *   tests/cxx_test.sh が組んで QEMU で動かし、UART に出た行を見る。最後の行が "CXX OK" なら通った。
 * 試す物: グローバルなオブジェクトのコンストラクタ (hb_run_ctors)、virtual、new / delete、配列の new、
 *         テンプレート、placement new、関数内の static なオブジェクト、C のファイルとの混在 (cxx_test_c.c) */
#include <cstddef>
#include <cstring>
#include <new>
#include "hwmap.h"

extern "C" void hb_run_ctors(void);
extern "C" int c_side_add(int a, int b);          /* cxx_test_c.c (C で組まれる) */

/* ---- 出力 (UART1) ---- */
static void put(const char *s)
{
    for (; *s; s++) {
        unsigned t = 0;
        while (!(UART_STATUS & 1u) && ++t < 100000u) { }
        UART_DATA = (unsigned char)*s;
    }
}
static void put_dec(int v)
{
    char b[12]; int n = 0;
    unsigned u = v < 0 ? -(unsigned)v : (unsigned)v;
    do { b[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) b[n++] = '-';
    char o[12]; for (int i = 0; i < n; i++) o[i] = b[n - 1 - i]; o[n] = 0;
    put(o);
}

/* ---- malloc / free (cxxrt.cpp が頼る。ここでは試験用の積むだけの物) ---- */
static unsigned char heap[16384] __attribute__((aligned(8)));
static size_t heap_used;
static int frees;
extern "C" void *malloc(size_t n)
{
    n = (n + 7) & ~(size_t)7;
    if (heap_used + n > sizeof(heap)) return 0;
    void *p = heap + heap_used; heap_used += n; return p;
}
extern "C" void free(void *p) { if (p) frees++; }

/* ---- 試すもの ---- */
static int fails;
static void check(const char *what, int got, int want)
{
    put(got == want ? "ok   " : "FAIL "); put(what); put(" = "); put_dec(got);
    if (got != want) { put(" (want "); put_dec(want); put(")"); fails++; }
    put("\n");
}

struct Counter {
    int v;
    Counter(int x) : v(x * 3) {}
};
static Counter g_counter(14);                     /* hb_run_ctors で 42 になる */
static int g_order[2], g_order_n;
struct Order { Order(int id) { if (g_order_n < 2) g_order[g_order_n++] = id; } };
static Order g_o1(1), g_o2(2);                    /* 同じファイルの中は書いた順に */

struct Shape { virtual ~Shape() {} virtual int area() const = 0; };
struct Rect : Shape { int w, h; Rect(int a, int b) : w(a), h(b) {} int area() const override { return w * h; } };
struct Sq : Rect { Sq(int a) : Rect(a, a) {} int area() const override { return Rect::area() + 1; } };

template <typename T, int N> struct Fixed {
    T a[N]; int n = 0;
    void push(T x) { if (n < N) a[n++] = x; }
    T sum() const { T s = T(); for (int i = 0; i < n; i++) s += a[i]; return s; }
};

static int make_calls;
struct Lazy { int v; Lazy() : v(++make_calls * 100) {} };
static int lazy_value() { static Lazy l; return l.v; }

extern "C" void main(void)
{
    hb_run_ctors();
    hb_run_ctors();                               /* 2 度目は何もしない */
    put("cxx_test\n");
    check("global ctor", g_counter.v, 42);
    check("ctor order", g_order[0] * 10 + g_order[1], 12);

    Shape *s[2] = { new Rect(3, 4), new Sq(5) };
    check("virtual Rect", s[0]->area(), 12);
    check("virtual Sq", s[1]->area(), 26);
    delete s[0]; delete s[1];
    check("delete", frees, 2);

    int *arr = new int[10];
    for (int i = 0; i < 10; i++) arr[i] = i;
    check("new[]", arr[9], 9);
    delete[] arr;
    check("delete[]", frees, 3);

    Fixed<int, 4> f; f.push(10); f.push(20); f.push(12);
    check("template", f.sum(), 42);

    alignas(Rect) unsigned char buf[sizeof(Rect)];
    Rect *r = new (buf) Rect(6, 7);
    check("placement new", r->area(), 42);

    lazy_value();
    check("local static", lazy_value() + make_calls, 101);
    check("C file", c_side_add(40, 2), 42);
    check("strlen", (int)strlen("hobicom"), 7);

    put(fails ? "CXX FAIL\n" : "CXX OK\n");
    for (;;) { }
}
