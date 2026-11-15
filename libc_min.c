/* libc_min.c -- SH2 / freestanding 向けの最小 libc (hobicom-sdk)
 *
 * -nostdlib -ffreestanding でビルドするプログラム用の string.h 関数の実体。
 * ほびこんには newlib が無いので自前で持つ。速度より小ささ優先 (-Os 前提)。
 * GCC は構造体の丸ごとコピーなどで、ソースに書かなくても memcpy / memset の
 * 呼び出しを出すことがあるので、C で書くならリンクしておくと安全。
 *
 *   sh-elf-gcc ... crt0_ddr3.S prog.c $HOBICOM_SDK/libc_min.c -lgcc
 *
 * 元は betty の src/betty_libc_sh2.c (2026-10-18 に中身を変えずに移した)。
 * PC 版 (ホストビルド) ではリンクしない (システムの libc を使う)。
 */
#include <stddef.h>

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *dp = d;
    const unsigned char *sp = s;
    while (n--) *dp++ = *sp++;
    return d;
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *dp = d;
    while (n--) *dp++ = (unsigned char)c;
    return d;
}

void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *dp = d;
    const unsigned char *sp = s;
    if (dp < sp) { while (n--) *dp++ = *sp++; }
    else { dp += n; sp += n; while (n--) *--dp = *--sp; }
    return d;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) { a++; b++; n--; }
    if (!n) return 0;
    return (unsigned char)*a - (unsigned char)*b;
}

char *strncpy(char *d, const char *s, size_t n)
{
    char *r = d;
    while (n && *s) { *d++ = *s++; n--; }
    while (n--) *d++ = 0;
    return r;
}

char *strchr(const char *s, int c)
{
    for (; *s; s++) if (*s == (char)c) return (char *)s;
    return (c == 0) ? (char *)s : NULL;
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (; *s; s++) if (*s == (char)c) last = s;
    if (c == 0) return (char *)s;
    return (char *)last;
}
