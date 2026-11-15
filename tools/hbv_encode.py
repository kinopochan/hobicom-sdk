#!/usr/bin/env python3
"""hbv_encode.py -- 動画を .hbv（草案 §3 の構造）へ符号化する実験グレードの実装。

  python3 tools/hbv_encode.py in.avi out.hbv [--w 320] [--h 240] [--fps N]
                              [--crop-only] [--limit N] [--loop] [--verify]

- 音声なし（ヘッダ PCM長 = 0）。再生側はフレーム timing を vblank カウンタ等で取る。
- フレームごとに方式2（SKIP/COPY/FILL, 草案 §4.3）で符号化。本体 >= 153600 なら
  方式0（無圧縮）へフォールバック（§8.5）。フレーム0は必ず方式0（キーフレーム）。
- 既定は全ビッグエンディアン（ヘッダ・索引表・制御ワード・リテラル）。SH-2 が
  ネイティブ読みでき、DMA が BE フレームバッファへ正しく落とす（草案 rev5 の決定。
  rev4 §3/§8.2 の「リトルエンディアン」はこのターゲットでは誤り）。
  --le で全リトルエンディアン（非 Betty ターゲット / rev4 忠実）。

--verify: 書いた .hbv を復号し直して原画（同じパイプライン）と全フレーム一致を確認。

入力が .hbv なら、それを復号したフレームを打ち直す（2026-10-20）。元動画が無くても
--max-run-words 等を変えて作り直せる。fps・ループフラグ・PCM は入力からそのまま引き継ぐ
（--pcm を付ければ差し替え）。--tol を付けなければ画素は完全に同じ。
"""
import argparse
import hashlib
import struct
import subprocess
import sys

import numpy as np

from avi2frames import cover_box, center_crop, to565, expand565, probe_size

NMAX = 16383
MERGE_SKIP = 4   # COPY に挟まれたこの語数以下の SKIP は COPY に吸収する（main で --merge-skip）
FILL_MIN = 4
MAGIC = b"HBV\0"
E = ">"   # バイトオーダー（">" ビッグエンディアン既定 / "<" リトル）
HDR_FMT = "4sHHHHHHIIIIIBBHIIII"
FLAG_PCM_CHUNKED = 0x2   # rev7: PCM を塊にしてフレームの間にも置いている（56: 塊表オフセット, 60: 塊数, 38: 塊のバイト数）
CHUNK_SEC = 1
# ストリーミングの規定（草案 rev7、betty hbv.h と同じ値）: 再生中 STREAM_KBPS で読める前提で、
# 先読み STREAM_PREROLL のまま最後まで一度も追い越されないこと。実機で再生中に読めた速さは
# 24fps 1578 / 20fps 1597KB/s（SD 2.27MB/s、fps にほぼよらない）で、その ~88%。
# 満たさなくても再生はできる（多めに先読みする）。
STREAM_KBPS = 1400
STREAM_PREROLL = 4 * 1024 * 1024


def stream_need(index, comp_total, interval_us, kbps=STREAM_KBPS):
    """再生側（hbv.c need_upto）と同じ計算: 読む速さ kbps で途中追い越しなしの先読み量（バイト）。
    フレーム n の終わり = 次のフレームの先頭（間の PCM の塊も含む、保守的）。"""
    starts = np.array([o & 0x7FFFFFFF for o in index], np.int64)
    ends = np.append(starts[1:], comp_total)
    t_us = np.arange(len(index), dtype=np.int64) * interval_us
    return int(max(0, (ends - t_us * kbps * 1024 // 1_000_000).max()))


def read_hbv_pcm(path):
    """入力 .hbv の (PCM バイト列, interval_us, flags)。ヘッダは BE 前提。"""
    data = open(path, "rb").read()
    hd = struct.unpack_from(">" + HDR_FMT, data, 0)
    flags, interval, pcm_off, pcm_len = hd[2], hd[7], hd[9], hd[10]
    return data[pcm_off:pcm_off + pcm_len], interval, flags


def source_frames(a, w, h):
    """入力から 565 フレーム列を出す。.hbv なら復号結果、それ以外は ffmpeg 経由。"""
    if a.infile.lower().endswith(".hbv"):
        frames, _meta = decode_hbv(a.infile, ">")
        return iter(frames[:a.limit] if a.limit else frames)
    return iter_frames(a.infile, w, h, a.fps, a.crop_only, a.limit)


def iter_frames(infile, w, h, fps, crop_only, limit):
    sw, sh = probe_size(infile)
    cmd = ["ffmpeg", "-v", "error", "-i", infile]
    if fps:
        cmd += ["-r", str(fps)]
    cmd += ["-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    fb = sw * sh * 3
    n = 0
    while True:
        buf = proc.stdout.read(fb)
        if len(buf) < fb:
            break
        arr = np.frombuffer(buf, np.uint8).reshape(sh, sw, 3)
        arr = center_crop(arr, w, h) if crop_only else cover_box(arr, w, h)
        yield to565(np.ascontiguousarray(arr)).ravel()
        n += 1
        if limit and n >= limit:
            break
    proc.stdout.close()
    if proc.poll() is None:
        proc.terminate()
    proc.wait()


def _segments(cur, prev):
    """(starts, lengths, seg_type) を返す。seg_type: 0=SKIP 1=FILL 2=COPY(未マージ)。"""
    n = cur.size
    same = cur == prev
    b = np.zeros(n, bool)
    b[0] = True
    b[1:] |= same[1:] != same[:-1]
    bd = ~same
    b[1:] |= (cur[1:] != cur[:-1]) & bd[1:] & bd[:-1]
    starts = np.flatnonzero(b)
    lengths = np.append(starts[1:], n) - starts
    seg_same = same[starts]
    seg_type = np.where(seg_same, 0, np.where(lengths >= FILL_MIN, 1, 2))
    return starts, lengths, seg_type


def enc_method2(cur, prev, max_run_words=None):
    """方式2の本体（方式フィールドを除く、END 込み）を (bytes, runs, max_run) で返す。
    runs = SKIP/COPY/FILL の制御ワード発行回数（= 再生側が発行するDMA回数）。
    max_run = 発行された中で最長の run 長（words）。

    実機調査の結論（2026-09-11）: ちらつきの原因は「run数（発行回数）」ではなく
    「1本のrunの長さ」。hbv.c の push_copy/push_fill は run長 n をそのまま
    DMA の幅（height=1）で渡すので、n が大きいほど1回のDMAがwishboneの`cyc`を
    長く握る。run数とrun長は実データで強い負の相関（-0.79。背景静止フレームは
    run数は少ないが1本が画面の何割にもなる巨大SKIPになりがちで、逆に細かい
    変化が散らばるフレームはrun数は多いが1本1本は短い）。
    なので `max_runs`（本数の閾値）は的外れで、`max_run_words` で**1本の長さ
    そのものを分割**するのが正しいレバー（NMAX=16383のバイナリ制約による分割と
    同じ仕組みを、もっと小さい上限で使うだけ。可逆・意味は変わらない）。"""
    cap = min(NMAX, max_run_words) if max_run_words else NMAX
    starts, lengths, seg_type = _segments(cur, prev)
    # COPY に挟まれた短い SKIP は COPY に吸収する（2026-10-20）。その画素は prev と同値なので
    # 表示は変わらない。再生側は 1 op ~1.75µs の CPU 律速（実機、DMA 待ちはほぼ 0）で、
    # 実写は中央値 2 語の細切れ run だらけなので op 数がそのままデコード時間になる。
    # 「COPY a / SKIP 1 / COPY b」= 6+2(a+b) バイトが「COPY a+1+b」= 4+2(a+b) になり、
    # 1 語ならバイトも減る。4 語で実写 60 秒の op -59%・バイト -2.8%（デコード 13.1→5.4ms 見込み）。
    if MERGE_SKIP and seg_type.size > 2:
        mid = seg_type[1:-1]
        m = (mid == 0) & (lengths[1:-1] <= MERGE_SKIP) & (seg_type[:-2] == 2) & (seg_type[2:] == 2)
        mid[m] = 2
    # 連続 COPY をマージ
    merge = seg_type == 2
    gb = np.zeros(seg_type.size, bool)
    gb[0] = True
    gb[1:] = ~(merge[1:] & merge[:-1])
    g_idx = np.flatnonzero(gb)
    g_type = seg_type[g_idx]
    g_start = starts[g_idx]
    g_wlen = np.add.reduceat(lengths, g_idx)

    out = bytearray()
    runs = 0
    max_run = 0
    for t, s, wl in zip(g_type.tolist(), g_start.tolist(), g_wlen.tolist()):
        pos, rem = s, wl
        if t == 0:      # SKIP
            while rem:
                k = min(rem, cap)
                out += struct.pack(E + "H", (0 << 14) | k)
                rem -= k
                runs += 1
                max_run = max(max_run, k)
        elif t == 1:    # FILL（区間内は同値）
            val = int(cur[s])
            while rem:
                k = min(rem, cap)
                out += struct.pack(E + "HH", (2 << 14) | k, val)
                rem -= k
                runs += 1
                max_run = max(max_run, k)
        else:           # COPY
            while rem:
                k = min(rem, cap)
                out += struct.pack(E + "H", (1 << 14) | k)
                out += cur[pos:pos + k].astype(E + "u2").tobytes()
                pos += k
                rem -= k
                runs += 1
                max_run = max(max_run, k)
    out += struct.pack(E + "H", (3 << 14))   # END
    return bytes(out), runs, max_run


def enc_intra(cur, max_run_words=None):
    """フレーム内RLEだけの自己完結キーフレーム（2026-09-14 追加）。
    前フレームと絶対に一致しない架空のprev（ビット反転）を渡して enc_method2 を
    呼ぶと、SKIPが1個も出ずCOPY/FILLだけになる＝前フレームに一切依存しない
    独立デコード可能なフレームができる（実データで無関係なprevでも再現一致を
    確認済み）。無圧縮(153,600B)よりずっと小さい（実測で最大9割減）ので、
    周期的にこれを挟めばシーク/追いつき用のエントリポイントがほぼ無料で作れる。
    方式フィールドは2のまま（実体はmethod2フォーマットなので）。"""
    fake_prev = cur ^ np.uint16(0xFFFF)
    body, runs, max_run = enc_method2(cur, fake_prev, max_run_words=max_run_words)
    return 2, b"\x02\x00" + body


def apply_tol(cur, prev, tol, w, h, block=8, bias=0.3):
    """近似一致の画素を prev の値に置き換える（--tol, 2026-10-20 追加）。
    非可逆圧縮済みの動画（実写 H.264 等）は静止部分でも画素がフレームごとに
    少し揺れて完全一致 SKIP が細切れになる。差が R/B ±tol, G ±2tol（G は 6bit）
    以内なら「変化なし」扱いにして SKIP を伸ばす。prev は原画ではなく
    デコーダが実際に表示している画面を渡すこと（でないと誤差が溜まって色が流れる）。

    画素ごとの判定だけだと、人物の周りの柔らかいグラデーション（にじみ・もや）が
    動くときの「1フレーム1段」のずれまでノイズ扱いで据え置かれ、単色っぽい壁の上に
    人の形のもやとして取り残される（videoplayback.mp4 フレーム169で確認）。
    ノイズは画素ごとに±ばらばら、もやの移動はまとまって同じ向きにずれるので、
    block x block ごとに符号付き平均差を見て、どれかの成分が bias 段を超えたら
    ブロックごと更新する。bias=0 でブロック判定なし（画素ごとのみ）。"""
    c = cur.astype(np.int32)     # int16 だと R>=16 で負になり 31 と 0 が「差1」に化ける
    p = prev.astype(np.int32)
    # G は 6bit なので半分にして R/B と同じ段の大きさにそろえる
    d = np.stack([(c >> 11) - (p >> 11),
                  (((c >> 5) & 63) - ((p >> 5) & 63)) / 2.0,
                  (c & 31) - (p & 31)])
    changed = (np.abs(d) > tol).any(0)
    if bias > 0:
        assert w % block == 0 and h % block == 0, "画面サイズが --tol-block で割り切れない"
        m = d.reshape(3, h // block, block, w // block, block).mean(axis=(2, 4))
        blk = (np.abs(m) > bias).any(0)
        changed |= np.repeat(np.repeat(blk, block, 0), block, 1).ravel()
    return np.where(changed, cur, prev)


def enc_frame(cur, prev, w, h, force_raw=False, max_runs=None, max_run_words=None,
             force_keyframe=False):
    words = w * h
    raw = cur.astype(E + "u2").tobytes()
    if prev is None or force_raw:
        return 0, b"\x00\x00" + raw          # フレーム0 = キーフレーム（force_rawなら全部）
    if force_keyframe:
        return enc_intra(cur, max_run_words=max_run_words)
    body, runs, _max_run = enc_method2(cur, prev, max_run_words=max_run_words)
    if len(body) >= words * 2:
        return 0, b"\x00\x00" + raw
    if max_runs is not None and runs > max_runs:
        return 0, b"\x00\x00" + raw          # DMA発行回数が多すぎる→方式0へ逃がす（非推奨、下記参照）
    return 2, b"\x02\x00" + body


def read_pcm_chunks(path):
    """rev7 の分散配置 PCM を塊表から読み集めて返す（無ければ None）。ヘッダは BE 前提。"""
    data = open(path, "rb").read()
    hd = struct.unpack_from(">" + HDR_FMT, data, 0)
    flags, pcm_len, chunk_bytes = hd[2], hd[10], hd[14]
    if not flags & FLAG_PCM_CHUNKED:
        return None
    ctbl_off, nchunks = struct.unpack_from(">II", data, 56)
    offs = struct.unpack_from(f">{nchunks}I", data, ctbl_off)
    out = bytearray()
    for k, o in enumerate(offs):
        n = min(chunk_bytes, pcm_len - k * chunk_bytes)
        out += data[o:o + n]
    return bytes(out)


def decode_hbv(path, endian=None):
    e = endian or E
    data = open(path, "rb").read()
    (magic, ver, flags, w, h, pixfmt, maxm, interval, nframes,
     pcm_off, pcm_len, pcm_rate, pcm_bits, pcm_ch, _rsv,
     idx_off, fs_off, uncomp, comp_total) = struct.unpack_from(e + HDR_FMT, data, 0)
    assert magic == MAGIC, "bad magic"
    words = w * h
    idx = struct.unpack_from(f"{e}{nframes}I", data, idx_off)
    frames = []
    prev = None
    for ent in idx:
        off = fs_off + (ent & 0x7FFFFFFF)
        method = struct.unpack_from(e + "H", data, off)[0]
        off += 2
        out = np.empty(words, np.uint16)
        if method == 0:
            out[:] = np.frombuffer(data, e + "u2", words, off)
        else:
            di = 0
            while True:
                c = struct.unpack_from(e + "H", data, off)[0]
                off += 2
                t, nn = c >> 14, c & 0x3FFF
                if t == 3:
                    break
                if t == 0:
                    out[di:di + nn] = prev[di:di + nn]
                elif t == 1:
                    out[di:di + nn] = np.frombuffer(data, e + "u2", nn, off)
                    off += nn * 2
                else:
                    out[di:di + nn] = struct.unpack_from(e + "H", data, off)[0]
                    off += 2
                di += nn
            assert di == words, f"frame {len(frames)}: di={di} != {words}"
        frames.append(out)
        prev = out
    return frames, dict(w=w, h=h, nframes=nframes, interval=interval, maxm=maxm,
                        comp_total=comp_total, flags=flags)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("infile")
    ap.add_argument("outfile")
    ap.add_argument("--w", type=int, default=320)
    ap.add_argument("--h", type=int, default=240)
    ap.add_argument("--fps", type=float, default=None)
    ap.add_argument("--crop-only", action="store_true")
    ap.add_argument("--limit", type=int, default=None)
    ap.add_argument("--loop", action="store_true", help="ループ再生フラグを立てる")
    ap.add_argument("--le", action="store_true", help="全リトルエンディアン（非 Betty 用）")
    ap.add_argument("--pcm", default=None, help="音声ファイル。16kHz mono s16be へ変換して埋め込む")
    ap.add_argument("--pcm-extra", type=float, default=0.0,
                    help="動画尺を超えて足す無音の秒数（既定 0 = 動画と同尺に合わせる）")
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("--force-raw", action="store_true",
                    help="実験用: 差分圧縮を使わず全フレーム方式0（無圧縮1発コピー）にする"
                         "（1フレームあたりのDMA発行回数を減らして帯域/粒度の切り分けをしたい時に使う）")
    ap.add_argument("--max-runs", type=int, default=None,
                    help="非推奨（2026-09-11実データで的外れと判明。run数とrun長は強い負の相関があり、"
                         "本数が少ないフレームほど1本が長くなりがちで、本数閾値では狙ったフレームに"
                         "掛からない。--max-run-words を使うこと）。"
                         "1フレームのrun数がこれを超えたら方式0（無圧縮）へ逃がす")
    ap.add_argument("--keyframe-interval", type=int, default=None,
                    help="N フレームごとに前フレーム非依存の独立キーフレームを挟む"
                         "（フレーム内RLE、enc_intra。前フレームに一切依存しないので"
                         "音に対して映像が遅れた時の追いつき/シークの足場になる）。"
                         "無圧縮よりずっと小さく、実測でコストはほぼゼロ〜わずかに得"
                         "（同じ内容の通常差分フレームより小さくなることすらある）。"
                         "索引表の最上位ビットを『単独デコード可』フラグとして使う"
                         "（現状どちらのデコーダも読んでいないので後方互換）。"
                         "30〜90（30fpsで1〜3秒）あたりが目安")
    ap.add_argument("--tol", type=int, default=0,
                    help="非可逆: 前フレーム（復号結果）との差が R/B ±tol, G ±2tol 以内の画素を"
                         "変化なし扱いにして SKIP を伸ばす（apply_tol）。実写の圧縮済み動画向け。"
                         "既定 0 = 可逆。キーフレーム（--keyframe-interval）では原画に戻るので"
                         "ゴーストはそこでリセットされる。1 が目安（2 以上は平坦な面がまだらになる）")
    ap.add_argument("--tol-block", type=int, default=8,
                    help="--tol のブロック判定の大きさ（画素）。既定 8")
    ap.add_argument("--tol-bias", type=float, default=0.3,
                    help="--tol のブロック判定: ブロック内の符号付き平均差がこの段数を超えたら"
                         "ブロックごと更新（動く人物の周りのもやが取り残されるのを防ぐ）。"
                         "0 で無効。既定 0.3（60秒実写で tol=1 単独より 2 割大きく、可逆の 7 割）")
    ap.add_argument("--stream", action="store_true",
                    help="rev7: PCM を 1 秒ずつの塊にしてフレームの間にも置く（ストリーミング再生用）。"
                         "先頭の PCM も残すので旧プレイヤーでもそのまま再生できる（+2%%程度）")
    ap.add_argument("--stream-lead", type=float, default=2.0,
                    help="--stream: 音の塊を映像より何秒先に置くか（既定 2.0）")
    ap.add_argument("--merge-skip", type=int, default=4,
                    help="COPY に挟まれたこの語数以下の SKIP を COPY に吸収する（可逆）。"
                         "再生側の op 数（＝デコード時間）を減らす。既定 4、0 で無効")
    ap.add_argument("--max-run-words", type=int, default=400,
                    help="1本のSKIP/COPY/FILLの長さ（words）をこれで打ち切って強制分割する。"
                         "hbv.cのpush_copy/push_fillはrun長nをそのままDMA幅(height=1)で渡すので、"
                         "nが大きいほど1回のDMAがwishboneのcycを長く握り、他レイヤのスキャンアウトが"
                         "待たされてちらつく（atrix RTL調査済み、静止背景の巨大SKIP1本などが主犯）。"
                         "可逆。既定 400（2026-10-20、video系のDDR3同時要求を4→15に広げた後に"
                         "実機の4レイヤ表示で80/100/128/160/200/256/400のちらつき無しを確認。"
                         "以前は80が必要だった）。0 で分割しない（NMAX=16383まで）")
    a = ap.parse_args()

    global E, MERGE_SKIP
    if a.le:
        E = "<"
    MERGE_SKIP = a.merge_skip

    w, h = a.w, a.h
    words = w * h
    interval_us = round(1_000_000 / (a.fps or 30.0))
    src_hbv = a.infile.lower().endswith(".hbv")
    if src_hbv:
        src_pcm, interval_us, src_flags = read_hbv_pcm(a.infile)
        a.loop = a.loop or bool(src_flags & 1)

    enc_frames = []          # (method, payload bytes, is_keyframe)
    shown = []               # --tol 時: デコーダが表示するはずのフレームの sha1（verify 用）
    prev = None
    for i, cur in enumerate(source_frames(a, w, h)):
        force_kf = bool(a.keyframe_interval) and i % a.keyframe_interval == 0
        if a.tol and prev is not None and not force_kf:
            cur = apply_tol(cur, prev, a.tol, w, h, a.tol_block, a.tol_bias)
        if a.tol:
            shown.append(hashlib.sha1(cur.tobytes()).digest())
        method, payload = enc_frame(cur, prev, w, h, force_raw=a.force_raw,
                                    max_runs=a.max_runs, max_run_words=a.max_run_words,
                                    force_keyframe=force_kf)
        # 方式0（無圧縮）フレームは元々前フレーム非依存＝キーフレーム扱い
        enc_frames.append((method, payload, force_kf or method == 0))
        prev = cur

    nframes = len(enc_frames)
    if nframes == 0:
        sys.exit("フレームが取れなかった")

    # PCM: 16kHz mono s16be。末尾を無音パディングして動画尺以上にする。
    PCM_RATE = 16000
    pcm = b""
    if a.pcm:
        raw = subprocess.run(
            ["ffmpeg", "-v", "error", "-i", a.pcm,
             "-ar", str(PCM_RATE), "-ac", "1", "-f", "s16be", "-"],
            capture_output=True, check=True,
        ).stdout
        vid_samples = round(nframes * interval_us * PCM_RATE / 1_000_000)
        want = vid_samples + PCM_RATE // 4 + round(a.pcm_extra * PCM_RATE)  # 動画尺 + 0.25s + 追加
        want += want & 1                              # 偶数サンプル = 32bit 語境界
        raw = raw[:want * 2]                          # 音声が動画より長ければ切る
        pcm = raw + b"\x00" * (want * 2 - len(raw))   # 短ければ無音パディング
    elif src_hbv:
        pcm = src_pcm                                 # 入力 .hbv の音声をそのまま

    pcm_off = 64 if pcm else 0
    idx_off = 64 + len(pcm)

    # PCM 分散配置（rev7、--stream）: 先頭の PCM はそのまま残し（旧プレイヤー互換）、
    # 同じ音を CHUNK_SEC 秒ずつの塊にしてフレームの間に挟む。塊 k（時刻 k*CHUNK_SEC から）は
    # 時刻 k*CHUNK_SEC - lead のフレームの直前に置くので、先頭から順に読むだけで音が映像より
    # lead 秒先に届く。フレームは索引表のオフセットで引くので、隙間があっても旧デコーダは読める。
    chunk_bytes = 0
    chunk_at = {}            # フレーム番号 -> その直前に置く塊番号のリスト（nframes = 末尾）
    if a.stream and pcm:
        chunk_bytes = PCM_RATE * 2 * CHUNK_SEC          # 16bit mono
        nchunks = -(-len(pcm) // chunk_bytes)
        dt = interval_us / 1_000_000
        for k in range(nchunks):
            f = int((k * CHUNK_SEC - a.stream_lead) // dt) if k * CHUNK_SEC > a.stream_lead else 0
            chunk_at.setdefault(min(max(f, 0), nframes), []).append(k)
    nchunks = sum(len(v) for v in chunk_at.values())
    ctbl_off = idx_off + nframes * 4 if nchunks else 0
    fs_off = idx_off + nframes * 4 + nchunks * 4
    chunk_offs = [0] * nchunks

    def put_chunks(f):
        for k in chunk_at.get(f, ()):
            chunk_offs[k] = fs_off + len(stream)
            stream.extend(pcm[k * chunk_bytes:(k + 1) * chunk_bytes])

    # フレーム列とインデックス
    stream = bytearray()
    index = []
    m0 = 0
    n_kf = 0
    for fi, (method, payload, is_kf) in enumerate(enc_frames):
        put_chunks(fi)
        # 索引表の最上位ビット = 「前フレーム非依存で単独デコード可能」フラグ
        # （キーフレーム。従来は方式0＝無圧縮のみだったが、2026-09-14 に
        # フレーム内RLEキーフレーム（enc_intra、方式は2のまま）を追加したので
        # そちらも立てる。このビットは現状どちらのデコーダも読んでいない
        # （方式はフレーム自身の2byteタグから読む）ので、将来のシーク/
        # 追いつき機能のためにここで意味を持たせておく）
        index.append(len(stream) | (0x80000000 if is_kf else 0))
        stream += payload
        if method == 0:
            m0 += 1
        if is_kf:
            n_kf += 1
    put_chunks(nframes)      # 動画より後ろの音（末尾の無音パディング分など）
    comp_total = len(stream)
    # 索引表のオフセットは 31bit（bit31 は単独デコード可フラグ）、実機の iocs_fs_read も位置が
    # 符号付き int なので、フレーム列（とファイル全体）は 2GB 未満でなければならない
    if fs_off + comp_total >= 0x80000000:
        sys.exit(f"エラー: ファイルが {(fs_off + comp_total) / 2**30:.2f}GB になり 2GB を超える"
                 f"（索引表 31bit / 実機の読み込み位置が int）。--fps を下げるか --tol を上げること")
    maxm = 0 if m0 == nframes else 2

    hdr = struct.pack(
        E + HDR_FMT,
        MAGIC, 1, (1 if a.loop else 0) | (FLAG_PCM_CHUNKED if nchunks else 0),
        w, h, 0, maxm,
        interval_us, nframes,
        pcm_off, len(pcm), (PCM_RATE if pcm else 0),
        (16 if pcm else 0), (1 if pcm else 0), chunk_bytes,   # bits / ch / 塊のバイト数
        idx_off, fs_off, words * 2, comp_total,
    )
    hdr += struct.pack(E + "II", ctbl_off, nchunks)
    assert len(hdr) == 64, len(hdr)

    with open(a.outfile, "wb") as f:
        f.write(hdr)
        f.write(pcm)
        f.write(struct.pack(f"{E}{nframes}I", *index))
        f.write(struct.pack(f"{E}{nchunks}I", *chunk_offs))
        f.write(stream)

    total = 64 + len(pcm) + nframes * 4 + nchunks * 4 + comp_total
    aud = (f"PCM {len(pcm)//2:,} samp ({len(pcm)/2/PCM_RATE:.1f}s) 16k/16/mono"
           if pcm else "音声なし")
    print(f"{a.outfile}: {nframes} フレーム  {w}x{h}  {1_000_000 / interval_us:.2f}fps  "
          f"{'loop ' if a.loop else ''}{aud}  {'LE' if a.le else 'BE'}")
    print(f"  方式0: {m0}   方式2: {nframes - m0}   キーフレーム(単独デコード可): {n_kf}")
    if nchunks:
        print(f"  PCM 分散配置: {nchunks} 塊 x {chunk_bytes} バイト（{CHUNK_SEC} 秒）、映像より {a.stream_lead} 秒先")
    if a.stream:
        need = stream_need(index, comp_total, interval_us)
        rate = comp_total / 1024 / (nframes * interval_us / 1e6)
        ok = need <= STREAM_PREROLL
        print(f"  ストリーミング規定（{STREAM_KBPS}KB/s で読める・先読み {STREAM_PREROLL >> 20}MB）: "
              f"{'OK' if ok else 'NG'}  必要な先読み {need / 1048576:.1f}MB  平均 {rate:.0f}KB/s")
        if not ok:
            print(f"    → 再生はできるが、開始前に約 {need / 1024 / STREAM_KBPS:.0f} 秒待つ。"
                  f"--fps を下げるか --tol を上げると規定に収まる")
    print(f"  ファイル {total:,} バイト   無圧縮比 {nframes * words * 2 / total:.2f}:1")
    print(f"  逐次展開 RAM = {comp_total + 3 * words * 2:,} バイト "
          f"({(comp_total + 3 * words * 2) / 1024 / 1024:.1f} MB)")

    if a.verify:
        dec, meta = decode_hbv(a.outfile, E)   # ストリームは持つが原画は再抽出で照合
        bad = 0
        first = None
        mse = []
        it = source_frames(a, w, h)
        for i, (d, s) in enumerate(zip(dec, it)):
            # --tol 時は原画とは一致しないので、エンコーダが想定した表示フレームと照合
            ok = (hashlib.sha1(d.tobytes()).digest() == shown[i]) if a.tol \
                else np.array_equal(d, s)
            if not ok:
                bad += 1
                if first is None:
                    first = i
            if a.tol:
                mse.append(np.mean((expand565(d).astype(np.float32)
                                    - expand565(s).astype(np.float32)) ** 2))
        if nchunks:
            if read_pcm_chunks(a.outfile) != pcm:
                print("  verify: 分散配置 PCM が先頭の PCM と一致しない")
                sys.exit(1)
            print(f"  verify: 分散配置 PCM {nchunks} 塊 先頭の PCM と一致 OK")
        if bad == 0:
            print(f"  verify: 全 {nframes} フレーム 往復一致 OK")
            if a.tol:
                psnr = 10 * np.log10(255 ** 2 / np.maximum(mse, 1e-9))
                print(f"  原画比 PSNR: 平均 {psnr.mean():.1f} dB  最小 {psnr.min():.1f} dB"
                      f"（フレーム {int(psnr.argmin())}）")
        else:
            print(f"  verify: {bad} フレーム不一致（最初 = {first}）")
            sys.exit(1)


if __name__ == "__main__":
    main()
