/* sh2.ld -- ほびこん (Artix-7) SH-2 の内蔵 BRAM (ROM) + DDR3 (RAM) 用リンカスクリプト
 *
 * **2026-09-06: RAM を BRAM から DDR3 へ移した。**
 *
 * CPU コア自体のリセットを calib_complete まで保留するようにした
 * (rtl/hobicom_top.v の RST_CPU)。CPU の最初の命令が実行される
 * 時点で DDR3 は既に使える状態なので、.data/.bss/スタックを最初から
 * DDR3 に置ける。BRAM 側はコード(ROM)専用になり、書き込み不要になった
 * ぶん深さを 16KB (4096語) まで伸ばした (rtl/memory_fpga.v)。
 * FatFs (~10.5KB) をブートROMに組み込むための前提。
 *
 *   ROM 0x00000000-0x00003FFF  16KB  内蔵BRAM。書けない
 *   RAM 0x3FF00000-0x3FF03FFF  16KB  DDR3 末尾寄り。.data/.bss/スタック
 *
 * **RAM の置き場所 (0x3FF00000) は DDR3 512MB (0x20000000-0x3FFFFFFF) の
 * 末尾近く。**HOBICOM.SYS のロード先 (0x20000000〜、実測で最大でも
 * 数百KB) や GEKO 波形 (0x20100000 付近) から十分離してあるので、
 * ロードするプログラムのサイズが多少増えても衝突しない。
 *
 * .bss はイメージに入らないので crt0.S がゼロ埋めする。
 *
 * SH-2 はリセット時にベクタ表から PC と SP を読む:
 *   0x00  reset PC  = _start
 *   0x04  reset SP  = _stack_top
 *
 * **calib_complete 待ちのおかげで、リセットベクタが読まれる時点で
 * 既に DDR3 は使える。**スタック無しの特別なブートストラップ asm は
 * 要らない (crt0.S は通常の DDR3 プログラムと同じ形でよい)。
 */
MEMORY {
    ROM (rx)  : ORIGIN = 0x00000000, LENGTH = 16K
    RAM (rwx) : ORIGIN = 0x3FF00000, LENGTH = 16K
    IRAM (rw) : ORIGIN = 0x01000000, LENGTH = 4K   /* CPU 専用 BRAM (rtl/cpu_ram.v)。スタック専用 */
    /* 2026-10-30: CPU 専用 BRAM の実体は 64KB になった (hobicom-artix docs/multi-cpu-plan.md §5d)。
     * 起動 ROM は先頭 4KB だけをスタックに使う (上端 0x0100_1000 のまま。memory_fpga.v を変えないため)。
     * 0x0100_1000 より上は DDR3 で動くプログラムが自由に使ってよい */
}

SECTIONS {
    .vectors : {
        KEEP(*(.vectors))
    } > ROM

    .text : {
        *(.text.start)
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > ROM

    /* ROM に置いて DDR3 (RAM) へ写す。_data_load が ROM 上の置き場所 */
    .data : {
        . = ALIGN(4);
        _data_start = .;
        *(.data*)
        . = ALIGN(4);
        _data_end = .;
    } > RAM AT> ROM
    _data_load = LOADADDR(.data);

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > RAM

    /* **2026-09-20: スタックを CPU 専用 BRAM (0x01000000, 4KB) へ移した。**
 * .data/.bss は DDR3 のまま。sdboot のスタック実測見積りは 400〜600B。 */
    _stack_top = ORIGIN(IRAM) + LENGTH(IRAM);

    /DISCARD/ : { *(.comment) *(.debug*) }
}
