/* newlib_min.c -- newlib を ほびこん につなぐ最小の物 (ちゃんとした C++ の試験と、手早く newlib を使うとき)
 *
 * newlib (libc.a) が OS に頼る関数の実体。**どれも弱い定義**なので、プログラムが同じ名前で書けばそちらが使われる
 * (ファイルを読みたいなら _open / _read / _lseek / _fstat / _close を書く)。
 *   メモリ   _sbrk  : ddr3.ld の _stack_top (スタックの上の端) から hw_mem_user_end() まで
 *   出力     _write : fd 1 / 2 を UART1 へ。ほかの fd は EBADF
 *   入力     _read  : fd 0 は 0 (EOF)。ほかは EBADF
 *   ファイル _open は ENOENT (ファイルは無い)
 *   時刻     _gettimeofday / _times : 1ms タイマー (IOCS_GETTICK)。time() は起動からの秒
 *   終わり   _exit  : UART に "[EXIT n]" を出して止まる
 * もっと揃った物 (IOCS の FS につなぐ) は hobicom-abuse の hobicom/syscalls.c。docs/cxx.md
 */
#include <errno.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include "iocs.h"
#include "hwmap.h"

#undef errno
extern int errno;

#define WEAK __attribute__((weak))

static void uart_putc(char c)
{
    unsigned int t = 0;
    while (!(UART_STATUS & 1u) && ++t < 100000u) { }   /* tx_ready を待つ (つながっていなくても止まらない) */
    UART_DATA = (unsigned char)c;
}

/* ---- メモリ ---- */
extern char stack_top[];          /* ddr3.ld の _stack_top (C の名前は頭の '_' を 1 つ取る) */
static char *heap_top;

WEAK void *_sbrk(ptrdiff_t incr)
{
    char *prev;
    if (!heap_top) heap_top = stack_top;
    if (heap_top + incr > (char *)hw_mem_user_end()) {
        errno = ENOMEM;
        return (void *)-1;
    }
    prev = heap_top;
    heap_top += incr;
    return prev;
}

/* ---- 入出力 ---- */
WEAK int _write(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    size_t i;
    if (fd != 1 && fd != 2) { errno = EBADF; return -1; }
    for (i = 0; i < len; i++) uart_putc(p[i]);
    return (int)len;
}

WEAK int _read(int fd, void *buf, size_t len)
{
    (void)buf; (void)len;
    if (fd == 0) return 0;
    errno = EBADF;
    return -1;
}

WEAK int _open(const char *name, int flags, int mode) { (void)name; (void)flags; (void)mode; errno = ENOENT; return -1; }
WEAK int _close(int fd) { (void)fd; return 0; }
WEAK int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; errno = ESPIPE; return -1; }
WEAK int _isatty(int fd) { return fd >= 0 && fd < 3; }

WEAK int _fstat(int fd, struct stat *st)
{
    if (fd < 0 || fd >= 3) { errno = EBADF; return -1; }
    st->st_mode = S_IFCHR;
    return 0;
}

WEAK int _stat(const char *name, struct stat *st) { (void)name; (void)st; errno = ENOENT; return -1; }
WEAK int _unlink(const char *name) { (void)name; errno = ENOENT; return -1; }
WEAK int _link(const char *a, const char *b) { (void)a; (void)b; errno = EMLINK; return -1; }

/* ---- 時刻 ---- */
WEAK int _gettimeofday(struct timeval *tv, void *tz)
{
    unsigned int ms = iocs_gettick();
    (void)tz;
    tv->tv_sec = ms / 1000u;
    tv->tv_usec = (ms % 1000u) * 1000u;
    return 0;
}

WEAK clock_t _times(struct tms *t)
{
    clock_t c = (clock_t)iocs_gettick();
    if (t) { t->tms_utime = c; t->tms_stime = 0; t->tms_cutime = 0; t->tms_cstime = 0; }
    return c;
}

/* ---- プロセス (1 つだけ) ---- */
WEAK int _getpid(void) { return 1; }
WEAK int _kill(int pid, int sig) { (void)pid; (void)sig; errno = EINVAL; return -1; }

WEAK void _exit(int code)
{
    static const char msg[] = "\n[EXIT ";
    const char *p;
    for (p = msg; *p; p++) uart_putc(*p);
    if (code < 0) { uart_putc('-'); code = -code; }
    {
        char b[12]; int n = 0;
        do { b[n++] = (char)('0' + code % 10); code /= 10; } while (code);
        while (n) uart_putc(b[--n]);
    }
    uart_putc(']'); uart_putc('\n');
    for (;;) { }
}
