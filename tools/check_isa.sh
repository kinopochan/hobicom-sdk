#!/bin/sh
# check_isa.sh -- 出来たプログラムに、このコア (aquarius-dash 拡張の SH-2) で
# 動かない命令が入っていないかを調べる。build.sh が毎回呼ぶ。
#
#   tools/check_isa.sh prog.elf [prog.map]     (map の既定は prog.elf → prog.map)
#   HOBICOM_ISA_CHECK=warn tools/check_isa.sh …  … 見つけても失敗にしない
#
# 異常があれば終了コード 1 (warn なら 0)。elf / map が無ければ 2。
#
# ---- 見るもの -------------------------------------------------------------
#  1. 命令の名前が「SH-2 の全命令 + このコアの独自命令」にあるか
#     (-m3 で出る pref は 0xx3 の形なので、このコアの decode.v では
#      BSRF/BRAF として実行され、黙って暴走する)
#  2. objdump が知らない命令 (.word) は、独自命令の形だけを通す:
#       3nm1 DIVU / 3nm9 DIVS / 4n34 ROTLV / 4n35 ROTRV / 2nm3 CAS.L
#       4nmC SHAD / 4nmD SHLD   (-m2 の elf では objdump がこの 2 つも知らない)
#  3. ldc/stc の相手は sr・gbr・vbr、lds/sts の相手は mach・macl・pr だけ
#     (ssr・spc・rN_bank などは SH-3 のもの。名前だけ見ていると素通りする)
#  4. RTE の遅延スロットにスタックの push/pop (@Rn+ / @-Rn) が無いか
#     (このコアの RTE は SH-2 のまま PC と SR をスタックから読む。gcc は -m3 だと
#      ここに pop を置いてよいと判断する。gcc/config/sh/sh.md 500-512 行)
#
# ---- 命令として見る範囲 ---------------------------------------------------
# ddr3.ld は .rodata を .text の中に入れるので、objdump -d は文字列や表も
# 命令として逆アセンブルする。**map から .text* の入力セクションの範囲だけを
# 取り出し、そこだけを見る** (.rodata* / *fill* / 末尾の ALIGN の隙間は見ない)。
# .text* の中のリテラルプール (mov.l / mov.w の PC 相対の参照先) も除く。
#
# 2026-10-20 新設。元は jintori の check_isa.sh。そちらは許可リストを
# 「jintori の -m2 ビルドに出た命令」から作っていたので、.word を無条件に通し、
# ldc/stc の相手を見ず、objdump が表示しない rotlv を名前で探していた。
set -e

ELF="${1:-}"
if [ -z "$ELF" ]; then
    echo "usage: check_isa.sh prog.elf [prog.map]" >&2
    exit 2
fi
MAP="${2:-${ELF%.elf}.map}"
MODE="${HOBICOM_ISA_CHECK:-fail}"
for f in "$ELF" "$MAP"; do
    if [ ! -f "$f" ]; then
        echo "check_isa: $f が無い (map はリンク時に -Wl,-Map=… で作る)" >&2
        exit 2
    fi
done

set +e
sh-elf-objdump -d "$ELF" | awk -F'\t' -v mapfile="$MAP" -v elf="$ELF" '
function hex(h,   i, c, v) {
    h = tolower(h); sub(/^0x/, "", h); v = 0
    for (i = 1; i <= length(h); i++) {
        c = index("0123456789abcdef", substr(h, i, 1)) - 1
        if (c < 0) break
        v = v * 16 + c
    }
    return v
}
function addcode(name, a, s) {
    if (name ~ /^\.text/ && hex(s) > 0) { cs[nc] = hex(a); ce[nc] = hex(a) + hex(s); nc++ }
}
function incode(a,   i) {
    for (i = 0; i < nc; i++) if (a >= cs[i] && a < ce[i]) return 1
    return 0
}
function ng(i, why) {
    printf "NG  %s\t%s\t%s\t%s\n      -> %s\n", ad[i], by[i], mn[i], op[i], why
    bad++
}
BEGIN {
    # ---- map: .text 出力セクションの中の .text* 入力セクションだけを集める ----
    inmap = 0; intext = 0; pend = ""; nc = 0
    while ((getline line < mapfile) > 0) {
        if (line ~ /^Linker script and memory map/) { inmap = 1; continue }
        if (!inmap) continue
        if (line ~ /^\.[A-Za-z_]/) { split(line, f, /[ \t]+/); intext = (f[1] == ".text"); pend = ""; continue }
        if (!intext) continue
        n = split(line, f, /[ \t]+/)
        if (f[2] ~ /^\./) {
            if (n >= 4 && f[3] ~ /^0x/ && f[4] ~ /^0x/) addcode(f[2], f[3], f[4])
            else pend = f[2]
            continue
        }
        if (pend != "" && f[2] ~ /^0x/ && f[3] ~ /^0x/) addcode(pend, f[2], f[3])
        pend = ""
    }
    if (nc == 0) { print "check_isa: " mapfile " に .text の入力セクションが見つからない" > "/dev/stderr"; exit 2 }

    # SH-2 の全命令 (objdump の表記) + 独自命令の名前
    split("add addc addv and and.b bf bf.s bra braf bsr bsrf bt bt.s clrmac clrt " \
          "cmp/eq cmp/ge cmp/gt cmp/hi cmp/hs cmp/pl cmp/pz cmp/str div0s div0u div1 " \
          "dmuls.l dmulu.l dt exts.b exts.w extu.b extu.w jmp jsr ldc ldc.l lds lds.l " \
          "mac.l mac.w mov mov.b mov.l mov.w mova movt mul.l muls.w mulu.w neg negc nop " \
          "not or or.b rotcl rotcr rotl rotr rte rts sett shal shar shll shll16 shll2 " \
          "shll8 shlr shlr16 shlr2 shlr8 sleep stc stc.l sts sts.l sub subc subv swap.b " \
          "swap.w tas.b trapa tst tst.b xor xor.b xtrct " \
          "shad shld cas.l rotlv rotrv", w, " ")
    for (k in w) allow[w[k]] = 1
    split("pref ocbi ocbp ocbwb movca.l icbi prefi movli.l movco.l", w, " ")
    for (k in w) why0xx3[w[k]] = 1
    nl = 0; bad = 0
}
$1 ~ /^ *[0-9a-f]+:$/ {
    a = $1; gsub(/[ :]/, "", a)
    # 名前と相手はふつうタブ区切りだが、".word 0x3451" は空白区切りで $3 に入る
    m = $3; o = $4; sub(/^ +/, "", m); sub(/ +$/, "", m)
    if ((s = index(m, " ")) > 0) { o = substr(m, s + 1); m = substr(m, 1, s - 1) }
    ad[nl] = a; av[nl] = hex(a); by[nl] = $2; mn[nl] = m; op[nl] = o
    b = $2; gsub(/ /, "", b); hw[av[nl]] = hex(b)
    if ((m == "mov.l" || m == "mov.w") && o ~ /^[0-9a-f]+ </) {
        split(o, t, " "); p = hex(t[1])
        pool[p] = 1; if (m == "mov.l") pool[p + 2] = 1
    }
    nl++
}
END {
    if (nc == 0) exit 2
    # ---- switch のジャンプ表 (gcc の casesi) も .text の中のデータなので除く ----
    #   mova T,r0 / mov.b|mov.w @(r0,Rn),Rn / [extu.b|extu.w] / braf Rn (or add + jmp)
    # 飛び先 = (braf の番地 + 4) + 要素 (jmp の形は T + 要素)。表の終わりは
    # 「T より後ろの飛び先のうち一番近いもの」。決まらなければ何も除かない
    # (見逃すより誤検出に倒す)。
    ntab = 0
    for (i = 0; i < nl; i++) {
        if (mn[i] != "mova" || !incode(av[i])) continue
        split(op[i], t, " "); T = hex(t[1]); esz = 0; uns = 0; base = -1
        for (j = i + 1; j < nl && j <= i + 5; j++) {
            if (mn[j] == "mov.b" && op[j] ~ /^@\(r0,/) esz = 1
            else if (mn[j] == "mov.w" && op[j] ~ /^@\(r0,/) esz = 2
            else if (mn[j] == "extu.b" || mn[j] == "extu.w") uns = 1
            else if (mn[j] == "braf") { base = av[j] + 4; break }
            else if (mn[j] == "jmp")  { base = T; break }
        }
        if (esz == 0 || base < 0) continue
        mint = -1
        for (pos = T; (mint < 0 || pos < mint) && pos < T + 2048; pos += esz) {
            h = hw[pos - pos % 2]
            if (esz == 1) { v = (pos % 2 == 0) ? int(h / 256) : h % 256; if (!uns && v >= 128) v -= 256 }
            else          { v = h; if (!uns && v >= 32768) v -= 65536 }
            tg = base + v
            if (tg > T && (mint < 0 || tg < mint)) mint = tg
        }
        if (mint < 0) continue
        for (p = T; p < pos; p += 2) pool[p] = 1
        ntab++
    }

    prev_rte = 0; ncode = 0
    for (i = 0; i < nl; i++) {
        if (!incode(av[i]) || (av[i] in pool)) continue
        ncode++
        m = mn[i]; o = op[i]
        if (prev_rte && (o ~ /@-r[0-9]+|@r[0-9]+\+/))
            ng(i, "RTE の遅延スロットでスタックを push/pop している (このコアの RTE はスタックから PC/SR を読む)")
        prev_rte = (m == "rte")

        if (m == ".word") {
            v = tolower(o); sub(/^0x/, "", v)
            if      (v ~ /^3...$/ && v ~ /1$/)  cnt["divu (.word 3nm1)"]++
            else if (v ~ /^3...$/ && v ~ /9$/)  cnt["divs (.word 3nm9)"]++
            else if (v ~ /^4.34$/)              cnt["rotlv (.word 4n34)"]++
            else if (v ~ /^4.35$/)              cnt["rotrv (.word 4n35)"]++
            else if (v ~ /^2...$/ && v ~ /3$/)  cnt["cas.l (.word 2nm3)"]++
            else if (v ~ /^4...$/ && v ~ /c$/)  cnt["shad (.word 4nmC)"]++
            else if (v ~ /^4...$/ && v ~ /d$/)  cnt["shld (.word 4nmD)"]++
            else ng(i, "objdump が知らない命令で、このコアの独自命令の形でもない")
            continue
        }
        if (!(m in allow)) {
            if (m in why0xx3) ng(i, "0xx3 の形なので、このコアでは BSRF/BRAF として実行される (decode.v)")
            else              ng(i, "SH-2 の命令にも、このコアの独自命令にも無い")
            continue
        }
        if (m == "shad" || m == "shld" || m == "cas.l" || m == "rotlv" || m == "rotrv") cnt[m]++
        if (m ~ /^(ldc|stc|lds|sts)(\.l)?$/) {
            ok = (m ~ /^(ldc|stc)/) ? "sr gbr vbr" : "mach macl pr"
            n = split(o, t, /[,@+() -]+/)
            for (k = 1; k <= n; k++) {
                if (t[k] == "" || t[k] ~ /^r([0-9]|1[0-5])$/) continue
                if (index(" " ok " ", " " t[k] " ") == 0) { ng(i, m " の相手 " t[k] " は SH-2 に無い (使えるのは " ok ")"); break }
            }
        }
    }
    printf "check_isa: %s  命令 %d 個 (.text* の範囲 %d 個、ジャンプ表 %d 個)", elf, ncode, nc, ntab
    for (k in cnt) printf "  %s=%d", k, cnt[k]
    printf "\n"
    if (bad) { printf "check_isa: 異常 %d 件\n", bad; exit 1 }
    printf "check_isa: OK\n"
}'
rc=$?
set -e
if [ $rc -eq 1 ] && [ "$MODE" = "warn" ]; then
    echo "check_isa: HOBICOM_ISA_CHECK=warn なので失敗にしない" >&2
    exit 0
fi
exit $rc
