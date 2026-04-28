# AICC — Artificial Intelligence C Compiler

**他の言語で読む:** [English](README.md) · [中文](README.zh.md) · [Français](README.fr.md) · [Deutsch](README.de.md) · [Español](README.es.md) · [Русский](README.ru.md) · 日本語 · [한국어](README.ko.md) · [العربية](README.ar.md)

`arm64-apple-darwin`(Apple Silicon の macOS)をターゲットとする小さな
C コンパイラで、ゼロから ~90 段階にわたって少しずつ積み上げて書かれ
ている。対応している C のサブセットは、aicc が**自分自身**をコンパ
イルできる程度に広く、しかも 2 世代の出力が 1 バイトまで一致する。

この処理系は人間の操縦者と AI アシスタントが共同で設計・実装した。
git コミット 1 つが 1 ステージ。名前の「AI」の由来はそこにある。

---

## クイックスタート

```sh
make                          # システムの cc で ./aicc をビルド
make test                     # 統合テスト実行
make selfhost                 # aicc で aicc を 2 回ビルドし直して比較
make verify                   # 受入フル: test + selfhost + stage2 test
make bench                    # 自己コンパイルを計測(デフォルト 20 回)
make compile_commands.json    # clangd / IDE 用のインデックスファイル生成
```

GitHub Actions は push / PR ごとに macOS arm64 で `make verify` を
回す([.github/workflows/ci.yml](.github/workflows/ci.yml) 参照)。

プログラムをコンパイルして実行する:

```sh
./aicc hello.c -o hello.s        # または ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

インラインモードでちょっと試す:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

システムヘッダの検索パスを `-I` で追加する:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

`-c` を渡すと aicc は生成したアセンブリをシステムの `as` に通して
そのまま Mach-O オブジェクトファイルを出力する:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` はプリプロセッサだけ動かして結果のトークン列を stdout に出す
(マクロ展開の確認に便利)。

依存ファイル出力は通常の `-M` 一式で対応:`-M` は `#include` で
引き込まれた全ファイルを列挙した Makefile ルールを出す、`-MM` は
そこからシステムヘッダを除く、`-MD` は普通にコンパイルしつつ横に
`.d` ファイルも書き出す。`-MF <file>` で出力先、`-MT <target>` で
ルールの target を差し替えられる。`make -include .d` での
インクリメンタルビルドに便利。

Makefile で頻出のフラグ `-std=`、`-Wall`/`-W…`、`-f…`、`-O…`、
`-g`、`-pipe`、`-pthread`、`-ansi`、`-pedantic`、`-m…`、`-L…`、
`-l…`、`-Wl,…`、`-S` は受理して黙って捨てる——既存ビルドスクリプ
トへそのまま差し込めるように。

`<file>` の位置で「`-`」を渡すと標準入力から読む。対称に、
`-o -` は結果を標準出力に書く。レスポンスファイルも対応:パスに
`@` を前置すると(例 `aicc @build.flags foo.c`)aicc がその
ファイルの中身を 1 行 1 引数で argv に挿入する。

---

## aicc がサポートするもの

### 型

| 分類 | 詳細 |
|---|---|
| スカラー | `void`、`char`(1 バイト)、`_Bool`(1)、`short`(2)、`int`(4)、`long`(8)、`float`(4)、`double`(8;`long double` もここに写像)。`<stdbool.h>` が `bool`/`true`/`false` を提供する。`3.14`、`1e6` は既定で `double`、`f`/`F` サフィックスで `float`。 |
| 派生型 | ポインタ、配列(多次元)、関数ポインタ |
| 集合型 | `struct` と `union`(タグ付き、前方宣言、`struct Cell { struct Cell *next; }` のような再帰定義も可。匿名の入れ子 `struct { ... };` / `union { ... };` に対応し、そのメンバは外側の集合から直接アクセスできる。ビットフィールド `int x:3;` / `unsigned x:4;` にも対応し、読み出しはシフト+符号拡張(符号あり)またはゼロ拡張(符号なし)、書き込みは格納ユニットの read-modify-write。末尾フレキシブル配列 `T xs[];` は `sizeof` に 0 バイトを加える) |
| 名前付き | `typedef`、`enum` |
| 修飾子 | `const`、`volatile`、`restrict`、`inline`、`_Noreturn`、`_Thread_local` / `__thread` / `thread_local`(TLS キーワードは受理するが普通の `static` に降格 — aicc はシングルスレッド)、`_Alignas`、`_Atomic` / `_Atomic(T)`(いずれも受理されるが振る舞いに影響なし — aicc はシングルスレッドなので atomic は通常の read/write に縮退する)。`signed` / `unsigned` は完全な unsigned 意味論:zero-extending load、`udiv`/`urem`、右シフトは `lsr`、比較は `lo`/`ls`/`hi`/`hs`。C の通常算術変換に従って拡幅される。GCC ダブルアンダースコア別名はどこでも受け付ける:`__const__`、`__volatile__` / `__volatile`、`__restrict__` / `__restrict`、`__signed__`、`__inline__` / `__inline`、`__extension__`(無視)。`asm` / `__asm__` 文は解析後に捨てる。 |
| 記憶クラス | `static`(ファイルスコープと関数スコープ)、`extern` |
| 型推論 | `auto`(C23)と `__auto_type`(GCC 拡張):型は初期化式から推論される。`typeof(初期化式)` と等価。初期化式は必須。 |
| 型指定子の組み合わせ | `long long`、`short int`、`int const` など(順序不問) |

### 演算子

`+ - * / %`、`== != < <= > >=`、`& | ^ << >>`、`&& ||`(短絡評価)、
`! ~`、単項 `+ -`、アドレス `&` と間接参照 `*`、前置/後置 `++`/`--`、
すべての複合代入(`+= -= *= /= %= &= |= ^= <<= >>=`)、コンマ演算
子、三項 `?:`、`sizeof(式)` と `sizeof(型)`、`_Alignof(式)` と `_Alignof(型)`(エイリアス: `alignof` / `__alignof__`)、`typeof(式)` と `typeof(型)`(宣言子
内で使える)、GCC の文式 `({ stmts; 式; })`、C スタイルキャスト
`(型)式`、`a.b`、`a->b`、`a[i]`。

### リテラル

整数リテラルは 10 進・`0x…` 16 進・`0…` 8 進・GCC 風 `0b…` 2 進、
`L`/`U` サフィックス付き(認識はするが種類は区別しない)。浮動小数
点リテラルは 10 進(`3.14`、`1e6`)と指数付き 16 進(`0x1.8p+2`);
`f`/`F` を付けると `float`。C23 の数字区切りは全ての数値リテラルで
有効——`1'000'000`、`0xff'ff'ff`、`0b1010'1010`、`1'500.0e-3`—
アポストロフィはトークナイズ時に取り除かれる。文字リテラル `'a'` は
`\a \b \t \n \v \f \r \0 \\ \' \"` といった定番のエスケープに対応。
文字列リテラル `"hello\n"` は匿名グローバルになる。隣接する文字列リ
テラルはトークナイズ時に連結される(`"ab" "cd"` → `"abcd"`)。
ワイド/Unicode 前置の各形式に対応:`L"…"` / `wchar_t` は
`int`(4 バイト)、`U"…"` / `char32_t` は `unsigned int`、
`u"…"` / `char16_t` は `unsigned short`(2 バイト)、`u8"…"` は
そのままナロー。各コードポイントは対応する幅のスロットに
リトルエンディアンで格納される。文字形式 `L'c'`、`U'c'`、`u'c'`、
`u8'c'` も同様に対応するコードポイントに評価される。

### 文

`if`/`else`、`while`、`do { ... } while (cond);`、`for`(C99 の
`for (int i = 0; …; )` 含む)、`switch`/`case`/`default`(`case` ラベルは任意
の定数式を受け付け、列挙子名も使える。GCC の範囲ラベル `case LO ... HI:`
も対応)、`break`、`continue`、ラベル
付き `goto`(前方参照は解決される)、`return`(値ありなし両方)、
ブロック `{ … }`、式文、空文。

GCC の labels-as-values にも対応:`&&label` でラベルへの `void *` を
取得、`goto *expr;` で間接ジャンプ——スレッド化インタプリタのディ
スパッチに便利。

### 宣言と初期化子

```c
int g = 42;                     // スカラー大域、コンパイル時評価
int arr[] = {1, 2, 3};          // サイズを推論する配列
int a[10] = {[5] = 42};         // 指定要素初期化子
char msg[] = "hello";           // 文字列リテラルから char 配列
char *tbl[] = {"a", "b", "c"};  // 文字列へのポインタ配列
struct Point p = {.y = 7, .x = 5};  // 構造体の指定初期化子
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // 複合リテラル(無名)
f(&(struct Point){5, 7});            // 複合リテラルのアドレス
```

ローカル宣言でも同じブレース形式(配列・構造体)が使える。構造体の
ブレース初期化はまず全メンバをゼロで埋めてから、指定された初期化を
当てる。ポインタ型・配列型の大域変数は `&var` や文字列リテラルで初
期化でき、適切なリロケーションが生成される。

`_Static_assert(expr, "msg");` はファイルスコープ/ブロックスコープ
どちらでも効く。式は解析時に評価され、0 なら
`error: static assertion failed: msg` を出してコンパイルを止める。
C23 のメッセージ省略形 `_Static_assert(expr);` および別名キーワード
`static_assert` も受け付ける。

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` は `ctrl` の型に合う
アームを選ぶ。マッチは型の kind + ポインタ/配列のベース型による構
造的比較。選ばれなかったアームも解析はされるが捨てられる。GCC 組み
込みの `__builtin_choose_expr(const_expr, then, else)` も同様だが、
コンパイル時の整数条件で選び、選ばれなかったアームは解析だけされて
型検査も評価もされない。

関数スコープの可変長配列(VLA)が使える:`T arr[n]` の `n` が実行
時の値なら、スタックに `sub sp, sp, サイズ`(16 バイト整列)で動的
確保し、関数終了時に `mov sp, x29` で自動的に解放される。aicc は
この宣言を `T *` のスロットに書き換え、文レベルの `ND_VLA_ALLOC`
で新しい `sp` をスロットに書き込む。`sizeof(arr)` はポインタサイズ
を返す(真の確保量ではない)というトレードオフはあるが、要素アク
セスやポインタ減衰は問題なく動く。`int f(int n, int a[n])` の
ような可変調整型(variably-modified)の仮引数も解析できる:先に
出た仮引数が仮引数リストのスコープに束縛されて後続の解析に使え
るようになり、配列型の仮引数(固定長・VLA とも)は C 標準どおり
出口で `T *` に減衰する。

属性指定子は GCC 流 `__attribute__((...))` と C23 / C++11 の
`[[name(...)]]` の両形式を受理する。ベンダーヘッダや現代の C23
コードが置きがちな位置すべて(宣言子の前、`struct`/`union` キー
ワードとタグの間、宣言子の後、`[[fallthrough]];` のような文位置)
で受け取る。多くは構文を消費して捨てるだけだが、struct 型の
`packed`(および `__packed__`)はメンバー間の padding を取り除き
struct のアラインメントを 1 に固定する。`aligned(N)`(および
`__aligned__(N)`)はアラインメント(つまり `sizeof`)を最低 N
まで引き上げる。タグの前と `}` の後の両位置とも認識する。

変数宣言に付いた `_Alignas(N)`(等価に `__attribute__((aligned(N)))`)
はその変数の格納アラインメントを実際に引き上げる:グローバルには
より強い `.p2align` が出力され、ローカルは N に切り上げたスタック
オフセットに配置される。`#pragma pack(N)`、`#pragma pack(push, N)`、
`#pragma pack(pop)`、`#pragma pack()` は以降の struct 定義に対する
メンバーアラインメントの上限として位置依存で効く。プリプロセッサが
同期マーカを token 列に挿入することで、各 struct はそのソース位置
で有効だった pack 値を拾う。

### 関数

定義、プロトタイプ宣言(`int f(int, int);`)、再帰呼び出しに対応。
最初の 8 引数は Darwin arm64 ABI どおり `x0`–`x7` に乗る。可変長引
数の呼び出し(たとえば `printf`)は Apple の規約で可変引数をスタッ
クに置く。だから `printf("%d\n", 42)` は本物の libc `printf` に到
達する。可変引数の受け側は組み込みの `va_list`/`va_start`/`va_arg`/
`va_end`(`<stdarg.h>` 経由)で扱える。

任意サイズの構造体を値渡し・値返しできる。AAPCS64 に沿って 2 系
統:≤ 16 バイトは 1〜2 個の連続汎用レジスタに(下位 8 バイト先)
分割して乗せ、戻り値側では呼び出し元が `x0`/`x1` を x29 相対スク
ラッチに退避する。> 16 バイトは「隠しポインタ」経路——呼び出し元
が引数を自分側バッファに memcpy してそのアドレスを普通のポインタ
引数として渡し、戻り値側は `x8` に渡した格納先バッファへ被呼び出
し側が `ret` 前に直接書き込む。

K&R 旧式の関数定義も受理する:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

仮引数リストは識別子の羅列で、型は `)` と `{` の間の宣言から拾う。
その宣言に出ていない名前は暗黙の `int` のまま。狭い整数型
(`char`、`short`)や `float` の引数も動作する——呼び出し側の
既定実引数昇格(char/short → int、float → double)でレジスタが
広い値を持ち、被呼び出し側が宣言した狭い型をそのレジスタから
読み戻す。

関数ポインタも端から端まで使える:
`int (*fp)(int, int) = add; fp(1, 2);`。関数ポインタの配列もできる。
複雑な宣言子も合成できる:`int (*p)[3]`(配列へのポインタ)、
`int *(*fp)(int *)`(ポインタを返す関数へのポインタ)、さらには
`int (*pick())[3]`(配列へのポインタを返す関数)まで、すべて
解析・実行できる。

### プリプロセッサ

`#include "file"` は取り込み元ファイルのディレクトリを基準に解決す
る。`#include <file>` はいくつかの検索パスを順に当たる(現在は同梱
の `include/` と、このリポジトリへの絶対パス 1 つ)。
`#define NAME 本体` でオブジェクト形式マクロを定義する。本体が空で
も「定義済み」と見なされる(だから include ガードが動く)。
`#define F(a, b) 本体` は関数マクロを定義する。呼び出し位置では括弧
の深さで引数を区切り、位置どおりに本体へ代入し、その結果を再度走査
してネストした展開も行う。パラメータリストの末尾に `...` を置くと
可変引数マクロになり、残りの実引数は `__VA_ARGS__` にまとまってその
まま転送できる。`__VA_OPT__(tokens)`（C23/GCC）は `__VA_ARGS__` が
非空のとき `tokens` に展開し、空のときは何も生成しない。可変引数が
0 個のときも末尾コンマなしで呼び出せる。`#undef`
はマクロを「未定義」に覆す。`#ifdef` / `#ifndef` / `#if`(完全な C
定数式:算術、比較、`&&`/`||`/`!`、ビット演算、シフト、三項、
`defined(X)` / `defined X`)/ `#elif` / `#else` / `#endif` はネス
トも正しく扱う。`#error` はメッセージ付きでコンパイルを中止する。
`#warning` は stderr に書いて続行する。`#pragma` は受理するが無視
する。マクロ置換は識別子単位。行末のバックスラッシュ+改行(`\`+改行)は
字句解析より先に取り除かれるので、複数行にわたる `#define` や長い
ソース行もそのまま動く。

組み込みの定義済みマクロがいくつか常に使える:`__FILE__`(現在の
ソースファイル名を文字列リテラルとして)、`__LINE__`(現在の行番号)、
`__COUNTER__`(展開ごとに増える整数)、`__DATE__`・`__TIME__`
(コンパイル時の日時文字列)、プラットフォームタグの `__APPLE__`、
`__aarch64__`、`__arm64__`、`__AICC__`、`__STDC__`、
`__STDC_HOSTED__`(いずれも `1`)、`__STDC_VERSION__`(`201112L`)、
そして LP64 のサイズマクロ `__SIZEOF_INT__`、`__SIZEOF_LONG__`、
`__SIZEOF_SHORT__`、`__SIZEOF_POINTER__`、`__SIZEOF_SIZE_T__`、
`__SIZEOF_PTRDIFF_T__`、`__LP64__`。

`_Pragma("...")` は解析のうえで捨てる(`#pragma` と同じ)。
`#pragma once` は効く——パスを記憶し、同じファイルの再度の
`#include` はスキップする。`#include_next` は受理して `#include`
として扱う。`#line N "file"` は以後のトークンの行番号 / ファイル
パスを書き換える(`__LINE__` / `__FILE__` と診断に効く)。C23 の
`#embed "file"` / `#embed <file>` は指定ファイルを生バイト列として
読み、カンマ区切りの整数リテラル列に展開する——
`static const unsigned char buf[] = { #embed "blob" };` のように
バイナリブロブを埋め込むのに便利。

`__has_include(<foo.h>)` は本物の `#include` と同じ探索パスを通っ
て `1` / `0` を返す。`__has_feature(...)` / `__has_builtin(...)` /
`__has_attribute(...)` は常に `0`。互換シムを portable 経路に
落とすため。C99 の `__func__` は現在関数名の匿名文字列リテラル
として展開。

GCC/clang の `__builtin_*` のうちいくつかは予定義マクロとして
登録してある:`__builtin_expect(e, v)` は `e` を返す、
`__builtin_unreachable()` は `(void)0` に展開、
`__builtin_constant_p(x)` と `__builtin_types_compatible_p(a, b)`
は常に `0`、`__builtin_offsetof(T, m)` は古典のヌルポインタ技法を
使う。ビット計数・ユーティリティ系の builtin もステートメント式マクロ
として提供される: `__builtin_popcount` / `__builtin_popcountl` /
`__builtin_popcountll`(セットビット数)、`__builtin_clz` /
`__builtin_clzl` / `__builtin_clzll`(先頭ゼロ)、`__builtin_ctz` /
`__builtin_ctzl` / `__builtin_ctzll`(末尾ゼロ)、`__builtin_ffs` /
`__builtin_ffsl` / `__builtin_ffsll`(最下位 1 ビット位置、1 始まり。
入力が 0 なら 0)、`__builtin_parity` / `__builtin_parityl` /
`__builtin_parityll`(popcount のパリティビット)、`__builtin_bswap16`
/ `__builtin_bswap32` / `__builtin_bswap64`(バイト逆順)、
`__builtin_abs` / `__builtin_labs` / `__builtin_llabs`(絶対値)。
C23 の `nullptr` も予定義マクロで `((void*)0)` に展開され、
`<stddef.h>` は `nullptr_t` を `void *` の typedef として提供する。

コマンドライン `-D name[=val]` / `-U name` はプリプロセッサが動き
出す前にマクロ表に書き込まれる — cc/gcc の規約と同じ。

マクロ本体では `#引数`(引数のソーステキストを C 文字列リテラルに
する)と `a ## b`(二つのトークンのテキストを連結して再字句解析
する)の両方が使える。

### 同梱ヘッダ

`include/` には libc を呼ぶコード向けの最低限のプロトタイプだけが
ある:

```
```

完全な C99 ヘッダではなく、aicc 自身のソースとテストヘルパーが実
際に使う関数/型だけを宣言してある。`stdin`/`stdout`/`stderr` は
Darwin の実体 `__stdinp`/`__stdoutp`/`__stderrp` へマクロ展開され、
動的リンカがそちらを解決する。
`stddef.h` はさらに `offsetof(T, m)` を提供している(古典的な
`&((T*)0)->m` 形式で、aicc がコード生成時に整数オフセットに畳み込む)。

---

## セルフホスティング

`make selfhost` で定番の 3 段階ブートストラップを再現できる:

```
stage-1 aicc ← cc     (システムコンパイラで aicc を起こす)
stage2/aicc  ← aicc   (aicc が自分のソースをコンパイル)
stage3/aicc  ← stage2/aicc
```

そして stage 2 と stage 3 のアセンブリを diff する。**1 バイトま
で一致する** — コンパイラ正当性の古典的な不動点条件だ。セルフホス
トで得た両バイナリも `AICC=./stage2/aicc ./test/test.sh` で 全
全テストを通す。

---

## aicc が**やらない**こと

- **関数**: `inline` なし、入れ子関数なし。
- **最適化**: レジスタアロケータなし——式はすべてスタックの
  push/pop を経由する。連続する `push(); pop(reg);` を
  `mov reg, x0` に畳む単一 peephole だけ動く。値はロード時に
  (符号 or ゼロ)拡張して 64 ビットに揃え、ストア時に切り詰める。
  コード量は多いが正しい。
- **デバッグ情報**: 行番号のみ(文ごとに `.file` / `.loc` を出力、
  システムの `as` が Mach-O の `__debug_line` に変換)。`lldb` の
  C 行ブレークポイントには十分。変数・型情報は出力しない。
- **エラーリカバリ**: ファイルスコープの宣言ごとに setjmp /
  longjmp を張り、エラー後も次の `;` / `}` 同期点まで飛ばして
  続行する。1 回の呼び出しで最大 20 個のエラーを集めてから
  あきらめる。粒度は粗い——ブロック内のエラーは囲みの宣言を
  丸ごと吐き出させる。`undefined variable` が出たときはスコープ
  内のバインディングを編集距離で走査し、近い候補があれば
  `did you mean '…'?` を付け足す。`-fdiagnostics-format=json` を
  付けると色付きのヘッダ/キャレットブロックの代わりに診断 1 件
  ごとに改行区切りの JSON オブジェクトを吐く——エディタ/IDE
  連携用。
- **診断**: エラーメッセージは `path:line:col: error: ...` 付きで、
  該当ソース行と `^` キャレットを付けて出す。stderr が TTY のとき
  は色を付ける(`NO_COLOR=1` で抑止可)。小さな警告フレームワークが
  入った(以下四つは `-Wall` 同梱):`-Wunused-variable` で一度も
  読まれない名前付きローカルを警告、`-Wshadow` で外側スコープと
  名前が被るローカル宣言を警告、`-Wreturn-type` で非 `void` 関数
  が `return` を一度も通らずに末尾に達した場合を警告(`main` は
  対象外)、`-Wformat` で `printf` / `fprintf` / `sprintf` /
  `snprintf` / `dprintf` のリテラル書式文字列に含まれる `%…` の
  数と可変引数の個数を突き合わせて不一致を警告。`-Wno-<name>` で
  個別に無効化、`-Werror` で警告をハードエラーに格上げ。`_` で
  始まる名前は対象外。

---

## プロジェクト構成

```
src/           aicc のソース(約 6000 行、.c 6 つ + aicc.h)
  aicc.h         共有宣言:Token / Type / Node / Obj / Relocation
  tokenize.c     字句解析、エスケープ、行頭(BOL)追跡
  preprocess.c   #include / #define / 条件付き、マクロ展開
  parse.c        再帰下降パーサ、型チェック、定数式評価
  type.c         Type ファクトリと add_type ウォーカ
  codegen.c      arm64 アセンブリ直接出力(中間表現なし)
  main.c         ドライバ:引数 → tokenize → preprocess → parse → codegen

include/         最小システムヘッダ
test/            統合テスト
  test.sh          assert / assert_raw / assert_file ドライバ
  driver.c         aicc でコンパイルしたテストが呼べるヘルパー
  programs/        end-to-end でコンパイルする完全な .c
docs/
  architecture.md  パイプラインの歩き方
CONTRIBUTING.md  ワークフロー + 3 つの受入ゲート
.github/
  workflows/ci.yml GitHub Actions: macOS arm64 で `make verify`
Makefile         `make`、`make test`、`make selfhost`、
                 `make verify`、`make compile_commands.json`、
                 `make clean`
```

---

## 開発履歴

aicc は約 ~90 個のインクリメンタルな git コミットで作られている。各
コミットは 1 つのテスト可能な機能(「ステージ」)を追加する。順序
はおおよそ:整数の `return` → 算術式 → 再帰下降パーサ → 制御フロー
→ 変数 → ポインタ → 配列 → 関数 → 型 → プリプロセッサ → セルフホ
スト。コミットメッセージにはそのステージで追加した内容が書かれ、
必要なら ABI / アセンブリ上のテクニックにも触れている。

一覧を見るには:

```sh
git log --oneline --reverse | head -60
```
