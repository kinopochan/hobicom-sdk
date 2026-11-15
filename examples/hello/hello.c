/* hello.c -- hobicom-sdkの最小サンプル。ASCII文字プレーン(面0)にテキストを表示するだけ。
 *
 * 1バイトの文字(ほびこんコード)は iocs_puts()(面0、CharMode)で出す。
 * 漢字は SDK でソフトで描く (2026-11-02 に IOCS の iocs_kputc / iocs_kputs を外した)。 */
#include "iocs.h"

void main(void)
{
    iocs_puts("HELLO");
    for (;;) { }
}
