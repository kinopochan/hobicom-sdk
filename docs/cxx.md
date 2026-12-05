# C++

2 通りある。どちらも 2026-12-05 から。

| | 軽い C++ (既定) | ちゃんとした C++ (`HOBICOM_CXX=full`) |
|---|---|---|
| 使える物 | クラス・継承・virtual・テンプレート・new / delete・グローバルなコンストラクタ | 左に加えて例外・RTTI・STL (`<string>` `<map>` `<sstream>` `<iostream>` `<fstream>` …) |
| C ライブラリ | 無し (`-nostdlib -ffreestanding`。`libc_min.c` など) | newlib (`_sbrk` / `_write` などはプログラムが持つ。`lib/newlib_min.c` が最小の物) |
| g++ を作る | `tools/build-gxx.sh` (数分) | `tools/build-gxx.sh --full` (15〜20 分) |
| 大きさの目安 | 試験 (`tests/cxx/cxx_test.cpp`) で .SYS 2.6KB | 試験 (`tests/cxx/cxx_full_test.cpp`、iostream も使う) で .SYS 808KB |
| `main` | `extern "C" void main(void)` | `int main()` (ホスト付きなので `int`。戻らない) |

軽い C++ は hobicom-abuse (Abuse) から移した物。ちゃんとした C++ は hobicom-os-ukagaka (spore、Parasol) のため。

## 軽い C++ の使い方

1. g++ を作る (1 度だけ。40 並列で数分)

   ```
   <SDK>/tools/build-gxx.sh
   ```

   Ubuntu の `gcc-sh-elf` は C だけなので、同じ版 (13.2.0) の GCC のソースから cc1plus と g++ の入口だけを作り、
   `<SDK>/toolchain/install/` に入れる (git には入れない)。libgcc と newlib は Ubuntu の物を借りるので、
   **`sh-elf-gcc` の版が 13.2.0 でないと止まる。** Ubuntu の版が上がったら、スクリプトの `V` を合わせ、
   `toolchain/` を消してから流し直す。

2. 組む

   ```
   <SDK>/build.sh prog prog.cpp [extra.c extra.cpp ...]
   ```

   `.cpp` / `.cc` / `.cxx` が 1 つでもあると C++ の経路になる (「経路: C++ …」と出る)。

3. **`main` の頭で `hb_run_ctors()` を呼ぶ。** crt0 はグローバルなオブジェクトのコンストラクタを呼ばない。

   ```cpp
   extern "C" void hb_run_ctors(void);
   extern "C" void main(void)
   {
       hb_run_ctors();
       ...
   }
   ```

   `main` は `extern "C"` にする (crt0 は C の名前 `_main` を呼ぶ)。

## build.sh の C++ の経路がすること

- C++ のファイルは `toolchain/install/bin/sh-elf-g++` (`HOBICOM_GXX` で変えられる) で、C と同じ
  `-m2 -mb -O2 -ffreestanding -Wall -Wextra -I <SDK>` に次を足して組む

  ```
  -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdinc++
  -isystem <SDK>/include/cxx -isystem /usr/sh-elf/include
  ```

- C (`.c`)・アセンブリ (`.S`) は今までどおり `sh-elf-gcc` で組む。g++ に `.c` を渡すと C++ として組んで
  しまうので、ファイルごとに `<出力名>.obj/` へ組み、最後に `sh-elf-gcc -nostdlib … -lgcc` でリンクする
- `lib/cxxrt.cpp` を自動でリンクする。同じ名前のファイルを追加ソースに渡すと、そちらを使う
- `HOBICOM_ISA` / `HOBICOM_OPT` / `HOBICOM_CHARSET` / `HOBICOM_SOFTLIB`、`fpu_hw.S` / `div_hw.S`、
  命令の検査 (`tools/check_isa.sh`) は C と同じ

C だけのプログラムは今までと同じ経路で、出来る `.SYS` も前と同じ (2026-12-05、examples の 5 本で `cmp`)。

## lib/cxxrt.cpp (実行時に要る物)

| 物 | 中身 |
|---|---|
| `operator new` / `new[]` / `delete` / `delete[]` (大きさ付きも) | `malloc` / `free` を呼ぶ。足りなければ `hb_cxx_fatal` |
| `__cxa_pure_virtual` | `hb_cxx_fatal("C++: pure virtual call")` |
| `__dso_handle` | 0 |
| `__cxa_atexit` (弱い) | 何も覚えない (main から戻らないので、グローバルなデストラクタは呼ばれない) |
| `hb_run_ctors()` | `.init_array` を前から、`.ctors` を後ろから呼ぶ。2 度目は何もしない |
| `hb_cxx_fatal(const char *)` (弱い) | UART1 に出して止まる。同じ名前で書けばそちらが使われる |

**newlib をつなぐプログラムは `cxxrt.cpp` を `-DHB_CXX_NEWLIB` で組む。** ここの `__cxa_atexit` を外し、
newlib の本物 (`exit()` でデストラクタを呼ぶ) を使う。弱い定義でもオブジェクトにあるとリンカはそちらを使い、
`libc.a` の物を引かないため。

**`malloc` / `free` はプログラムが用意する。** SDK の既定は newlib なし (`-nostdlib`) なので、
newlib をつなぐか、自前の物を書く。`new` を使わなければ要らない (リンクで名前が足りなくなるだけ)。
stdio や `abort` には頼らない。

### リンカスクリプトとの約束 (.X など、ddr3.ld 以外で使うとき)

`hb_run_ctors()` は次の 4 つの名前を見る。**C の名前**で書いてある。SH の ELF は C の名前の頭に `_` を
1 つ付けるので、リンカスクリプトでは `_` が 1 つ多い (`___ctors_start`)。

| C の名前 | リンカスクリプト | 囲む物 |
|---|---|---|
| `__init_array_start` / `__init_array_end` | `___init_array_start` / `___init_array_end` | `.init_array.*` (SORT) と `.init_array` |
| `__ctors_start` / `__ctors_end` | `___ctors_start` / `___ctors_end` | `.ctors.*` (SORT) と `.ctors` |

`ddr3.ld` の `.data` の頭がそのまま見本になる (`.fini_array` / `.dtors` も置くが呼ばない)。
GCC 13.2.0 の sh-elf は `.ctors` を使う (下の「確かめたこと」)。

## include/cxx/ (偽の C++ ヘッダ)

`-nostdinc++` と一緒に使う。`<cstring>` `<cstdio>` `<cstdlib>` `<cmath>` `<cstdint>` `<cstddef>` `<cstdarg>`
`<climits>` `<cctype>` は C のヘッダを読むだけ (**`std::` の名前は無い**。`std::memcpy` は書けないので
`memcpy` と書く)。`<new>` は置き場所を指定する new (placement new) だけ。

C のヘッダの関数の実体は、SDK の既定では無い (newlib をつながない限り)。`memcpy` などは `libc_min.c` を
リンクする。`-ffreestanding` は `-fno-builtin` を含むので、`strlen("abc")` のような物も呼び出しになる。

## ちゃんとした C++ (HOBICOM_CXX=full)

### 使い方

1. g++ を作る (1 度だけ。40 並列で 15〜20 分)

   ```
   <SDK>/tools/build-gxx.sh --full
   ```

   GCC 13.2.0 を丸ごと (libgcc / libsupc++ / libstdc++-v3 も) 組んで `<SDK>/toolchain/full/install/` に入れる。
   m2 のビッグエンディアンの 1 組だけ (`--with-cpu=m2 --with-multilib-list=`、`-print-multi-lib` が `.;` だけ)。
   スレッドなし (`--disable-threads`)、共有ライブラリなし、`--disable-libstdcxx-verbose` (terminate が型名を出さない分小さい)。
   C ライブラリは Ubuntu の newlib (`libnewlib-sh-elf-dev` の m2 の物) を `toolchain/full/install/sh-elf/` に写して使う。
   libgcc は自前なので、Ubuntu の `sh-elf-gcc` と版を揃えなくてよい。

2. 組む

   ```
   HOBICOM_CXX=full <SDK>/build.sh prog prog.cpp <SDK>/lib/newlib_min.c [extra.c extra.cpp ...]
   ```

   - C も C++ も `toolchain/full/install/bin/` の `sh-elf-gcc` / `sh-elf-g++` で、`-ffreestanding` なしで組む
     (付けると libstdc++ が freestanding の分だけになる)。偽のヘッダ (`include/cxx/`) は使わない
   - `lib/cxxrt.cpp` を `-DHB_CXX_FULL` で組んで自動でリンクする。リンクは `sh-elf-g++ -nostartfiles`
     (`-lstdc++ -lm -lc -lgcc` は g++ が付ける。crt0 は SDK の `crt0_ddr3.S`)
   - `.SYS` には `.eh_frame` も入る (`-j .eh_frame`)

3. **`main` の頭で `hb_run_ctors()` を呼ぶ** (軽い C++ と同じ)。例外の表の登録もここでする

   ```cpp
   extern "C" void hb_run_ctors(void);
   int main()
   {
       hb_run_ctors();
       ...
       for (;;) { }
   }
   ```

### newlib とのつなぎ

newlib の `_sbrk` / `_write` / `_read` / `_open` / `_close` / `_lseek` / `_fstat` / `_isatty` / `_gettimeofday` /
`_times` / `_exit` / `_kill` / `_getpid` などはプログラムが持つ。`lib/newlib_min.c` は最小の物で、どれも弱い定義
(プログラムが同じ名前で書けばそちらが使われる)。

- `_sbrk`: ddr3.ld の `_stack_top` から `hw_mem_user_end()` まで
- `_write`: fd 1 / 2 を UART1 へ (`std::cout` / `printf` はここに来る)
- `_open`: いつも ENOENT。`std::ifstream` を使うなら `_open` / `_read` / `_lseek` / `_fstat` / `_close` を書く
  (IOCS の FS につなぐ見本は hobicom-abuse の `hobicom/syscalls.c`)
- `_gettimeofday` / `_times`: 1ms タイマー (IOCS_GETTICK)。`time()` は起動からの秒。`localtime()` は newlib の中で
  済む (TZ が無ければ UTC)

### 例外の表の登録 (crtbegin の代わり)

例外を投げると libgcc の巻き戻し (DWARF2、`_Unwind_RaiseException`) が `.eh_frame` から関数の表を探す。
表は前もって `__register_frame_info()` で libgcc に渡しておく。ふつうは crtbegin.o がするが、SDK の crt0 は
crtbegin を使わないので、**`hb_run_ctors()` が (コンストラクタより先に) 登録する** (`-DHB_CXX_FULL` のとき)。

- 表の始まり: リンカスクリプトの `___eh_frame_start` (C の名前 `__eh_frame_start`)
- 表の終わり: 0 の 1 語。`cxxrt.cpp` が `.eh_frame_end` 節に置くので、リンカスクリプトで `.eh_frame` の直後に並べる
  (crtend.o の `__FRAME_END__` の代わり)

```
    .eh_frame : {
        ___eh_frame_start = .;
        KEEP(*(.eh_frame))
        KEEP(*(.eh_frame_end))
    } > DDR3
```

`.gcc_except_table` (catch の表) は `.text` の中に置く (ddr3.ld は `.rodata*` の後ろ)。

### .X で使う (UKAGAKA.X など)

`ddr3.ld` と同じ物を、.X のリンカスクリプト (番地 0 でリンクして `mkx.py --relocatable`) に足せばよい。
**`mkx.py` は直さなくてよい** (下の「確かめたこと」)。

1. リンカスクリプトに足す物

   ```
   .text : {
       ...
       *(.rodata .rodata.*)
       *(.gcc_except_table .gcc_except_table.*)
       . = ALIGN(4);
   } > SDRAM

   .eh_frame : {
       ___eh_frame_start = .;
       KEEP(*(.eh_frame))
       KEEP(*(.eh_frame_end))
   } > SDRAM

   .data : {
       . = ALIGN(4);
       ___init_array_start = .;
       KEEP(*(SORT(.init_array.*)))
       KEEP(*(.init_array))
       ___init_array_end = .;
       ___ctors_start = .;
       KEEP(*(SORT(.ctors.*)))
       KEEP(*(.ctors))
       ___ctors_end = .;
       *(.data .data.*)
       ...
   } > SDRAM
   ```

   `.eh_frame` を `.text` と `.data` の間に置くのは、`objcopy -O binary` の中身に入れるため (NOLOAD の後ろに
   置くと入らない)。`.data.rel.ro` (vtable・typeinfo) は `.data.*` に入る

2. 組み方: `toolchain/full/install/bin/` の `sh-elf-gcc` / `sh-elf-g++` で、`-ffreestanding` なし。
   `lib/cxxrt.cpp` を `-DHB_CXX_FULL` で組む。リンクは `sh-elf-g++ -nostartfiles -T ukagaka.ld -Wl,--emit-relocs …`
   (Ubuntu の libgcc と混ぜない。g++ が自分の `-lstdc++ -lm -lc -lgcc` を付ける)。
   `-fno-threadsafe-statics` は要らない (スレッドなしの libsupc++ の `__cxa_guard_*` が使われる)
3. 起動してすぐ (置き直しの後) `hb_run_ctors()` を呼ぶ。表は置き直した番地で登録される

**置き直しについて:** `.eh_frame` の関数の番地は絶対番地 (DW_EH_PE_absptr) で書かれ、`--emit-relocs` で
R_SH_DIR32 として残る。mkx.py は載せる節の R_SH_DIR32 を全部拾うので、そのまま置き直される。
`.eh_frame` の残りは pc 相対 (R_SH_REL32、リンクの時に解けている) と、ld が消した項目の R_SH_NONE だけ。
`.gcc_except_table` の typeinfo への番地も R_SH_DIR32。

## 試験

```
tests/cxx_test.sh [作業用ディレクトリ]
```

ほびこんの QEMU で動かして、UART の最後の行を見る。

| 名前 | 中身 | 最後の行 |
|---|---|---|
| cxxtest | 軽い C++ (`tests/cxx/cxx_test.cpp` + `cxx_test_c.c`)。グローバルなコンストラクタ (順番も)、2 度目の `hb_run_ctors`、virtual、new / delete / new[] / delete[]、テンプレート、placement new、関数内の static、C のファイルが C として組まれること | `CXX OK` |
| cxxfull | ちゃんとした C++ (`tests/cxx/cxx_full_test.cpp` + `lib/newlib_min.c`)。例外 (派生クラスを基底で、デストラクタが走る、投げ直し、コンストラクタから、`int`、`std::out_of_range` / `stoi` などの標準の例外)、`dynamic_cast` / `typeid`、`string` / `vector` / `map` / `set` / `stack`、`istringstream` で字句解析、`ostringstream` + `iomanip`、`to_string` / `stoi`、`std::sqrt` / `std::gmtime` / `std::snprintf`、`std::cout`、グローバルな `string` / `map` | `CXX FULL OK` |
| cxxxrel | cxxfull と同じオブジェクトを番地 0 で `--emit-relocs` を付けてリンクし、`tests/xreloc_sim.py` で mkx.py と同じく R_SH_DIR32 だけを 0x2000_0000 へ置き直した物 (.X の真似) | `CXX FULL OK` |

cxxfull と cxxxrel は `toolchain/full/install/` があるときだけ。

## 確かめたこと (2026-12-05)

- `tests/cxx_test.sh` の 3 つが QEMU で通る (`-m2` と `HOBICOM_ISA=m3`)。`tools/check_isa.sh` も OK
  (libstdc++ / newlib / libgcc の中も含めて、このコアで動かない命令は無い)
- GCC 13.2.0 の sh-elf は、グローバルなコンストラクタを **`.ctors`** に置く (`.init_array` は空)。
  `hb_run_ctors` は両方を回すので、版が変わってもそのまま動く
- C だけのプログラムの `.SYS` は前と同じ (examples の hello / hello -m3 / fontdemo / textcon / hbvplay を `cmp`)。
  ddr3.ld に `.eh_frame` を足しても、C では libgcc の表が前と同じ場所に入るだけ (`.SYS` には入れない)
- cxxxrel の置き直し: R_SH_DIR32 が 17,617 か所 (うち `.eh_frame` 765、`.data` 321)。`.eh_frame` の他は
  R_SH_REL32 3,466 と R_SH_NONE 82。mkx.py が捨てる種類の絶対番地は無い
- cxxfull の大きさ: text 825KB / data 2.7KB / bss 39KB。iostream (locale) が大きい。libc (newlib) 82KB、libgcc 26KB
- 実機では未確認。ファイル (`std::ifstream`) は `_open` などを書いていないので試していない

## 経緯

- 元は hobicom-abuse (`tools/build-gxx.sh`、`hobicom/hb_cxxrt.cpp`、`hobicom/include/cxx/`、`hobicom/abuse.ld`)。
  詳しい経緯は hobicom-abuse の `docs/feasibility.md` の「C++」の節
- 移すときに変えたこと: `cxxrt.cpp` が stdio と `abort` を使わない (`hb_cxx_fatal`)、`__cxa_atexit` を持つ、
  `hb_run_ctors` が `.init_array` も回す・2 度呼んでもよい、`build-gxx.sh` が版を照らし合わせる
