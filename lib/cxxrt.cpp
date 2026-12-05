/* cxxrt.cpp -- C++ の実行時に要る物
 *
 * 2 つの使い方がある (docs/cxx.md)。
 *   軽い C++ (既定): libstdc++ / libsupc++ を使わない。new / delete などをここが持つ (下の説明)
 *   ちゃんとした C++ (-DHB_CXX_FULL): new / delete / __cxa_pure_virtual / __cxa_atexit は libsupc++ と
 *     newlib の物を使い、ここは hb_run_ctors と __dso_handle だけ。hb_run_ctors は先に
 *     例外の表 (.eh_frame) を libgcc に登録する (__register_frame_info。crtbegin の代わり)。
 *     リンカスクリプトに __eh_frame_start (C の名前) が要り、.eh_frame の後ろに 0 の 1 語
 *     (ここの .eh_frame_end 節) を続けること。ddr3.ld の .eh_frame が見本
 *
 * -fno-exceptions -fno-rtti -fno-threadsafe-statics で組むので、要るのは new / delete と少しだけ。
 * build.sh は .cpp / .cc を渡されるとこれを自動でリンクする (docs/cxx.md)。
 *
 * **頼る物は malloc / free だけ。** stdio や abort は使わない (SDK の既定は newlib なしの -nostdlib)。
 *   - malloc / free はプログラムが用意する (newlib をつなぐ、自前で書く、など)。new を使わなければ要らない
 *   - 困ったとき (new が足りない、純粋仮想関数を呼んだ) は hb_cxx_fatal(文字列) を呼ぶ。既定は UART1 に
 *     出して止まる。弱い定義なので、プログラムや .X (hobicom-os) が同じ名前で書けばそちらが使われる
 *
 * **グローバルなオブジェクトのコンストラクタは main の頭で hb_run_ctors() を呼んで回す。**
 * crt0 は呼ばない。リンカスクリプトに次の 4 つの名前 (C の名前。SH の ELF では頭に '_' が 1 つ付く) が要る。
 * SDK の ddr3.ld は置いてある。.X などで別のリンカスクリプトを使うときも同じ名前で置くこと。
 *     __init_array_start / __init_array_end   (.init_array。前から呼ぶ)
 *     __ctors_start      / __ctors_end        (.ctors。後ろから呼ぶ、gcc の crtstuff と同じ)
 * 2 度呼んでも 1 度しか回らない。
 *
 * 後始末 (__cxa_atexit) は覚えない。ほびこんのプログラムは main から戻らない前提なので、
 * グローバルなオブジェクトのデストラクタは呼ばれない。
 * **newlib をつなぐプログラムは -DHB_CXX_NEWLIB で組む。** ここの __cxa_atexit を外し、newlib の本物
 * (exit() でデストラクタを呼ぶ) を使う。弱い定義でもオブジェクトにあると、ライブラリの物は引かれないため。
 *
 * 元は hobicom-abuse の hobicom/hb_cxxrt.cpp (2026-12-05 に SDK へ移した。stdio をやめて hb_cxx_fatal に)。
 */
#include <stddef.h>
#include "hwmap.h"

#ifndef HB_CXX_FULL
extern "C" {
void *malloc(size_t n);
void free(void *p);

__attribute__((weak, noreturn)) void hb_cxx_fatal(const char *msg)
{
    for (const char *p = msg; *p; p++) {
        unsigned int t = 0;
        while (!(UART_STATUS & 1u) && ++t < 100000u) { }   /* tx_ready を待つ (つながっていなくても止まらない) */
        UART_DATA = (unsigned char)*p;
    }
    for (;;) { }
}
}

void *operator new(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) hb_cxx_fatal("C++: out of memory (operator new)\n");
    return p;
}
void *operator new[](size_t n) { return operator new(n); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }
#endif /* !HB_CXX_FULL */

extern "C" {
void *__dso_handle = 0;                     /* 静的なオブジェクトの後始末 (__cxa_atexit) の印 */

#ifndef HB_CXX_FULL
void __cxa_pure_virtual(void) { hb_cxx_fatal("C++: pure virtual call\n"); }
#endif

#if !defined(HB_CXX_NEWLIB) && !defined(HB_CXX_FULL)
/* 後始末は覚えない (上の説明)。弱いので、別のオブジェクトに本物があればそちらが使われる */
__attribute__((weak)) int __cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    (void)fn; (void)arg; (void)dso;
    return 0;
}
#endif

#ifdef HB_CXX_FULL
/* 例外の表の登録 (crtbegin.o の frame_dummy の代わり)。
 * __register_frame_info は表の終わりを 0 の語で知るので、.eh_frame の後ろに置く (crtend.o の __FRAME_END__ の代わり)。
 * object は libgcc の struct object (unwind-dw2-fde.h、32 ビットで 6〜7 語)。中身は libgcc が書く */
void __register_frame_info(const void *begin, void *ob);
extern const char __eh_frame_start[];
__attribute__((section(".eh_frame_end"), used, aligned(4))) static const unsigned int hb_eh_frame_end = 0;
static void *hb_eh_object[16];
#endif

typedef void (*hb_ctor)(void);
extern hb_ctor __init_array_start[], __init_array_end[];
extern hb_ctor __ctors_start[], __ctors_end[];

void hb_run_ctors(void)
{
    static int done;
    if (done) return;
    done = 1;
#ifdef HB_CXX_FULL
    __register_frame_info(__eh_frame_start, hb_eh_object);   /* コンストラクタが投げてもよいように先に */
#endif
    for (hb_ctor *p = __init_array_start; p < __init_array_end; p++)
        if (*p && *p != (hb_ctor)-1) (*p)();
    for (hb_ctor *p = __ctors_end; p > __ctors_start; ) {
        --p;
        if (*p && *p != (hb_ctor)-1) (*p)();
    }
}
}
