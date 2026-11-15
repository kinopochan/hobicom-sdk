! fpu_hw.S -- HW FPU wrappers replacing libgcc soft-float
!
! Link this BEFORE -lgcc to override the soft-float helpers.
! SH-2 ABI: args in r4, r5; return in r0
!
! FPU v2 register map (32-byte block)。
! **番地は I/O ブロック 0x0200_0060 (zero と同一。旧 0x5600_0000 から移設)。**
! **中身は 1 行も変えていない。**変えたのは末尾の .long だけ。
!   +0x00 OPA      (data1)
!   +0x04 OPB      (data2)
!   +0x08 OPC      (data3, FMA only)
!   +0x0C CTL      [3:0]=op, [6:4]=sub-op/rmode, [8]=fcvt unsigned
!   +0x10 RESULT   (bus-stall read)
!   +0x14 STATUS   (IEEE flags NV/DZ/OF/UF/NX)
!
! op encoding used here:
!    0 fadd  1 fsub  2 fmul  3 fdiv  4 fsqrt
!    5 fmadd 6 fmsub 7 fnmadd 8 fnmsub
!    9 fsgnj 10 fcmp 11 fmax 12 fclass
!   13 fcvt_i2f 14 fcvt_f2i

! **割り込みを止めて使う (2026-10-20)。** FPU のレジスタは 1 組しか無いので、
! OPA を書いてから RESULT を読むまでの間に割り込まれ、ハンドラの中でも float を
! 使うと、こちらの計算が化ける (ハンドラが OPA/OPB/CTL を書き換えるため)。
! その間だけ SR.IMASK を 15 にし、RESULT を読んだら SR ごと戻す。r3 を使う
! (libgcc の浮動小数の関数は普通の関数呼び出しなので r0-r7 は壊してよい)。
!
! sqrtf / fmaf / fminf / fmaxf は libm の名前なので .weak にしてある。
! 自分で定義すればそちらが使われる (二重定義にならない)。

!
! **-DFPU_NOLOCK で止めない版になる (2026-10-31)。** 割り込みのハンドラの中で float を
! 使わないなら外してよい (割り込み自体を使っていても、ハンドラが整数だけなら化けない)。
! 1 演算につき 5 命令減り、レイトレーシングで約 15% 速くなった。既定は止める (後から
! ハンドラに float を足すと、たまに化けるという見つけにくい壊れ方をするため)。

#ifndef FPU_NOLOCK
        .macro FPU_LOCK
        stc     sr, r3
        mov     r3, r0
        or      #0xF0, r0
        ldc     r0, sr
        .endm

        .macro FPU_UNLOCK
        ldc     r3, sr
        .endm
#else
        .macro FPU_LOCK
        .endm

        .macro FPU_UNLOCK
        .endm
#endif

        .section .text
        .align 2

! ================================================================
! Arithmetic  (op 0-3; rmode=0 = round-to-nearest-even)
! ================================================================

! float __addsf3(float a, float b)     -- op=0 (fadd)
        .global ___addsf3
___addsf3:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0, r0
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! float __subsf3(float a, float b)     -- op=1 (fsub)
        .global ___subsf3
___subsf3:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #1, r0
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! float __mulsf3(float a, float b)     -- op=2 (fmul)
        .global ___mulsf3
___mulsf3:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #2, r0
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! float __divsf3(float a, float b)     -- op=3 (fdiv)
        .global ___divsf3
___divsf3:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #3, r0
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! ================================================================
! Comparisons  (op=10 fcmp; sub 0=le, 1=lt, 2=eq)
!
! libgcc return semantics (GCC only checks the sign):
!   __ltsf2 : <0  iff a<b        (NaN returns +1)
!   __lesf2 : <=0 iff a<=b       (NaN returns +1)
!   __gtsf2 : >0  iff a>b        (NaN returns -1)
!   __gesf2 : >=0 iff a>=b       (NaN returns -1)
!   __eqsf2 : 0   iff a==b       (NaN returns nonzero)
!   __nesf2 : same as __eqsf2 in libgcc
!
! HW fcmp: RESULT[0] = 1 if predicate holds, else 0 (0 for NaN)
!
! __lt/__le: formula = 1 - 2*RESULT  →  1→-1, 0→+1
! __gt/__ge: swap operands (gt a,b == lt b,a), formula = 2*RESULT - 1
!            →  1→+1 (a>b / a>=b), 0→-1 (else or NaN)
! __eq     : RESULT XOR 1         →  1→0 (equal), 0→1 (ne or NaN)
! ================================================================

! int __ltsf2(float a, float b)
        .global ___ltsf2
___ltsf2:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0x1A, r0             ! op=10, sub=1 (lt)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        shll    r0
        mov     #1, r1
        sub     r0, r1
        mov     r1, r0
        rts
        nop

! int __lesf2(float a, float b)
        .global ___lesf2
___lesf2:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0x0A, r0             ! op=10, sub=0 (le)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        shll    r0
        mov     #1, r1
        sub     r0, r1
        mov     r1, r0
        rts
        nop

! int __gtsf2(float a, float b)  --  a>b  computed as b<a (operand swap)
        .global ___gtsf2
___gtsf2:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r5, @(0, r2)          ! OPA = b
        mov.l   r4, @(4, r2)          ! OPB = a
        mov     #0x1A, r0             ! op=10, sub=1 (lt)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        shll    r0
        add     #-1, r0
        rts
        nop

! int __gesf2(float a, float b)  --  a>=b computed as b<=a (operand swap)
        .global ___gesf2
___gesf2:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r5, @(0, r2)          ! OPA = b
        mov.l   r4, @(4, r2)          ! OPB = a
        mov     #0x0A, r0             ! op=10, sub=0 (le)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        shll    r0
        add     #-1, r0
        rts
        nop

! int __eqsf2(float a, float b) / __nesf2  -- libgcc: same semantics
        .global ___eqsf2
        .global ___nesf2
___eqsf2:
___nesf2:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0x2A, r0             ! op=10, sub=2 (eq)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        xor     #1, r0                ! 1 (equal) → 0, 0 (ne/NaN) → 1
        rts
        nop

! ================================================================
! 数値変換 (op=13 fcvt_i2f / op=14 fcvt_f2i)
!
! CTL encoding:
!   op 13 i2f:  CTL[3:0]=13(0xD), CTL[6:4]=rmode, CTL[8]=unsigned
!   op 14 f2i:  CTL[3:0]=14(0xE), CTL[6:4]=rmode, CTL[8]=unsigned
!     C の (int)f は RTZ (切り捨て) なので rmode=1
!     __float*sf の丸めは RNE (IEEE 既定、rmode=0)
!
! CTL[8]=1 の値は 0x100 以上 = 8-bit 即値に収まらないので
! リテラルプールから mov.l で load する。
! ================================================================

! float __floatsisf(int a)     -- op=13, rmode=0 (RNE), unsigned=0
        .global ___floatsisf
___floatsisf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)          ! OPA = a (int bits)
        mov     #0x0D, r0             ! CTL = op=13 (fcvt_i2f)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0         ! RESULT = float bits
        FPU_UNLOCK
        rts
        nop

! float __floatunsisf(unsigned int a)   -- op=13, unsigned=1
        .global ___floatunsisf
___floatunsisf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   .L_ctl_i2f_u, r0      ! CTL = 0x10D (op=13, unsigned=1)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! int __fixsfsi(float a)       -- op=14, rmode=1 (RTZ), unsigned=0
        .global ___fixsfsi
___fixsfsi:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)          ! OPA = a (float bits)
        mov     #0x1E, r0             ! CTL = op=14, sub=1 (RTZ)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0         ! RESULT = int
        FPU_UNLOCK
        rts
        nop

! unsigned int __fixunssfsi(float a)    -- op=14, rmode=1, unsigned=1
        .global ___fixunssfsi
___fixunssfsi:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   .L_ctl_f2i_u, r0      ! CTL = 0x11E (op=14, sub=1, unsigned=1)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! ================================================================
! sqrt  (op=4 fsqrt, rmode=0 = RNE)
!
! libgcc には無い (sqrtf は libm)。compiler は sqrtf() 呼びに対して
! _sqrtf シンボルを呼ぶので、ここで HW 実装を提供して直叩きを不要にする。
! cart 側は `float sqrtf(float);` を宣言して sqrtf() を呼ぶだけ。
! ================================================================

! float sqrtf(float a)         -- op=4 (fsqrt)
        .weak   _sqrtf
_sqrtf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)          ! OPA = a (float bits)
        mov     #4, r0               ! CTL = op=4 (fsqrt), rmode=0 (RNE)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0         ! RESULT = sqrt(a)
        FPU_UNLOCK
        rts
        nop

! ================================================================
! fmaf / fminf / fmaxf  (libm。compiler は呼び出しを残すので HW 実装を提供)
!   fmaf  : op=5 fmadd (A*B+C、単一丸め)。3 引数 a=r4 b=r5 c=r6。
!   fminf : op=11 fmax, sub=0 (min)。NaN は非 NaN 側を返す。
!   fmaxf : op=11 fmax, sub=1 (max)。
! cart 側は `float fmaf(float,float,float); float fminf(float,float);
!            float fmaxf(float,float);` を宣言して呼ぶだけ。
! ================================================================

! float fmaf(float a, float b, float c)   -- op=5 fmadd
        .weak   _fmaf
_fmaf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)          ! OPA = a
        mov.l   r5, @(4, r2)          ! OPB = b
        mov.l   r6, @(8, r2)          ! OPC = c
        mov     #5, r0               ! CTL = op=5 fmadd, rmode=0 (RNE)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! float fminf(float a, float b)           -- op=11 fmax, sub=0 (min)
        .weak   _fminf
_fminf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0x0B, r0            ! op=11, sub=0 (min)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

! float fmaxf(float a, float b)           -- op=11 fmax, sub=1 (max)
        .weak   _fmaxf
_fmaxf:
        mov.l   .L_fpu, r2
        FPU_LOCK
        mov.l   r4, @(0, r2)
        mov.l   r5, @(4, r2)
        mov     #0x1B, r0            ! op=11, sub=1 (max)
        mov.l   r0, @(12, r2)
        mov.l   @(16, r2), r0
        FPU_UNLOCK
        rts
        nop

        .align 2
.L_fpu:
        .long   0x02000060      ! FPU (I/O ブロック +0x60)
.L_ctl_i2f_u:
        .long   0x0000010D
.L_ctl_f2i_u:
        .long   0x0000011E
