/* ddr3.ld -- DDR3 上で動くプログラム用
 *
 * ローダ (sdboot.c) が HOBICOM.SYS をここへ展開して jmp する。
 *
 * **DDR3 の先頭から使う。** rtl/hobicom_top.v:1093 の
 * sel_ddr3 は ADR[31:29]==001 なので 0x20000000-0x3FFFFFFF。
 * 0x0C00_0000 の 32MB 互換窓はまだ RTL に無い。窓ができたらここを直す。
 *
 * フレームバッファも DDR3 先頭だが、リセット時は rtl2/vid_regs.v の
 * r_en が 0 でレイヤを 1 枚も読んでいないので衝突しない。
 *
 * **スタックも DDR3 に置く (2026-09-04)。** 以前はローダの BRAM スタック
 * (0x4000 から下、~16KB、ブート ROM と共用) を継承していた。
 * .bss の直後に 32KB 予約し、_stack_top から下へ伸ばす。
 * 各プログラムが明示的に置くバッファ (FB / マップ / 波形) は
 * _stack_top より十分上にあること。いまの最小は hobicom の
 * FB0 = 0x2001_0000 で、bss_end (~0x2000_12C8) + 32KB = 0x2000_92C8 の
 * 手前なので衝突しない。
 */
MEMORY {
    DDR3 (rwx) : ORIGIN = 0x20000000, LENGTH = 512M
}

SECTIONS {
    .text : {
        *(.text.start)
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > DDR3

    .data : {
        *(.data*)
        . = ALIGN(4);
    } > DDR3

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _bss_start = .;
        *(.bss*) *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > DDR3

    .stack (NOLOAD) : {
        . = ALIGN(16);
        _stack_bottom = .;
        . += 0x8000;              /* 32KB。溢れると .bss を踏む */
        . = ALIGN(16);
        _stack_top = .;
    } > DDR3

    /DISCARD/ : { *(.comment) *(.debug*) }
}
