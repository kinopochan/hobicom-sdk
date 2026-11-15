#!/bin/sh
# check_isa_test.sh -- check_isa.sh 自体の試験。check_isa.sh を変えたら回す。
#
#   試験 1  SH-2 の全命令 + 独自命令。.rodata には命令に見えると危ない値を置く
#           → -m2 / -m3 のどちらでも異常 0 (.rodata を見ていないことの確認も兼ねる)
#   試験 2  危ない命令を 1 つずつ → 期待した番地 (ラベル bad_*) がちょうど全部 NG
#
# 終了コード 0 = 両方とおった。
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$(cd "$HERE/.." && pwd)"
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
fail=0

cat > "$W/good.S" <<'EOF'
        .text
        .global _start
_start:
        add r1,r2
        add #1,r2
        addc r1,r2
        addv r1,r2
        and r1,r2
        and #1,r0
        and.b #1,@(r0,gbr)
        bf 1f
        bf/s 1f
        nop
        bra 1f
        nop
        braf r1
        nop
        bsr 1f
        nop
        bsrf r1
        nop
        bt 1f
        bt/s 1f
        nop
1:      clrmac
        clrt
        cmp/eq r1,r2
        cmp/eq #1,r0
        cmp/ge r1,r2
        cmp/gt r1,r2
        cmp/hi r1,r2
        cmp/hs r1,r2
        cmp/pl r1
        cmp/pz r1
        cmp/str r1,r2
        div0s r1,r2
        div0u
        div1 r1,r2
        dmuls.l r1,r2
        dmulu.l r1,r2
        dt r1
        exts.b r1,r2
        exts.w r1,r2
        extu.b r1,r2
        extu.w r1,r2
        jmp @r1
        nop
        jsr @r1
        nop
        ldc r1,sr
        ldc r1,gbr
        ldc r1,vbr
        ldc.l @r1+,sr
        ldc.l @r1+,gbr
        ldc.l @r1+,vbr
        lds r1,mach
        lds r1,macl
        lds r1,pr
        lds.l @r1+,mach
        lds.l @r1+,macl
        lds.l @r1+,pr
        mac.l @r1+,@r2+
        mac.w @r1+,@r2+
        mov r1,r2
        mov #1,r2
        mov.b r1,@r2
        mov.w r1,@r2
        mov.l r1,@r2
        mov.l @(4,r1),r2
        mov.b @(r0,r1),r2
        mov.l @(4,gbr),r0
        mov.l 2f,r1
        mov.w 3f,r1
        mova 2f,r0
        movt r1
        mul.l r1,r2
        muls.w r1,r2
        mulu.w r1,r2
        neg r1,r2
        negc r1,r2
        nop
        not r1,r2
        or r1,r2
        or #1,r0
        or.b #1,@(r0,gbr)
        rotcl r1
        rotcr r1
        rotl r1
        rotr r1
        rte
        nop
        rts
        nop
        sett
        shal r1
        shar r1
        shll r1
        shll16 r1
        shll2 r1
        shll8 r1
        shlr r1
        shlr16 r1
        shlr2 r1
        shlr8 r1
        sleep
        stc sr,r1
        stc gbr,r1
        stc vbr,r1
        stc.l sr,@-r1
        stc.l gbr,@-r1
        stc.l vbr,@-r1
        sts mach,r1
        sts macl,r1
        sts pr,r1
        sts.l mach,@-r1
        sts.l macl,@-r1
        sts.l pr,@-r1
        sub r1,r2
        subc r1,r2
        subv r1,r2
        swap.b r1,r2
        swap.w r1,r2
        tas.b @r1
        trapa #32
        tst r1,r2
        tst #1,r0
        tst.b #1,@(r0,gbr)
        xor r1,r2
        xor #1,r0
        xor.b #1,@(r0,gbr)
        xtrct r1,r2
        ! このコアの独自命令
        .word 0x3451            ! divu r5,r4
        .word 0x3459            ! divs r5,r4
        .word 0x4134            ! rotlv r0,r1
        .word 0x4135            ! rotrv r0,r1
        .word 0x2123            ! cas.l r2,r1,@r0
        .word 0x412c            ! shad r2,r1
        .word 0x412d            ! shld r2,r1
        ! リテラルプール (命令として見えても除く)
3:      .word 0x0183            ! pref @r1 に見える値
        .align 2
2:      .long 0x413e0048        ! ldc r1,ssr / clrs に見える値

        .section .rodata
        .word 0x0183, 0x413e, 0x0048, 0xffff, 0x4136
        .asciz "pref @r1 / ldc r1,ssr"
EOF

# bad_* の番地が NG になること。並びは番地順
cat > "$W/bad.S" <<'EOF'
        .text
        .global _start
_start:
        nop
bad_pref:   pref @r1
bad_ocbi:   .word 0x0193        ! ocbi @r1 (SH-4)。-m3 の objdump は知らない → .word
bad_ldtlb:  ldtlb
bad_clrs:   clrs
bad_ldc:    ldc r1,ssr
bad_stc:    stc spc,r1
bad_bank:   ldc r1,r0_bank
bad_unk:    .word 0x4136
bad_ffff:   .word 0xffff
        rte
bad_rte:    mov.l @r15+,r1
        ! gcc の casesi と同じ形のジャンプ表 (jintori の実物と同じ値)。
        ! 表の 6 バイトは除き (除かなければ 06 10 が .word で NG になる)、
        ! その直後の case の先頭 (危ない命令) は捕まえること
        .align 2
        mova tab,r0
        mov.b @(r0,r1),r1
        braf r1
        nop
tab:    .byte 6, 16, 6, 6, 6, 6
bad_case:   pref @r1
        nop
        nop
        nop
        nop
        rts
        nop
EOF

link() {   # link 出力 isa ソース
    sh-elf-gcc "-$2" -mb -nostdlib -Wl,--no-warn-rwx-segments -T "$SDK/ddr3.ld" \
        -Wl,-Map="$W/$1.map" -o "$W/$1.elf" "$3"
}

for isa in m2 m3; do
    link "good_$isa" "$isa" "$W/good.S"
    if out=$("$HERE/check_isa.sh" "$W/good_$isa.elf" 2>&1); then
        echo "試験1 ($isa): OK  $(echo "$out" | head -1 | sed 's/^check_isa: [^ ]*//')"
    else
        echo "試験1 ($isa): **NG** (異常 0 のはず)"; echo "$out"; fail=1
    fi
done

link bad m3 "$W/bad.S"
want=$(sh-elf-nm -n "$W/bad.elf" | awk '$3 ~ /^bad_/ { print $1 }' | tr '\n' ' ')
out=$("$HERE/check_isa.sh" "$W/bad.elf" 2>&1) && rc=0 || rc=$?
got=$(echo "$out" | awk '/^NG/ { print $2 }' | tr '\n' ' ')
if [ "$rc" = 1 ] && [ "$got" = "$want" ]; then
    echo "試験2: OK  NG $(echo "$got" | wc -w) 件、番地が全部一致"
else
    echo "試験2: **NG**  rc=$rc"; echo "  期待: $want"; echo "  実際: $got"; echo "$out"; fail=1
fi

out=$(HOBICOM_ISA_CHECK=warn "$HERE/check_isa.sh" "$W/bad.elf" 2>&1) && rc=0 || rc=$?
if [ "$rc" = 0 ]; then echo "warn: OK  (異常があっても終了コード 0)"
else echo "warn: **NG** rc=$rc"; fail=1; fi

exit $fail
