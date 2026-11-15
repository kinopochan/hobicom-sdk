#!/usr/bin/env python3
"""bdf2hfnt.py -- BDF (ビットマップフォント) を HFNT (lib/font.c が読む形) に変換する。

  python3 tools/bdf2hfnt.py in.bdf [in2.bdf ...] OUT.HFN   変換する (いくつかの BDF を 1 つに混ぜる)
  python3 tools/bdf2hfnt.py --dump OUT.HFN あいA            HFNT の字を # と . で表示する (確かめ用)

形は docs/text-draw.md §5 (HFNT 版 1)。要点:
  * 数はビッグエンディアン (SH-2 と同じ並び)
  * 番号の表 (u32、Unicode の小さい順) / 幅の表 (u8) / ドット
  * **どの字も同じ大きさの升目。** i 番目の字は ドットの位置 + i * height * rowbytes
  * ドットは 1 行 rowbytes バイト、左詰め (最初のバイトの MSB が左端)、上の行から

升目の高さは FONT_ASCENT + FONT_DESCENT (無ければ FONTBOUNDINGBOX の高さ)。
BDF は字ごとに置き位置 (BBX w h xoff yoff) を持つので、升目へ置き直す:
  升目の中の上端の行 = ascent - (yoff + h)、左端の列 = xoff
升目からはみ出す点は捨てて、何字はみ出したかを表示する (黙って捨てない)。
番号が -1 (Unicode の番号を持たない字) と制御文字 (0x00-0x1F / 0x7F-0x9F) は入れない。

---- いくつかの BDF を混ぜる (半角と全角が別のファイルのフォント、M+ など) ----
  * **高さとベースライン (ascent / descent) が全部同じこと**を確かめる。違えば止める
  * 同じ番号の字が別のファイルにあったら、**先に渡したファイルの字を採る** (採らなかった数を表示する)
  * 同じファイルの中で同じ番号が 2 つあるとき (M+ は JIS の 2 区と NEC の 13 区の記号が同じ
    Unicode に重なる): 形まで同じなら 1 つにまとめる。形が違えば止める

---- 番号を Unicode に直す (CHARSET_REGISTRY を見る) ----
  iso10646       そのまま
  iso8859 / 1    そのまま (0x20-0xFF は Unicode と同じ)
  jisx0201       0xA1-0xDF は半角カナ U+FF61-U+FF9F、0x5C は ¥ (U+00A5)、0x7E は ‾ (U+203E)、
                 ほかの 0x20-0x7F はそのまま。0x80 以上のそれ以外は入れない
  それ以外は止める
"""
import struct, sys

MAGIC = b"HFNT"
VERSION = 1
HDR = 32


def parse_bdf(path):
    ascent = descent = None
    bbox_h = None
    reg, enc = "", ""
    glyphs = []                     # (code, dwidth, bbw, bbh, bbx, bby, rows)
    with open(path, encoding="latin-1") as f:
        lines = iter(f.read().splitlines())
    for ln in lines:
        k = ln.split()
        if not k:
            continue
        if k[0] == "FONT_ASCENT":
            ascent = int(k[1])
        elif k[0] == "FONT_DESCENT":
            descent = int(k[1])
        elif k[0] == "FONTBOUNDINGBOX":
            bbox_h, bbox_y = int(k[2]), int(k[4])
        elif k[0] == "CHARSET_REGISTRY":
            reg = k[1].strip('"').lower()
        elif k[0] == "CHARSET_ENCODING":
            enc = k[1].strip('"')
        elif k[0] == "STARTCHAR":
            code = dw = None
            bb = (0, 0, 0, 0)
            rows = []
            for ln in lines:
                k = ln.split()
                if not k:
                    continue
                if k[0] == "ENCODING":
                    code = int(k[1])
                elif k[0] == "DWIDTH":
                    dw = int(k[1])
                elif k[0] == "BBX":
                    bb = tuple(int(v) for v in k[1:5])
                elif k[0] == "BITMAP":
                    for ln in lines:
                        if ln.strip() == "ENDCHAR":
                            break
                        rows.append(ln.strip())
                    break
            glyphs.append((code, dw, *bb, rows))
    if ascent is None or descent is None:
        # FONT_ASCENT / DESCENT が無いときは FONTBOUNDINGBOX から
        descent = -bbox_y
        ascent = bbox_h - descent
    return ascent, descent, reg, enc, glyphs


def to_unicode(reg, enc, code, path):
    """BDF の番号を Unicode に直す。入れない字は None"""
    if code is None or code < 0x20 or 0x7F <= code < 0xA0:
        return None
    if reg == "iso10646":
        return code
    if reg == "iso8859" and enc == "1":
        return code if code <= 0xFF else None
    if reg.startswith("jisx0201"):
        if 0xA1 <= code <= 0xDF:
            return code + (0xFF61 - 0xA1)
        if code == 0x5C:
            return 0x00A5
        if code == 0x7E:
            return 0x203E
        return code if code < 0x7F else None
    sys.exit(f"{path}: CHARSET_REGISTRY {reg!r} / ENCODING {enc!r} は直し方を知らない")


def convert(srcs, dst):
    glyphs, dup, shadow = [], 0, 0
    asc_desc = None
    for src in srcs:
        ascent, descent, reg, enc, gl = parse_bdf(src)
        if asc_desc is None:
            asc_desc = (ascent, descent)
        elif asc_desc != (ascent, descent):
            sys.exit(f"{src}: 高さ・ベースライン (上 {ascent} 下 {descent}) が "
                     f"{srcs[0]} (上 {asc_desc[0]} 下 {asc_desc[1]}) と違う")
        gl = [(to_unicode(reg, enc, g[0], src),) + g[1:] for g in gl]
        gl = sorted((g for g in gl if g[0] is not None), key=lambda g: g[0])
        # 同じファイルの中で同じ番号が 2 つ: 形まで同じなら 1 つにまとめる。違えば止める
        uniq = []
        for g in gl:
            if uniq and uniq[-1][0] == g[0]:
                if uniq[-1][1:] != g[1:]:
                    sys.exit(f"{src}: U+{g[0]:04X}: 同じ番号で形の違う字が 2 つある")
                dup += 1
                continue
            uniq.append(g)
        # 別のファイルと重なったら先に渡したほうを採る
        have = {g[0] for g in glyphs}
        shadow += sum(1 for g in uniq if g[0] in have)
        glyphs += [g for g in uniq if g[0] not in have]
    ascent, descent = asc_desc
    height = ascent + descent
    glyphs.sort(key=lambda g: g[0])
    codes = [g[0] for g in glyphs]

    maxw = max(max(g[1], g[4] + g[2]) for g in glyphs)   # 幅と、点の右端の大きいほう
    rowbytes = (maxw + 7) // 8
    cell = height * rowbytes
    clipped = 0
    bits = bytearray()
    for code, dw, bbw, bbh, bbx, bby, rows in glyphs:
        if dw is None or dw > 255:
            sys.exit(f"U+{code:04X}: 幅 {dw} は表 (u8) に入らない")
        g = bytearray(cell)
        top = ascent - (bby + bbh)
        rb = (bbw + 7) // 8                    # BDF の 1 行のバイト数
        lost = False
        for r, hx in enumerate(rows[:bbh]):
            v = int(hx, 16) >> (len(hx) * 4 - rb * 8) if hx else 0   # 余分な桁を落とす
            y = top + r
            for c in range(bbw):
                if not (v >> (rb * 8 - 1 - c)) & 1:
                    continue
                x = bbx + c
                if 0 <= y < height and 0 <= x < rowbytes * 8:
                    g[y * rowbytes + x // 8] |= 0x80 >> (x % 8)
                else:
                    lost = True
        clipped += lost
        bits += g

    n = len(glyphs)

    def align4(b):
        b += bytes(-len(b) % 4)

    out = bytearray(HDR)
    ofs_code = len(out)
    out += b"".join(struct.pack(">I", c) for c in codes)
    align4(out)
    ofs_wid = len(out)
    out += bytes(g[1] for g in glyphs)
    align4(out)
    ofs_bits = len(out)
    out += bits
    align4(out)
    struct.pack_into(">4sHBBIIIIII", out, 0, MAGIC, VERSION, height, rowbytes,
                     n, ofs_code, ofs_wid, ofs_bits, len(out), 0)
    with open(dst, "wb") as f:
        f.write(out)

    widths = {}
    for g in glyphs:
        widths[g[1]] = widths.get(g[1], 0) + 1
    print(f"{' + '.join(srcs)} -> {dst}: {len(out)} バイト、{n} 字、高さ {height} (上 {ascent} + 下 {descent})、"
          f"1 行 {rowbytes} バイト、幅 " + " / ".join(f"{w}: {c} 字" for w, c in sorted(widths.items())))
    print(f"  番号 U+{codes[0]:04X} .. U+{codes[-1]:04X}、升目からはみ出した字 {clipped}、"
          f"同じ番号・同じ形でまとめた字 {dup}、先のファイルと重なって採らなかった字 {shadow}")


def load(path):
    d = open(path, "rb").read()
    magic, ver, height, rowbytes, n, oc, ow, ob, size, _ = struct.unpack_from(">4sHBBIIIIII", d, 0)
    if magic != MAGIC or ver != VERSION or size != len(d):
        sys.exit(f"{path}: HFNT 版 {VERSION} ではない (識別子 {magic!r} 版 {ver} 大きさ {size} / {len(d)})")
    codes = list(struct.unpack_from(f">{n}I", d, oc))
    wid = d[ow:ow + n]
    cell = height * rowbytes
    return height, rowbytes, codes, wid, [d[ob + i * cell: ob + (i + 1) * cell] for i in range(n)]


def dump(path, text):
    height, rowbytes, codes, wid, glyphs = load(path)
    idx = {c: i for i, c in enumerate(codes)}
    for ch in text:
        i = idx.get(ord(ch))
        if i is None:
            print(f"U+{ord(ch):04X} {ch}: フォントに無い")
            continue
        print(f"U+{ord(ch):04X} {ch}: 幅 {wid[i]}")
        g = glyphs[i]
        for y in range(height):
            print("  " + "".join("#" if g[y * rowbytes + x // 8] & (0x80 >> (x % 8)) else "."
                                 for x in range(rowbytes * 8)))


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--dump":
        dump(sys.argv[2], sys.argv[3])
    elif len(sys.argv) >= 3 and sys.argv[1] != "--dump":
        convert(sys.argv[1:-1], sys.argv[-1])
    else:
        sys.exit(__doc__)
