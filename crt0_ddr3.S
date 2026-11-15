! crt0_ddr3.S -- DDR3 上のプログラムの入口
!
! **ローダが先頭番地へ jmp してくる。** ベクタ表は持たない
! (VBR は 0 のままで、例外は BRAM 側のブート ROM が受ける)。
!
! **スタックを DDR3 に張る (2026-09-04)。** 以前はローダの BRAM スタックを
! 継承していた。ddr3.ld が .bss の直後に 32KB 予約している (_stack_top)。
! キャッシュ有効窓 (0x2000_0000 系) なので stack アクセスも普通に速い。
!
! .bss をゼロ埋め → SP を張る → main を呼ぶ。main は戻ってこない前提。

    .section .text.start, "ax"
    .global _pstart
_pstart:
    mov.l   bss_s, r0
    mov.l   bss_e, r1
    mov     #0, r2
1:  cmp/hs  r1, r0
    bt      2f
    mov.l   r2, @r0
    bra     1b
    add     #4, r0
2:  mov.l   stack_k, r15         ! SP = _stack_top (下へ伸びる)
    mov.l   main_k, r0
    jsr     @r0
    nop
3:  bra     3b
    nop
    .align 2
bss_s:   .long _bss_start
bss_e:   .long _bss_end
stack_k: .long _stack_top
main_k:  .long _main
