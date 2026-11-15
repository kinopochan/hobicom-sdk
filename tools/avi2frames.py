#!/usr/bin/env python3
"""avi2frames.py -- 動画から HBV エンコーダ実験用のフレーム列を吐く。

  python3 tools/avi2frames.py in.avi out/ [--w 320] [--h 240]
                              [--fps N] [--raw] [--le] [--crop-only]
                              [--stats] [--limit N]

やること:
  1. ffmpeg で全フレームを decode（AVI / MP4 など ffmpeg が読めれば何でも。
     音声は無視）
  2. アスペクト比を保って target サイズに *カバー* リサイズ（縮小は面積平均
     = Image.BOX。草案 §8.3。Lanczos はエッジにリンギングを作り run を刻む）
     → 中央クロップ。--crop-only ならリサイズせず中央を素で切り出す
  3. RGB565 へ単純ビット落とし。**ディザ無し・丸め無し**（草案 §8.2）。
     同じ入力が常に同じ出力になる決定性だけが大事
  4. out/NNNN.png（565 量子化済みを PNG で保存＝エンコーダが食う絵そのもの）
     --raw なら out/NNNN.bin も（幅×高さ RGB565、1画素2バイト、ヘッダ無し、
     行優先。既定はビッグエンディアン=上位バイト先で Betty フレームバッファ
     と同じ並び。--le でリトル）

--stats: フレームごとに「前フレームと一致した画素の％」を出す（草案 §9.1 の
         skip%。MMD 由来なら静止区間が 100.0 に張り付くはず）
"""
import argparse
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def probe_size(path):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=width,height", "-of", "csv=p=0:s=x", str(path)],
        capture_output=True, text=True, check=True,
    ).stdout.strip()
    w, h = out.split("x")
    return int(w), int(h)


def cover_box(arr, tw, th):
    """アスペクト保持でカバー→中央クロップ。縮小は BOX（面積平均）。"""
    img = Image.fromarray(arr)
    sw, sh = img.size
    scale = max(tw / sw, th / sh)
    nw, nh = max(tw, round(sw * scale)), max(th, round(sh * scale))
    if (nw, nh) != (sw, sh):
        img = img.resize((nw, nh), Image.BOX)
    left, top = (nw - tw) // 2, (nh - th) // 2
    return np.asarray(img.crop((left, top, left + tw, top + th)))


def center_crop(arr, tw, th):
    sh, sw = arr.shape[:2]
    if sw < tw or sh < th:
        sys.exit(f"--crop-only: 元サイズ {sw}x{sh} が target {tw}x{th} より小さい")
    left, top = (sw - tw) // 2, (sh - th) // 2
    return arr[top:top + th, left:left + tw]


def to565(px):
    """px: (H, W, 3) uint8 -> (H, W) uint16。単純ビット落とし、ディザ無し。"""
    r = (px[..., 0] >> 3).astype(np.uint16)
    g = (px[..., 1] >> 2).astype(np.uint16)
    b = (px[..., 2] >> 3).astype(np.uint16)
    return (r << 11) | (g << 5) | b


def expand565(v):
    """565 -> 888（高ビット詰めのみ、ビット複製なし）。プレビュー PNG 用。"""
    r = ((v >> 11) & 0x1F).astype(np.uint8) << 3
    g = ((v >> 5) & 0x3F).astype(np.uint8) << 2
    b = (v & 0x1F).astype(np.uint8) << 3
    return np.dstack([r, g, b])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("infile")
    ap.add_argument("outdir")
    ap.add_argument("--w", type=int, default=320)
    ap.add_argument("--h", type=int, default=240)
    ap.add_argument("--fps", type=float, default=None, help="出力フレームレート（既定: 元のまま）")
    ap.add_argument("--raw", action="store_true", help="NNNN.bin（生 RGB565）も出す")
    ap.add_argument("--le", action="store_true", help="raw をリトルエンディアンで（既定: ビッグ）")
    ap.add_argument("--crop-only", action="store_true", help="リサイズせず中央を素で切り出す")
    ap.add_argument("--stats", action="store_true", help="前フレームとの一致画素％を出す")
    ap.add_argument("--no-write", action="store_true", help="ファイルを書かず --stats のみ（プロファイル用）")
    ap.add_argument("--limit", type=int, default=None, help="先頭 N フレームだけ")
    a = ap.parse_args()

    if a.no_write:
        a.stats = True
    sw, sh = probe_size(a.infile)
    outdir = Path(a.outdir)
    if not a.no_write:
        outdir.mkdir(parents=True, exist_ok=True)

    cmd = ["ffmpeg", "-v", "error", "-i", str(a.infile)]
    if a.fps:
        cmd += ["-r", str(a.fps)]
    cmd += ["-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    frame_bytes = sw * sh * 3
    dtype = "<u2" if a.le else ">u2"
    prev = None
    skips = []
    n = 0
    total_px = a.w * a.h
    while True:
        buf = proc.stdout.read(frame_bytes)
        if len(buf) < frame_bytes:
            break
        arr = np.frombuffer(buf, np.uint8).reshape(sh, sw, 3)
        arr = center_crop(arr, a.w, a.h) if a.crop_only else cover_box(arr, a.w, a.h)
        v = to565(np.ascontiguousarray(arr))

        if not a.no_write:
            Image.fromarray(expand565(v)).save(outdir / f"{n:04d}.png")
            if a.raw:
                (outdir / f"{n:04d}.bin").write_bytes(v.astype(dtype).tobytes())
        if a.stats:
            if prev is not None:
                same = 100.0 * int(np.count_nonzero(v == prev)) / total_px
                skips.append(same)
                if not a.no_write:
                    print(f"{n:5d}  {same:6.2f}")
            prev = v

        n += 1
        if a.limit and n >= a.limit:
            break

    proc.stdout.close()
    if proc.poll() is None:
        proc.terminate()
    proc.wait()

    if not a.no_write:
        print(f"{n} frames -> {outdir}/  ({a.w}x{a.h}, RGB565{' LE' if a.le else ' BE'})")
    if skips:
        s = np.array(skips)
        print(f"\n{n} frames, skip% (前フレームと一致した画素の割合):")
        print(f"  完全一致(100.00): {int(np.count_nonzero(s == 100.0)):5d}  "
              f"({100.0 * np.count_nonzero(s == 100.0) / len(s):.1f}%)")
        for th in (99.9, 99.0, 95.0, 90.0):
            print(f"  >= {th:5.1f}       : {int(np.count_nonzero(s >= th)):5d}  "
                  f"({100.0 * np.count_nonzero(s >= th) / len(s):.1f}%)")
        print(f"  平均 {s.mean():.2f}   中央値 {np.median(s):.2f}   最小 {s.min():.2f}")


if __name__ == "__main__":
    main()
