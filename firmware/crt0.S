! crt0.S -- ほびこん (Artix-7) SH-2 の起動コードと例外ベクタ表
!
! ベクタ表 (VBR = 0 のまま):
!   0x00       reset PC  = _start
!   0x04       reset SP  = _stack_top   ← ハードが読む。crt0 で設定しない
!   0x08-0xFC  例外 62 本 → _default_handler (無限ループ)
!
! **.data を ROM から RAM へ写す。** 2026-08-30 に ROM 0x0000-0x1FFF と
! RAM 0x2000-0x3FFF を分けたので、リンカが置いた場所が最終番地ではなく
! なった (sh2.ld を参照)。**sh2.ld と crt0.S の両方が揃っていないと
! 静かに壊れる。**
!
! **vector 0x20 (= 0x80 番地) が TRAPA #32 = IOCS。** zero の crt0.S:20 と
! 同じ約束。DDR3 側のプログラムは 0x80 番地を読めば dispatcher の番地が
! 引ける (sdk/iocs.h の iocs_install_vbr)。**ABI 保証点なので動かさない。**

    .section .vectors, "a"
    .long   _start              ! 0x00        reset PC
    .long   _stack_top          ! 0x04        reset SP
    .rept   30
    .long   _default_handler    ! 0x08-0x7C   vector 0x02-0x1F
    .endr
    .long   _iocs_entry         ! 0x80        vector 0x20 = TRAPA #32
    .rept   31
    .long   _default_handler    ! 0x84-0xFC   vector 0x21-0x3F
    .endr

    .section .text.start, "ax"
    .global _start
_start:
    ! ---- CPU起動ハンドシェイク (2026-09-23) ----
    ! CPUID!=0 のCPUは以降(RAM試験/.data/.bss/main)を一切さわらず、
    ! 自分のメールボックス(0x0202_0000 + CPUID*0x10)をポーリングして
    ! 起動先へ jmp する。docs/address-map.md の「CPU起動メールボックス」参照。
    ! **artixはCPUが1個(CPU_PRESENT=1固定)なので、このコードを実行する
    ! CPU自体が存在しない。ソースをkintexと共通化するための無害な死コード。**
    ! **CPU0はここを素通りしてそのまま従来どおり起動する。**
    mov.l   cpuinfo_k, r0
    mov.l   @r0, r1              ! r1 = CPUID (このCPUの番号)
    tst     r1, r1
    bt      cpu0_start           ! CPUID==0 なら通常の起動へ

    mov.l   mbox_base_k, r2
    shll2   r1                   ! r1 = CPUID*4
    shll2   r1                   ! r1 = CPUID*16 (= *0x10、スロット幅)
    add     r1, r2                ! r2 = 自分のスロット先頭 (START_PC)
wait_go:
    mov.l   @(4,r2), r3          ! START_GO
    tst     r3, r3
    bt      wait_go
    mov.l   @r2, r0               ! START_PC
    jmp     @r0
    nop

cpu0_start:
    ! ---- CPU 専用 RAM (0x01000000, スタック) の自己試験 ----
    ! スタックを使う前に、先頭語と最終語へ別パターンを書いて読み戻す。
    ! 失敗したら LED (GPIO bit28,29) を点けて停止。スタック不使用。
    mov.l   iram_k, r4
    mov.l   pat_k,  r5
    mov.l   r5, @r4                 ! [0] = pat
    not     r5, r6
    mov.l   iramend_k, r7
    mov.l   r6, @r7                 ! [FFC] = ~pat
    mov.l   @r4, r0
    cmp/eq  r0, r5
    bf      iram_ng
    mov.l   @r7, r0
    cmp/eq  r0, r6
    bf      iram_ng
    bra     iram_ok
    nop
iram_ng:
    mov.l   gpio_k, r0
    mov.l   dir_k,  r1
    mov.l   r1, @r0                 ! DIR
    mov.l   led_k,  r1
    mov.l   r1, @(4,r0)             ! OUT
2:  bra     2b
    nop
iram_ok:
    ! ---- .data を ROM から RAM へ写す ----
    ! _data_load が ROM 上の置き場所、_data_start-_data_end が RAM 上の番地。
    ! sh2.ld が 3 つとも 4 の倍数に揃えてある。
    mov.l   data_load_k,  r0        ! r0 = src (ROM)
    mov.l   data_start_k, r1        ! r1 = dst (RAM)
    mov.l   data_end_k,   r2        ! r2 = dst の終わり
data_loop:
    cmp/hs  r2, r1                  ! T = (r1 >= r2) 符号なし
    bt      data_done
    mov.l   @r0, r3
    mov.l   r3, @r1
    add     #4, r0
    bra     data_loop
    add     #4, r1                  ! 遅延スロット
data_done:

    ! ---- .bss をゼロ埋め ----
    ! _bss_start / _bss_end は sh2.ld が 4 の倍数に揃えてある
    mov.l   bss_start_k, r0
    mov.l   bss_end_k,   r1
    mov     #0, r2
bss_loop:
    cmp/hs  r1, r0              ! T = (r0 >= r1) 符号なし
    bt      bss_done
    mov.l   r2, @r0
    bra     bss_loop
    add     #4, r0              ! 遅延スロット
bss_done:

    mov.l   main_k, r0
    jsr     @r0
    nop
    ! main から戻ってきたら止める
1:  bra     1b
    nop

    .align 2
data_load_k:  .long _data_load
data_start_k: .long _data_start
data_end_k:   .long _data_end
bss_start_k:  .long _bss_start
bss_end_k:    .long _bss_end
main_k:       .long _main
iram_k:       .long 0x01000000
iramend_k:    .long 0x01000FFC
pat_k:        .long 0x5A5AC3C3
gpio_k:       .long 0x02000010
dir_k:        .long 0xFC000000
led_k:        .long 0x30000000
cpuinfo_k:    .long 0x02010000
mbox_base_k:  .long 0x02020000

! ------------------------------------------------------------------
! 例外は全部ここへ。**黙って暴走させない。**
! 画面に何か出したいときはここを書き換える (テキスト VRAM は 0x50000000)。
! ------------------------------------------------------------------
    .global _default_handler
_default_handler:
1:  bra     1b
    nop

! ------------------------------------------------------------------
! _iocs_entry: TRAPA #32 のハンドラ (zero の crt0.S の移植)
!
!   R0    = 機能番号 (戻り値もここ)
!   R4-R7 = 引数
!
! **caller-saved を全部積む。** trapa は関数呼び出しではないので、
! 割り込まれた側は r1-r7 / MACH / MACL / PR に生きた値を持ちうる。
! iocs.h の asm 制約は r0/r4/r5 しか宣言していない。
! (zero は r1-r3 と PR だけだった。**r6/r7/MACH/MACL が素通りだった。**)
!
! R0 だけは戻り値なので積まない。RTE は PC と SR しか戻さない。
!
! iocs.c を一緒にリンクしていない場合 (sdtest 等) は _iocs_table が
! **weak 未定義 = 番地 0** になる。0 番地はベクタ表なので読んではいけない。
! **番地そのものを tst で確かめてから引く。**
! ------------------------------------------------------------------
    .weak   _iocs_table
    .weak   _iocs_table_size

    .global _iocs_entry
_iocs_entry:
    mov.l   r1, @-r15
    mov.l   r2, @-r15
    mov.l   r3, @-r15
    mov.l   r4, @-r15
    mov.l   r5, @-r15
    mov.l   r6, @-r15
    mov.l   r7, @-r15
    sts.l   pr, @-r15
    sts.l   mach, @-r15
    sts.l   macl, @-r15

    ! ---- 表があるか (weak 未定義なら番地が 0) ----
    mov.l   iocs_size_k, r1
    tst     r1, r1
    bt      iocs_bad
    mov.l   iocs_table_k, r2
    tst     r2, r2
    bt      iocs_bad

    ! ---- 範囲: r0 < size か ----
    mov.l   @r1, r1                 ! r1 = 表の本数
    cmp/hs  r1, r0                  ! T = (r0 >= 本数) 符号なし
    bt      iocs_bad

    ! ---- table[r0] を引く。@(R0, Rn) は R0 固定 ----
    shll2   r0                      ! r0 = 機能番号 * 4
    mov.l   @(r0, r2), r3
    tst     r3, r3
    bt      iocs_bad                ! 空きスロット

    jsr     @r3                     ! 戻り値は r0 に入って返る
    nop
    bra     iocs_done
    nop

iocs_bad:
    ! **0 ではない値を返す。** 0 だと「無い」と「0 が返った」が区別できない
    mov     #-1, r0                 ! IOCS_UNKNOWN = 0xFFFFFFFF

iocs_done:
    lds.l   @r15+, macl
    lds.l   @r15+, mach
    lds.l   @r15+, pr
    mov.l   @r15+, r7
    mov.l   @r15+, r6
    mov.l   @r15+, r5
    mov.l   @r15+, r4
    mov.l   @r15+, r3
    mov.l   @r15+, r2
    mov.l   @r15+, r1
    rte
    nop

    .align 2
iocs_table_k: .long _iocs_table
iocs_size_k:  .long _iocs_table_size
