# AICC — Artificial Intelligence C Compiler

**阅读语言:** [English](README.md) · 中文 · [Français](README.fr.md) · [Deutsch](README.de.md) · [Español](README.es.md) · [Русский](README.ru.md) · [日本語](README.ja.md) · [한국어](README.ko.md) · [العربية](README.ar.md)

一款面向 `arm64-apple-darwin`(Apple Silicon macOS)的小型 C 编译器,
从零写起,分 ~90 个递增阶段构建而成。aicc 支持的 C 子集已经够大,
足以**编译它自己**,且两代产物字节完全一致。

本编译器由人类主导与 AI 助手协作完成,每个阶段一个 git commit,这
就是名字里 "AI" 的由来。

---

## 快速开始

```sh
make                          # 用系统 cc 构建 ./aicc
make test                     # 跑集成测试套件
make selfhost                 # 用 aicc 重新编译 aicc 两次并对比两代产物
make verify                   # 完整验收:test + selfhost + 用 stage2 再跑一遍 test
make bench                    # 计时自编译(默认 20 次迭代)
make compile_commands.json    # 生成 clangd / IDE 需要的 compile_commands.json
```

GitHub Actions 在每次 push / PR 时跑 macOS arm64 上的 `make verify`
(见 [.github/workflows/ci.yml](.github/workflows/ci.yml))。

编译并运行一个程序:

```sh
./aicc hello.c -o hello.s        # 也可写 ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

用 `-e` 跑一段内联源码:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

用 `-I` 增加额外的系统头搜索路径:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

传 `-c` 会让 aicc 直接把生成的汇编交给系统 assembler,输出 Mach-O
目标文件:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` 只做预处理并把 token 流打印到 stdout(调试宏展开好用):

```sh
./aicc -E foo.c
```

依赖输出走常规的 `-M` 家族:`-M` 打印 Makefile 规则列出所有被
`#include` 拉进来的文件;`-MM` 去掉系统头;`-MD` 正常编译的同时
还写一个 `.d` 文件。`-MF <file>` 指定输出路径,`-MT <target>` 改
规则目标。接到 `make -include .d` 就能做增量构建。

常见的 Makefile 选项 `-std=`、`-Wall`/`-W…`、`-f…`、`-O…`、`-g`、
`-pipe`、`-pthread`、`-ansi`、`-pedantic`、`-m…`、`-L…`、`-l…`、
`-Wl,…`、`-S` 都被接受并悄悄丢弃,这样可以直接丢进现有构建脚本。

`<file>` 位置传 "`-`" 可从 stdin 读取源码。对称地,`-o -` 会把
结果写到 stdout。响应文件也支持:参数前加 `@`(比如
`aicc @build.flags foo.c`)aicc 会把该文件内容按每行一个参数的
方式拼接到 argv 里。

---

## aicc 支持的功能

### 类型

| 类别 | 具体 |
|---|---|
| 标量 | `void`、`char`(1 字节)、`_Bool`(1)、`short`(2)、`int`(4)、`long`(8)、`float`(4)、`double`(8;`long double` 也映射到这里)。`<stdbool.h>` 提供 `bool`/`true`/`false`。`3.14`、`1e6` 这样的浮点字面量默认是 `double`,加 `f`/`F` 后缀则是 `float`。 |
| 派生类型 | 指针、数组(多维)、函数指针 |
| 聚合类型 | `struct` 与 `union`(带 tag、前向声明,支持 `struct Cell { struct Cell *next; }` 这类递归定义;允许匿名嵌套的 `struct { ... };` / `union { ... };`,其成员可直接在外层聚合上访问;位域 `int x:3;` / `unsigned x:4;`——读取走移位+符号扩展(有符号)或零扩展(无符号),写入走对包含存储单元的 read-modify-write;尾部柔性数组 `T xs[];`,对 `sizeof` 贡献 0 字节) |
| 具名类型 | `typedef`、`enum` |
| 限定符 | `const`、`volatile`、`restrict`、`inline`、`_Noreturn`、`_Thread_local` / `__thread` / `thread_local`(TLS 关键字均接受,降级为普通 static——aicc 是单线程的)、`_Alignas`、`_Atomic` / `_Atomic(T)`(全部接受但无行为影响——aicc 是单线程的,原子操作退化为普通读写);`signed` / `unsigned` 有完整的无符号语义:load 零扩展、`udiv`/`urem`、右移用 `lsr`、比较用 `lo`/`ls`/`hi`/`hs`,按 C 的 usual arithmetic conversions 参与提升。GCC 双下划线别名在任何位置均可接受:`__const__`、`__volatile__` / `__volatile`、`__restrict__` / `__restrict`、`__signed__`、`__inline__` / `__inline`、`__extension__`(静默消耗)。`asm` / `__asm__` 语句被解析后丢弃。 |
| 存储类 | `static`(文件和函数作用域)、`extern` |
| 类型推断 | `auto`(C23)与 `__auto_type`(GCC 扩展):类型由初始化表达式推导,相当于 `typeof(初始化式)`,声明时必须带初始化式。 |
| 类型组合 | `long long`、`short int`、`int const` 等(顺序无关) |

### 运算符

`+ - * / %`、`== != < <= > >=`、`& | ^ << >>`、`&& ||`(短路求值)、
`! ~`、一元 `+ -`、取址 `&` 与解引用 `*`、前/后置 `++` 和 `--`、
全套复合赋值(`+= -= *= /= %= &= |= ^= <<= >>=`)、逗号运算符、
三元 `?:`、`sizeof(表达式)` 与 `sizeof(类型)`、`_Alignof(表达式)` 与 `_Alignof(类型)`(`alignof` / `__alignof__` 是别名)、`typeof(表达式)` 与 `typeof(类型)`
(可用在声明中)、GCC 语句表达式 `({ stmts; expr; })`、C 风格强制转换 `(类型)表达式`、
`a.b`、`a->b`、`a[i]`。

### 字面量

整数字面量:十进制、`0x…` 十六进制、`0…` 八进制、GCC 风格 `0b…`
二进制,可选 `L`/`U` 后缀(仅做语法识别,不区分类型)。浮点字面
量:十进制(`3.14`、`1e6`)以及带指数的十六进制(`0x1.8p+2`);加
`f`/`F` 变 `float`。所有数字字面量都支持 C23 的数字分隔符——
`1'000'000`、`0xff'ff'ff`、`0b1010'1010`、`1'500.0e-3`——撇号在
词法阶段被忽略。字符字面量 `'a'` 含常见转义
(`\a \b \t \n \v \f \r \0 \\ \' \"`)。字符串字面量 `"hello\n"` 生
成匿名全局数据。相邻的字符串字面量在词法阶段自动拼接(`"ab" "cd"` →
`"abcd"`)。宽字符与 Unicode 前缀形式均支持:`L"…"` / `wchar_t` 映
射到 `int`(4 字节),`U"…"` / `char32_t` 映射到 `unsigned int`,
`u"…"` / `char16_t` 映射到 `unsigned short`(2 字节),`u8"…"` 仍然
是窄字符。每个代码点按小端放进相应宽度的槽位里。字符形式 `L'c'`、
`U'c'`、`u'c'`、`u8'c'` 同样会求值到对应的代码点。

### 语句

`if`/`else`、`while`、`do { ... } while (cond);`、`for`(含 C99 的
`for (int i = 0; ...; )`)、`switch`/`case`/`default`(`case` 标签接受任意
常量表达式,包括枚举名;GCC 的 `case LO ... HI:` 范围标签也受支持)、`break`、`continue`、`goto` 及标签(向前
引用已正确处理)、`return`(可带值可不带)、块 `{ ... }`、表达式语
句、空语句。

GCC 的 labels-as-values 也可用:`&&label` 取得一个指向标签的 `void *`,
`goto *expr;` 做间接跳转——写线程化解释器派得上用场。

### 声明与初始化器

```c
int g = 42;                     // 标量全局,编译期求值
int arr[] = {1, 2, 3};          // 数组,长度由初始化器推断
int a[10] = {[5] = 42};         // 数组指定初始化器
char msg[] = "hello";           // 从字符串字面量初始化 char 数组
char *tbl[] = {"a", "b", "c"};  // 字符串指针数组
struct Point p = {.y = 7, .x = 5};  // 结构体指定初始化器
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // 复合字面量(匿名)
f(&(struct Point){5, 7});            // 对复合字面量取地址
```

局部声明支持同样的大括号形式(数组和结构体);结构体大括号初始化
先把所有成员清零,再按给出的初始化项覆写。指针与数组型全局可以
用 `&var` 或字符串字面量初始化,生成正确的重定位条目。

`_Static_assert(expr, "msg");` 在文件作用域或块作用域都有效:表达式
在解析阶段求值,如果为 0 编译即终止并报告
`error: static assertion failed: msg`。C23 的省略消息形式
`_Static_assert(expr);` 以及关键字别名 `static_assert` 也都被接受。

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` 根据 `ctrl` 的类型选择
一条分支;匹配按类型种类(kind)加指针/数组基类型进行结构式比较,其余
分支照常解析但不生成代码。GCC 内建 `__builtin_choose_expr(const_expr,
then, else)` 类似,但根据编译期整数条件选择;未被选中的分支会被解析,
但不做类型检查也不求值。

变长数组在函数作用域内可用:`T arr[n]`(n 是任意运行时表达式)
会在栈上动态分配(`sub sp, sp, size` 并对齐到 16 字节),函数
返回时 `mov sp, x29` 自动回收。aicc 把 VLA 声明重写成 `T *` 槽,
并发出一条语句级 `ND_VLA_ALLOC` 把新的 `sp` 存进槽。代价是
`sizeof(arr)` 返回指针大小而不是真实分配大小——元素访问、指针
退化都正常工作。形如 `int f(int n, int a[n])` 的可变调整类型
参数也能解析:前面的形参在形参列表作用域里可见,数组参数(定长
或 VLA)出去时按 C 标准衰减为 `T *`。

属性说明符同时支持两种风格:GCC 的 `__attribute__((...))` 与
C23 / C++11 的 `[[name(...)]]`。在厂商头与现代 C23 代码常放置的
位置都被识别(declarator 之前、`struct`/`union` 关键字和 tag 之间、
declarator 之后,以及语句位置比如 `[[fallthrough]];`)。多数属性识别
后直接丢弃,但 struct 上的两种属性会真正生效:`packed` /
`__packed__` 取消成员之间的 padding 并把 struct 对齐设为 1;
`aligned(N)` / `__aligned__(N)` 把 struct 的对齐(以及 `sizeof`)
抬到至少 N。两种位置(tag 之前、`}` 之后)都能识别。

变量声明上的 `_Alignas(N)`(等价于 `__attribute__((aligned(N)))`)
会真正抬高该变量的存储对齐:全局变量得到更强的 `.p2align`,局部变量
的栈偏移按 N 向上对齐。`#pragma pack(N)`、`#pragma pack(push, N)`、
`#pragma pack(pop)` 和 `#pragma pack()` 在其后定义的 struct 上充当
按位置生效的成员对齐上限——预处理器把一个同步位置标记注入 token 流,
让每个 struct 拿到其源代码位置上当时生效的 pack 值。

### 函数

支持定义、原型声明(`int f(int, int);`)和递归调用。前 8 个参数按
Darwin arm64 ABI 通过 `x0`–`x7` 传递。变参调用(例如 `printf`)
按 Apple 的约定把变参放在栈上,所以 `printf("%d\n", 42)` 能真正调
到 libc 的 `printf`。变参接收方通过内建的 `va_list`/`va_start`/
`va_arg`/`va_end`(来自 `<stdarg.h>`)实现。

任意大小的结构体都支持按值传参与返回,两条路径按 AAPCS64 走:
≤ 16 字节拆成 1 或 2 个连续通用寄存器(低 8 字节先),返回时调用
方把 `x0`/`x1` 溢出到 x29 相对的暂存槽;> 16 字节走隐藏指针路径——
调用方把参数 memcpy 到自己这侧的缓冲区并把地址当普通指针传过去,
返回时把目标缓冲区的地址通过 `x8` 给被调方,被调方在 `ret` 前直
接写进去。

`float`/`double` 参数走独立的 `d0`–`d7` 队列(单精度用同一批寄存器
的 `s0`–`s7` 视图),整数队列和浮点队列独立推进,`double` 返回值在
`d0` 里。

也支持 K&R 老式函数定义:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

参数列表只写标识符,类型从 `)` 和 `{` 之间的声明取;没出现在那串
声明里的名字默认为 `int`。窄整型参数(`char`、`short`)和 `float`
参数都能用——调用侧按照默认实参提升(char/short → int、float →
double)把宽值塞进寄存器,被调用方按声明的窄类型从寄存器里读回来。

函数指针端到端可用:`int (*fp)(int, int) = add; fp(1, 2);`。函数
指针数组也没问题。复杂声明器可以嵌套:`int (*p)[3]`(数组指针)、
`int *(*fp)(int *)`(返回指针的函数指针)、甚至
`int (*pick())[3]`(返回"数组指针"的函数)都能解析并运行。

### 预处理器

`#include "file"` 相对包含者所在目录解析;`#include <file>` 会按
顺序搜索一小串路径(当前包含仓库自带的 `include/` 目录和一个绝对
路径入口)。`#define NAME body` 创建对象宏;空 body 也算作"已定义"(所以头文件
的 include guard 能工作)。`#define F(a, b) body` 是函数式宏;调用处
按括号深度切分实参,按位置替换进 body,替换结果再被扫描以展开嵌套宏。
参数列表末尾带 `...` 就是变参宏;剩余实参会汇集到 `__VA_ARGS__`,可
以原样转发。`__VA_OPT__(tokens)`(C23/GCC):当 `__VA_ARGS__` 非空时展
开为 `tokens`,否则展开为空;允许不带尾随逗号地传入零个变参实参。
`#undef` 把宏重新遮蔽为未定义。
`#ifdef` / `#ifndef` / `#if`(完整 C 常量表达式:算术、比较、
`&&`/`||`/`!`、位运算、移位、三元、`defined(X)` / `defined X`)/
`#elif` / `#else` / `#endif`,嵌套正确处理。`#error` 会中止编译并打
印消息;`#warning` 写到 stderr 并继续;`#pragma` 接受但忽略。宏替换在标识符级别完成。反斜杠换行(`\` + 换行)会在词法分析前被拼接
掉,所以跨多行的 `#define` 以及长源码行都能正常工作。

自带一小组预定义宏:`__FILE__`(当前源文件名字符串)、`__LINE__`
(当前行号)、`__COUNTER__`(每次展开递增的整数)、`__DATE__` 与
`__TIME__`(编译时字符串);平台标识 `__APPLE__`、`__aarch64__`、
`__arm64__`、`__AICC__`、`__STDC__`、`__STDC_HOSTED__`(都定义为
`1`);`__STDC_VERSION__`(`201112L`);以及 LP64 的尺寸宏
`__SIZEOF_INT__`、`__SIZEOF_LONG__`、`__SIZEOF_SHORT__`、
`__SIZEOF_POINTER__`、`__SIZEOF_SIZE_T__`、`__SIZEOF_PTRDIFF_T__`、
`__LP64__`。

`_Pragma("...")` 解析后丢弃(等价于 `#pragma`)。`#pragma once`
生效——已记录路径的文件第二次被 `#include` 会跳过。`#include_next`
接受并当作 `#include` 处理。`#line N "file"` 会把后续 token 的行号
/ 文件路径替换掉(影响 `__LINE__`/`__FILE__` 和诊断)。C23 的
`#embed "file"` / `#embed <file>` 把给定文件按原始字节读入,展开
成一个逗号分隔的整数字面量列表——很适合把二进制数据塞进
`static const unsigned char buf[] = { #embed "blob" };`。

`__has_include(<foo.h>)` / `__has_include("foo.h")` 走和 `#include`
一样的搜索路径,返回 1 或 0。`__has_feature(...)` / `__has_builtin(...)`
/ `__has_attribute(...)` 永远返回 0,这样靠它们探测的兼容代码会走
可移植分支。C99 预定义标识符 `__func__` 展开为匿名字符串字面量,
内容是当前所在函数的名字。

一小组 GCC/clang 的 `__builtin_*` 被注册成预定义宏,散落在代码里
的优化提示也能直接跑:`__builtin_expect(e,v)` 返回 `e`(不给提
示)、`__builtin_unreachable()` 展开成 `(void)0`、
`__builtin_constant_p(x)` 与 `__builtin_types_compatible_p(a,b)`
都恒返回 `0`(兼容探测落到可移植分支)、`__builtin_offsetof(T, m)`
走经典的空指针技巧。另提供一组位计数与工具内建宏:`__builtin_popcount` /
`__builtin_popcountl` / `__builtin_popcountll`(计置位数)、
`__builtin_clz` / `__builtin_clzl` / `__builtin_clzll`(前导零)、
`__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`(尾随零)、
`__builtin_ffs` / `__builtin_ffsl` / `__builtin_ffsll`(最低位 1 的
位置,1-based;输入为 0 时返回 0)、`__builtin_parity` / `__builtin_parityl`
/ `__builtin_parityll`(置位数的奇偶位)、`__builtin_bswap16` /
`__builtin_bswap32` / `__builtin_bswap64`(字节反转)、
`__builtin_abs` / `__builtin_labs` / `__builtin_llabs`(绝对值)。
C23 的 `nullptr` 同样是预定义宏,展开成
`((void*)0)`,`<stddef.h>` 额外给出 `nullptr_t` 作为 `void *` 的
别名。

命令行 `-D name[=val]` 与 `-U name` 在预处理开始前写入宏表,覆盖
同名内建宏,行为与 cc/gcc 一致。

宏体里 `#参数`(把实参的源码文本字符串化)和 `a ## b`(把两个 token
的文本直接拼接再重新词法分析)都已支持。

### 自带头文件

`include/` 目录下放着被裁剪过的头文件,供 aicc 源码和测试辅助函
数调用 libc:

```
```

这些都不是完整的 C99 头,只声明了 aicc 自己实际会用到的那部分函
数/类型。`stdin`/`stdout`/`stderr` 会宏展开为 Darwin 真正的
`__stdinp`/`__stdoutp`/`__stderrp`,动态链接器就能解析到。
`stddef.h` 也给出 `offsetof(T, m)`(经典的 `&((T*)0)->m` 写法,aicc
在 codegen 阶段折叠成字节偏移)。

---

## 自举

`make selfhost` 复现典型的 3-stage bootstrap:

```
stage-1 aicc ← cc     (系统编译器引导 aicc)
stage2/aicc  ← aicc   (aicc 编译自己的源码)
stage3/aicc  ← stage2/aicc
```

然后把 stage 2 与 stage 3 的汇编对 diff —— 字节级完全一致,正是
编译器自举的"定点"标准。两代自举二进制也都能通过完整的 全部
测试:`AICC=./stage2/aicc ./test/test.sh`。

---

## aicc **不支持**什么

- **函数**: 无 `inline`,无嵌套函数。(任意大小结构体都可以按值传
  参/返回。)
- **优化**: 没有寄存器分配器——每个表达式都通过 push/pop 栈往返;
  一个小型 peephole 会把相邻的 `push();pop(reg);` 融合成
  `mov reg, x0`,仅此而已。载入时按类型符号/零扩展到 64 位,存入
  时再截断。代码体积大但语义正确。
- **调试信息**: 只发 DWARF 行号(按语句输出 `.file` / `.loc`,由
  系统 assembler 在 Mach-O 里变成 `__debug_line` 表)。`lldb` 可
  以按 C 行号下断点;但不输出变量/类型信息。
- **错误恢复**: 顶层每个文件作用域声明都被 setjmp / longjmp 包住,
  出错后跳到下一个 `;` / `}` 同步点继续,单次调用最多收集 20 个
  错误再彻底失败。恢复粒度故意很粗——嵌套语句级别的错误仍然会
  让当前声明整个退出。遇到 `undefined variable` 时,aicc 会按编辑
  距离扫描当前作用域,若有接近的候选就在错误里附上
  `did you mean '…'?`。加 `-fdiagnostics-format=json` 后,诊断
  不再走带色的头+光标块,而是每条一行换行分隔的 JSON 对象,供
  编辑器 / IDE 集成消费。
- **诊断**: 错误信息带 `path:line:col: error: ...` 前缀并回显出错的
  源码行,下面用 `^` 标出位置。当 stderr 是终端时给头和光标上色
  (可以用 `NO_COLOR=1` 关掉)。现在有了一个小的警告框架(以下四
  个都包含在 `-Wall` 里):`-Wunused-variable` 对从未读过的具名
  局部变量报警告;`-Wshadow` 对遮蔽(全局、参数、外层局部)的
  局部声明报警告;`-Wreturn-type` 对非 void 函数未显式 return 就
  落出函数体报警告(`main` 按 C 标准豁免);`-Wformat` 会数
  printf 家族(`printf` / `fprintf` / `sprintf` / `snprintf` /
  `dprintf`)字面量格式串里的 `%…` 转换说明符,可变实参数量不对
  时报警告。`-Wno-<name>` 单独关掉某个警告;`-Werror` 把警告升级
  为硬错误。以 `_` 开头的名字对基于标识符的警告豁免。

---

## 项目结构

```
src/           aicc 源码(约 6000 行,6 个 .c + aicc.h)
  aicc.h         共享声明:Token / Type / Node / Obj / Relocation
  tokenize.c     词法分析,处理转义与行首 BOL 标记
  preprocess.c   #include / #define / 条件编译、宏展开
  parse.c        递归下降解析器 + 类型检查 + 常量表达式求值
  type.c         Type 构造器与 add_type 遍历器
  codegen.c      arm64 汇编直接输出,无中间表示
  main.c         驱动:参数解析 → tokenize → preprocess → parse → codegen

include/         精简版系统头文件
test/            集成测试
  test.sh          assert / assert_raw / assert_file 驱动
  driver.c         aicc 编译的测试链接用的辅助函数
  programs/        端到端编译的完整 .c 程序
docs/
  architecture.md  管道走读
CONTRIBUTING.md  工作流 + 三道验收关
.github/
  workflows/ci.yml GitHub Actions: macOS arm64 上跑 `make verify`
Makefile         make / make test / make selfhost / make verify /
                 make compile_commands.json / make clean
```

---

## 开发历程

aicc 是通过~90 个增量 git commit 构建出来的,每个 commit 是一
个可测试的特性("阶段")。阶段顺序大致是:返回整数 → 算术表达式
→ 递归下降解析器 → 控制流 → 变量 → 指针 → 数组 → 函数 → 类型
→ 预处理器 → 自举。每个阶段的 commit message 说明了它新增的内
容,并在需要的地方交代涉及的 ABI / 汇编细节。

查看所有阶段:

```sh
git log --oneline --reverse | head -60
```
