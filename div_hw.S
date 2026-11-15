! div_hw.S -- HW DIVU/DIVS wrappers replacing libgcc soft division
!
! Link this BEFORE -lgcc to override __udivsi3 / __sdivsi3.
! In: r4 = dividend, r5 = divisor.  Out: r0.
!
! DIVU Rm,Rn = 3nm1 : unsigned Rn / Rm -> MACH=quotient, MACL=remainder
! DIVS Rm,Rn = 3nm9 : signed   Rn / Rm -> MACH=quotient, MACL=remainder
!   n = dividend (r4), m = divisor (r5)
!   -> DIVU r5,r4 = 0x3451,  DIVS r5,r4 = 0x3459
!
! IMPORTANT: __udivsi3 / __sdivsi3 are "sfuncs" in the SH GCC backend
! (sh.md: udivsi3_i1 / divsi3_i1), not ordinary calls.  The compiler
! assumes they clobber ONLY the registers listed below, and in particular
! NOT MACH/MACL.  A value can therefore be live in MACL across the call
! (e.g. "mul.l ... jsr @r1 ... sts macl").  DIVU/DIVS overwrite MACH/MACL,
! so they are saved and restored here using only the allowed scratch regs.
!
!   __udivsi3 (udivsi3_i1): may clobber r0(out), r1, r4, T, PR
!   __sdivsi3 (divsi3_i1) : may clobber r0(out), r1, r2, r3, T, PR
!                           (r4 and r5 must be preserved)

        .section .text
        .align 2

! unsigned __udivsi3(unsigned a, unsigned b)  ->  a / b
        .global ___udivsi3
___udivsi3:
        sts     macl, r0        ! save MACL
        sts     mach, r1        ! save MACH
        .word   0x3451          ! DIVU r5,r4 : MACH = r4 / r5
        sts     mach, r4        ! quotient (r4 may be clobbered here)
        lds     r0, macl        ! restore MACL
        lds     r1, mach        ! restore MACH
        rts
        mov     r4, r0          ! (delay slot) return quotient

! int __sdivsi3(int a, int b)  ->  a / b  (name used by SH GCC)
        .global ___sdivsi3
___sdivsi3:
        sts     macl, r2        ! save MACL
        sts     mach, r3        ! save MACH
        .word   0x3459          ! DIVS r5,r4 : MACH = r4 / r5
        sts     mach, r0        ! quotient
        lds     r2, macl        ! restore MACL
        rts
        lds     r3, mach        ! (delay slot) restore MACH

! The functions below are ordinary libcalls (MACH/MACL are call-clobbered
! in the default GCC ABI), so they need no save/restore.  SH GCC normally
! computes '%' as a - (a/b)*b via __sdivsi3/__udivsi3 + mul.l, so these may
! never be referenced; they are kept for code that calls them explicitly.
! NOTE: with -mrenesas / -mhitachi, MACH/MACL become call-saved and these
! would need the same save/restore as above.

! int __divsi3(int a, int b)  ->  a / b
        .global ___divsi3
___divsi3:
        .word   0x3459          ! DIVS r5,r4
        rts
        sts     mach, r0        ! (delay slot)

! unsigned __umodsi3(unsigned a, unsigned b)  ->  a % b
        .global ___umodsi3
___umodsi3:
        .word   0x3451          ! DIVU r5,r4
        rts
        sts     macl, r0        ! (delay slot)

! int __modsi3(int a, int b)  ->  a % b
        .global ___modsi3
___modsi3:
        .word   0x3459          ! DIVS r5,r4
        rts
        sts     macl, r0        ! (delay slot)
