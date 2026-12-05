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
 *
 * **C++ 用の節 (2026-12-05)。** グローバルなオブジェクトのコンストラクタの表
 * (.init_array / .ctors) を .data に置き、lib/cxxrt.cpp の hb_run_ctors() が回す。
 * 名前は C で __init_array_start/_end、__ctors_start/_end (SH の ELF は頭に '_' が付くので
 * ここでは '_' が 1 つ多い)。.fini_array / .dtors は置くが呼ばない (main から戻らない)。
 * C だけのプログラムではどれも空で、出来る .SYS は前と同じ。docs/cxx.md
 * 例外の表 (.eh_frame / .gcc_except_table) も置く (2026-12-05、ちゃんとした C++ のため)。
 */
MEMORY {
    DDR3 (rwx) : ORIGIN = 0x20000000, LENGTH = 512M
}

SECTIONS {
    .text : {
        *(.text.start)
        *(.text*)
        KEEP(*(.init))
        KEEP(*(.fini))
        *(.rodata*)
        *(.gcc_except_table*)
        . = ALIGN(4);
    } > DDR3

    /* 例外の表。ちゃんとした C++ (HB_CXX_FULL) の lib/cxxrt.cpp が __eh_frame_start から libgcc に登録する。
     * .eh_frame_end は cxxrt.cpp の 0 の 1 語 (表の終わりの印)。C のプログラムでは、libgcc の __divdi3 などの
     * 表が入るだけで、.SYS には入れない (build.sh は C++ のときだけ -j .eh_frame で写す) */
    .eh_frame : {
        ___eh_frame_start = .;
        KEEP(*(.eh_frame))
        KEEP(*(.eh_frame_end))
    } > DDR3

    .data : {
        . = ALIGN(4);
        ___init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        ___init_array_end = .;
        ___fini_array_start = .;
        KEEP(*(SORT(.fini_array.*)))
        KEEP(*(.fini_array))
        ___fini_array_end = .;
        ___ctors_start = .;
        KEEP(*(SORT(.ctors.*)))
        KEEP(*(.ctors))
        ___ctors_end = .;
        KEEP(*(SORT(.dtors.*)))
        KEEP(*(.dtors))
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
