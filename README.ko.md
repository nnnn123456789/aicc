# AICC — Artificial Intelligence C Compiler

**다른 언어로 보기:** [English](README.md) · [中文](README.zh.md) · [Français](README.fr.md) · [Deutsch](README.de.md) · [Español](README.es.md) · [Русский](README.ru.md) · [日本語](README.ja.md) · 한국어 · [العربية](README.ar.md)

`arm64-apple-darwin`(Apple Silicon macOS)를 대상으로 하는 작은 C
컴파일러. 밑바닥부터 ~90개의 점진적 단계로 쌓아 올렸다. 지원하는 C
서브셋이 충분히 커서 aicc는 **자기 자신을 컴파일**하며, 두 세대의
산출물이 바이트 단위로 완전히 일치한다.

이 컴파일러는 사람 운전자와 AI 도우미가 함께 설계하고 구현했고, 각
단계마다 git 커밋 하나를 남겼다. 이름 속 "AI"의 유래다.

---

## 빠른 시작

```sh
make                          # 시스템 cc 로 ./aicc 빌드
make test                     # 통합 테스트 수트 실행
make selfhost                 # aicc 로 aicc 를 두 번 빌드하고 서로 비교
make verify                   # 전체 수용: test + selfhost + stage2 test
make bench                    # 자기 컴파일 시간 측정 (기본값 20회)
make compile_commands.json    # clangd / IDE 용 파일 생성
```

GitHub Actions 가 push / PR 마다 macOS arm64 에서 `make verify` 를
돌린다 ([.github/workflows/ci.yml](.github/workflows/ci.yml) 참고).

프로그램 컴파일하고 실행하기:

```sh
./aicc hello.c -o hello.s        # 또는 ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

짧게 실험하는 인라인 모드:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

`-I` 로 추가 시스템 헤더 검색 경로를 붙인다:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

`-c` 를 주면 aicc 가 생성한 어셈블리를 시스템 `as` 로 바로 넘겨
Mach-O 오브젝트 파일을 출력한다:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` 는 전처리까지만 하고 결과 토큰 스트림을 stdout 으로 찍는다
(매크로 전개를 들여다볼 때 유용).

의존 정보 출력은 보편적인 `-M` 계열로 지원한다: `-M` 은 `#include`
로 끌어온 모든 파일을 나열한 Makefile 규칙을 찍고, `-MM` 은 시스템
헤더를 제외하며, `-MD` 는 일반 컴파일과 함께 옆에 `.d` 파일도
쓴다. `-MF <파일>` 로 출력 경로, `-MT <target>` 으로 규칙의 target
을 바꿀 수 있다. `make -include .d` 증분 빌드에 쓰기 좋다.

자주 등장하는 Makefile 플래그 `-std=`, `-Wall`/`-W…`, `-f…`,
`-O…`, `-g`, `-pipe`, `-pthread`, `-ansi`, `-pedantic`, `-m…`,
`-L…`, `-l…`, `-Wl,…`, `-S` 는 받아서 조용히 버린다 — 기존
빌드 스크립트에 그대로 끼워 넣을 수 있도록.

`<file>` 자리에 "`-`" 를 주면 stdin에서 읽는다. 대칭적으로
`-o -` 는 결과를 stdout 으로 내보낸다. 응답 파일도 지원한다:
경로 앞에 `@` 를 붙이면(예: `aicc @build.flags foo.c`) aicc 가
해당 파일의 내용을 한 줄당 한 인자씩 argv 에 끼워 넣는다.

---

## aicc 가 지원하는 것

### 타입

| 분류 | 상세 |
|---|---|
| 스칼라 | `void`, `char`(1 바이트), `_Bool`(1), `short`(2), `int`(4), `long`(8), `float`(4), `double`(8; `long double` 도 같은 타입으로 매핑). `<stdbool.h>` 가 `bool`/`true`/`false` 를 제공한다. `3.14`, `1e6` 은 기본 `double`, `f`/`F` 접미사로 `float`. |
| 파생형 | 포인터, 배열(다차원), 함수 포인터 |
| 집합형 | `struct` 와 `union` (태그, 전방 선언, `struct Cell { struct Cell *next; }` 같은 재귀 가능. 익명 중첩 `struct { ... };` / `union { ... };` 도 지원되며 내부 필드를 외부 집합에서 직접 접근할 수 있다. 비트필드 `int x:3;` / `unsigned x:4;` 도 지원하며, 읽기는 shift + 부호확장(유부호) 또는 제로확장(무부호), 쓰기는 저장 단위에 대한 read-modify-write. 말미의 플렉시블 배열 `T xs[];` 는 `sizeof` 에 0 바이트를 더한다) |
| 이름형 | `typedef`, `enum` |
| 한정자 | `const`, `volatile`, `restrict`, `inline`, `_Noreturn`, `_Thread_local` / `__thread` / `thread_local` (TLS 키워드는 받아들이지만 일반 `static` 으로 강등 — aicc 는 싱글 스레드), `_Alignas`, `_Atomic` / `_Atomic(T)` (모두 받지만 동작에는 영향 없음 — aicc 는 싱글 스레드이고 atomic 은 일반 read/write 로 퇴화한다); `signed` / `unsigned` 는 완전한 unsigned 의미 — zero-extending 로드, `udiv`/`urem`, 오른쪽 시프트는 `lsr`, 비교는 `lo`/`ls`/`hi`/`hs`. C 의 usual arithmetic conversions 로 확장된다. GCC 이중 밑줄 별칭은 어디서든 허용: `__const__`, `__volatile__` / `__volatile`, `__restrict__` / `__restrict`, `__signed__`, `__inline__` / `__inline`, `__extension__` (조용히 소비). `asm` / `__asm__` 문은 파싱 후 폐기. |
| 저장 클래스 | `static` (파일/함수 범위), `extern` |
| 타입 추론 | `auto` (C23) 와 `__auto_type` (GCC 확장): 초기화 표현식으로부터 타입 추론. `typeof(초기화식)` 와 동일. 초기화식 필수. |
| 지정자 조합 | `long long`, `short int`, `int const` 등(순서 무관) |

### 연산자

`+ - * / %`, `== != < <= > >=`, `& | ^ << >>`, `&& ||`(단락 평가),
`! ~`, 단항 `+ -`, `&`(주소)와 `*`(역참조), 전/후위 `++`와 `--`,
모든 복합 대입(`+= -= *= /= %= &= |= ^= <<= >>=`), 콤마 연산자,
삼항 `?:`, `sizeof(식)`과 `sizeof(타입)`, `_Alignof(식)` 와 `_Alignof(타입)` (별명: `alignof` / `__alignof__`), `typeof(식)` / `typeof(타입)`
(선언자에서 사용 가능), GCC 문 표현식 `({ stmts; 식; })`,
C 스타일 캐스트 `(타입)식`,
`a.b`, `a->b`, `a[i]`.

### 리터럴

정수 리터럴은 10진, `0x…` 16진, `0…` 8진, GCC 스타일 `0b…` 2진
이 가능하며 선택적인 `L`/`U` 접미사를 받는다(접미사는 인식만
하고 구분은 하지 않음). 부동소수점 리터럴은 10진(`3.14`, `1e6`)
과 지수 붙은 16진(`0x1.8p+2`); `f`/`F` 접미사로 `float` 이 된다.
C23 숫자 구분자는 모든 숫자 리터럴에서 허용된다 — `1'000'000`,
`0xff'ff'ff`, `0b1010'1010`, `1'500.0e-3` — 작은따옴표는
토크나이즈 단계에서 제거된다.
문자 리터럴 `'a'` 는 흔한 이스케이프(`\a \b \t \n \v \f \r \0 \\ \' \"`)
를 포함한다. 문자열 리터럴 `"hello\n"` 은 익명 전역이 된다. 인접한 문자열 리터럴
은 토크나이즈 단계에서 이어 붙여진다(`"ab" "cd"` → `"abcd"`).
와이드/유니코드 접두 형식 모두 지원한다: `L"…"` / `wchar_t` 는
`int`(4 바이트), `U"…"` / `char32_t` 는 `unsigned int`,
`u"…"` / `char16_t` 는 `unsigned short`(2 바이트)에 매핑되며,
`u8"…"` 은 그대로 narrow 이다. 각 코드 포인트는 해당 폭의 슬롯에
little-endian 으로 저장된다. 문자 형식 `L'c'`, `U'c'`, `u'c'`,
`u8'c'` 도 마찬가지로 해당 코드 포인트로 평가된다.

### 문장

`if`/`else`, `while`, `do { ... } while (cond);`, `for`(C99 형식
`for (int i = 0; …; )` 포함), `switch`/`case`/`default`(`case` 라벨은 임의의
상수식 — 열거형 이름 포함 — 을 받음; GCC 범위 라벨
`case LO ... HI:` 도 지원됨), `break`, `continue`, 라벨
있는 `goto`(전방 참조 해결됨), `return`(값 유무 자유), 블록
`{ … }`, 식문, 빈 문장.

GCC 의 labels-as-values 도 지원: `&&label` 은 그 라벨을 가리키는
`void *` 이고 `goto *expr;` 는 간접 점프다 — 스레디드 인터프리터
디스패치에 유용하다.

### 선언과 초기화

```c
int g = 42;                     // 스칼라 전역, 컴파일 타임 평가
int arr[] = {1, 2, 3};          // 크기 유추 배열
int a[10] = {[5] = 42};         // 배열 지정 초기화
char msg[] = "hello";           // 문자열 리터럴로 char 배열 초기화
char *tbl[] = {"a", "b", "c"};  // 문자열 포인터 배열
struct Point p = {.y = 7, .x = 5};  // 구조체 지정 초기화
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // 복합 리터럴 (익명)
f(&(struct Point){5, 7});            // 복합 리터럴의 주소
```

지역 선언도 동일한 중괄호 형식을 지원한다(배열/구조체). 구조체
중괄호 초기화는 먼저 모든 멤버를 0으로 채운 뒤, 지정된 초기값을
덮어쓴다. 포인터/배열 전역은 `&var` 나 문자열 리터럴로 초기화할
수 있으며, 올바른 리로케이션이 만들어진다.

`_Static_assert(expr, "msg");` 는 파일 스코프와 블록 스코프 둘 다에
서 유효하다. 식은 파싱 시점에 평가되고, 값이 0 이면
`error: static assertion failed: msg` 를 내고 컴파일이 멈춘다. C23 의
메시지 생략형 `_Static_assert(expr);` 과 키워드 별칭 `static_assert`
도 모두 받아들인다.

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` 는 `ctrl` 의 타입에
맞는 가지를 고른다. 매칭은 타입의 kind + 포인터/배열 베이스 기준의
구조적 비교이며, 선택되지 않은 가지들도 파싱만 되고 버려진다. GCC
빌트인 `__builtin_choose_expr(const_expr, then, else)` 도 비슷하지만
컴파일 타임 정수 조건으로 선택하며, 선택되지 않은 가지는 파싱만 되고
타입 검사나 평가는 하지 않는다.

함수 스코프에서 가변 길이 배열(VLA)이 동작한다: `T arr[n]` 의 `n`
이 런타임 식이면 스택에 `sub sp, sp, size`(16 바이트 정렬)로
할당하고 함수 종료 시 `mov sp, x29` 에서 자동 해제된다. aicc 는
선언을 `T *` 슬롯으로 재작성하고 문장 수준의 `ND_VLA_ALLOC` 으로
새 `sp` 를 슬롯에 저장한다. 트레이드오프: `sizeof(arr)` 은 포인터
크기를 반환하며 실제 할당 크기는 아니다 — 인덱싱과 포인터 감쇠는
정상 동작한다. `int f(int n, int a[n])` 같은 가변 수정 매개변수
타입도 파싱된다: 뒤따르는 매개변수가 해석되는 동안 앞서 나온
매개변수가 매개변수 목록 스코프에 묶이고, 배열 매개변수(고정
크기 또는 VLA)는 C 표준대로 빠져나갈 때 `T *` 로 감쇠한다.

속성 지정자는 GCC 스타일 `__attribute__((...))` 과 C23 / C++11
`[[name(...)]]` 두 형식 모두 받는다. 벤더 헤더나 현대 C23 코드가
자주 두는 위치 어디에서든 (선언자 앞, `struct`/`union` 키워드와
태그 사이, 선언자 뒤, `[[fallthrough]];` 같은 문 위치) 받는다.
대부분의 속성은 구문만 소비하고 버리지만, struct 타입에 대한
두 속성은 실제로 적용된다: `packed` (와 `__packed__`) 은 멤버
사이 패딩을 제거하고 struct 정렬을 1 로 고정하고, `aligned(N)`
(와 `__aligned__(N)`) 은 정렬 — 따라서 `sizeof` — 을 최소 N
까지 끌어올린다. 두 위치 (태그 앞, `}` 뒤) 모두 인식된다.

변수 선언에 붙은 `_Alignas(N)` (`__attribute__((aligned(N)))` 과 동등)
은 그 변수의 저장 정렬을 실제로 끌어올린다: 전역은 더 강한
`.p2align` 을 받고, 지역은 N 으로 올림된 스택 오프셋에 배치된다.
`#pragma pack(N)`, `#pragma pack(push, N)`, `#pragma pack(pop)`,
`#pragma pack()` 은 이후 등장하는 struct 정의에 대해 멤버 정렬
상한을 위치 의존적으로 적용한다. 전처리기가 토큰 스트림에 동기
마커를 삽입해, 각 struct 는 그 소스 위치에서 활성화된 pack 값을
가져간다.

### 함수

정의, 프로토타입 선언(`int f(int, int);`), 재귀 호출 지원. 처음
8개의 매개변수는 Darwin arm64 ABI에 따라 `x0`–`x7`에 실린다. 가변
인자 호출(`printf` 등)은 Apple 규약에 따라 가변 인자를 스택에
올리므로 `printf("%d\n", 42)` 가 실제로 libc `printf` 를 부른다.
가변 인자를 받는 쪽은 내장 `va_list`/`va_start`/`va_arg`/`va_end`
(`<stdarg.h>`)로 다룬다.

모든 크기의 구조체를 값으로 전달하고 반환할 수 있다. AAPCS64 에
따라 두 경로: ≤ 16 바이트는 1~2 개의 연속된 GPR 에 (하위 8 바이트
먼저) 나눠 싣고 반환 시 호출자가 `x0`/`x1` 을 x29 기준 스크래치에
떨군다. > 16 바이트는 "숨은 포인터" 경로 — 호출자가 인자를 자기
쪽 버퍼에 memcpy 하고 그 주소를 일반 포인터처럼 넘기며, 반환 시
에는 목적지 버퍼 주소를 `x8` 로 callee 에 넘겨 callee 가 `ret`
직전에 그곳에 직접 쓴다.

K&R 구식 함수 정의도 받아준다:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

파라미터 리스트는 식별자들만 나열하고, 타입은 `)` 와 `{` 사이의
선언에서 가져온다. 그 선언에 빠진 이름은 암묵적 `int` 로 남는다.
좁은 정수 파라미터(`char`, `short`)와 `float` 파라미터도 동작한다
— 호출 지점의 디폴트 인자 프로모션(char/short → int, float →
double)이 레지스터에 넓은 값을 싣고, 피호출측은 선언한 좁은
타입을 같은 레지스터에서 다시 읽어낸다.

함수 포인터는 끝까지 동작한다:
`int (*fp)(int, int) = add; fp(1, 2);`. 함수 포인터 배열도 OK.
복잡한 선언자도 조합할 수 있다: `int (*p)[3]`(배열 포인터),
`int *(*fp)(int *)`(포인터를 반환하는 함수 포인터), 심지어
`int (*pick())[3]`(배열 포인터를 반환하는 함수)까지 모두
파싱·실행된다.

### 전처리기

`#include "file"` 은 포함한 파일의 디렉터리를 기준으로 해석한다.
`#include <file>` 은 작은 탐색 경로 목록을 순회한다(현재 리포지토리
의 `include/` 디렉터리 + 하드코딩된 절대 경로 하나).
`#define NAME 본체` 로 객체 매크로를 정의한다. 본체가 비어 있어도
"정의됨" 으로 취급된다(그래서 include 가드가 작동한다).
`#define F(a, b) 본체` 는 함수형 매크로를 정의한다. 호출 위치에서는
괄호 깊이로 인자를 나누고, 위치대로 본체에 치환한 뒤, 결과를 다시
스캔해서 중첩된 매크로도 확장한다. 파라미터 목록 끝에 `...` 가 오면
가변 인자 매크로가 되고, 남은 인자들은 `__VA_ARGS__` 로 모여 그대로
전달할 수 있다. `__VA_OPT__(tokens)` (C23/GCC) 는 `__VA_ARGS__` 가
비어 있지 않으면 `tokens` 로 확장되고 비어 있으면 아무것도 생성하지
않는다. 가변 인자가 0 개일 때도 후행 쉼표 없이 호출 가능하다. `#undef`
는 매크로를 "정의되지 않음" 으로 가린다. `#ifdef` / `#ifndef` /
`#if`(완전한 C 상수식: 산술, 비교, `&&`/`||`/`!`, 비트, 시프트,
삼항, `defined(X)` / `defined X`) / `#elif` / `#else` / `#endif`
가 중첩까지 제대로 처리된다. `#error` 는 메시지와 함께 컴파일을
중단하고, `#warning` 은 stderr 에 출력 후 계속하며, `#pragma` 는
받아들이지만 무시한다. 매크로 치환은 식별자 단위로 동작한다. 백슬래시 + 줄바꿈(`\` +
newline) 연결은 토큰화 전에 먼저 제거되므로 여러 줄에 걸친 `#define`
이나 긴 소스 라인도 정상 동작한다.

몇 가지 미리 정의된 매크로가 항상 사용 가능하다: `__FILE__`(현재
소스 파일 이름을 문자열 리터럴로), `__LINE__`(현재 줄 번호),
`__COUNTER__`(호출할 때마다 증가하는 정수), `__DATE__` 및
`__TIME__`(컴파일 시점의 문자열); 플랫폼 태그 `__APPLE__`,
`__aarch64__`, `__arm64__`, `__AICC__`, `__STDC__`,
`__STDC_HOSTED__`(모두 `1`); `__STDC_VERSION__`(`201112L`); 그리고
LP64 크기 매크로 `__SIZEOF_INT__`, `__SIZEOF_LONG__`,
`__SIZEOF_SHORT__`, `__SIZEOF_POINTER__`, `__SIZEOF_SIZE_T__`,
`__SIZEOF_PTRDIFF_T__`, `__LP64__`.

`_Pragma("...")` 는 파싱 후 버린다(`#pragma` 와 동일).
`#pragma once` 는 반영된다 — 경로를 기억해서 같은 파일의 이후
`#include` 는 건너뛴다. `#include_next` 는 받아서 `#include` 로
취급한다. `#line N "file"` 은 이후 토큰의 줄 번호 / 파일 경로를
바꾼다 (`__LINE__` / `__FILE__` 과 진단 메시지에 반영). C23 의
`#embed "file"` / `#embed <file>` 은 지정한 파일을 원시 바이트로
읽어 쉼표로 구분된 정수 리터럴 목록으로 전개한다 —
`static const unsigned char buf[] = { #embed "blob" };` 으로
바이너리 블롭을 박아넣기에 편리하다.

`__has_include(<foo.h>)` 는 실제 `#include` 와 동일한 탐색 경로로
찾아서 `1` / `0` 을 반환한다. `__has_feature(...)` /
`__has_builtin(...)` / `__has_attribute(...)` 는 항상 `0` — 호환
shim 이 portable 경로로 떨어지게 하기 위함. C99 `__func__` 은
둘러싼 함수의 이름을 담은 익명 문자열 리터럴로 확장된다.

GCC/clang 의 `__builtin_*` 중 몇 개는 예약 매크로로 등록되어 있어
최적화 힌트가 뿌려진 코드도 그대로 파싱된다:
`__builtin_expect(e, v)` 는 `e` 를 반환하고,
`__builtin_unreachable()` 은 `(void)0` 로 전개되며,
`__builtin_constant_p(x)` 와 `__builtin_types_compatible_p(a, b)`
는 항상 `0`, `__builtin_offsetof(T, m)` 은 고전적인 널 포인터
트릭을 사용한다. C23 `nullptr` 역시 예약 매크로로 `((void*)0)`
로 전개되며, `<stddef.h>` 는 `nullptr_t` 를 `void *` 의 typedef
로 제공한다.

비트 조작 및 유틸리티 빌트인 함수도 구문-식(statement-expression) 매크로로 제공되어
어떤 라이브러리 없이도 올바른 결과를 낸다:
`__builtin_popcount` / `__builtin_popcountl` / `__builtin_popcountll`
(세트 비트 수), `__builtin_clz` / `__builtin_clzl` / `__builtin_clzll`
(선행 0 비트 수), `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`
(후행 0 비트 수), `__builtin_ffs` / `__builtin_ffsl` / `__builtin_ffsll`
(최하위 1 비트 위치, 1-based; 입력이 0 이면 0), `__builtin_parity` /
`__builtin_parityl` / `__builtin_parityll` (popcount 의 패리티 비트),
`__builtin_bswap16` / `__builtin_bswap32` / `__builtin_bswap64` (바이트
반전), 그리고 `__builtin_abs` / `__builtin_labs` / `__builtin_llabs`
(절댓값).

커맨드라인의 `-D name[=val]` / `-U name` 은 전처리 시작 전에
매크로 테이블에 올라간다 — cc/gcc 와 동일한 관행.

매크로 본체에서 `#인자`(인자의 소스 텍스트를 C 문자열 리터럴로
변환)와 `a ## b`(두 토큰의 텍스트를 이어 붙인 뒤 다시 토큰화)
모두 지원한다.

### 번들된 헤더

`include/` 에는 libc 를 호출하는 코드용의 축약 프로토타입만 들어
있다:

```
```

완전한 C99 헤더가 아니라, aicc 자신의 소스와 테스트 헬퍼가 실제
호출하는 함수/타입만 선언한다. `stdin`/`stdout`/`stderr` 은 Darwin
의 실제 `__stdinp`/`__stdoutp`/`__stderrp` 로 매크로 전개되어 동적
링커가 해석한다.
`stddef.h` 는 추가로 `offsetof(T, m)` 을 제공한다(고전적인
`&((T*)0)->m` 형태로, aicc 가 코드 생성 시점에 정수 오프셋으로
접는다).

---

## 셀프 호스팅

`make selfhost` 는 고전적인 3단계 부트스트랩을 재현한다:

```
stage-1 aicc ← cc     (시스템 컴파일러가 aicc 부트스트랩)
stage2/aicc  ← aicc   (aicc 가 자기 소스를 컴파일)
stage3/aicc  ← stage2/aicc
```

그리고 stage 2 와 stage 3 의 어셈블리를 diff 한다. **바이트 단위
로 일치한다** — 컴파일러 올바름의 고전적 고정점. 셀프 호스트한 두
바이너리 모두 전체 테스트를 통과한다:
`AICC=./stage2/aicc ./test/test.sh`.

---

## aicc 가 **하지 않는 것**

- **함수**: `inline` 없음, 중첩 함수 없음.
- **최적화**: 레지스터 할당기 없음 — 모든 식이 push/pop 스택을
  거친다. 연속된 `push(); pop(reg);` 를 `mov reg, x0` 로 접어주는
  단일 peephole 만 동작한다. 값은 로드 시 (부호 또는 제로)
  64비트로 확장되고 저장 시 잘린다. 코드는 크지만 정확하다.
- **디버그 정보**: DWARF 라인 번호만 (문장마다 `.file` / `.loc` 를
  내보내고 시스템 `as` 가 Mach-O 의 `__debug_line` 으로 변환).
  `lldb` 에서 C 줄 기준 breakpoint 에는 충분. 변수/타입 정보는
  내보내지 않는다.
- **에러 복구**: 파일 스코프 선언마다 setjmp / longjmp 를 걸어
  에러 뒤에도 다음 `;` / `}` 동기점까지 건너뛰고 계속 진행한다.
  한 번의 호출에서 최대 20 개까지 에러를 모은 뒤 포기한다. 세밀
  도는 일부러 거친다 — 블록 내부의 에러는 감싸는 선언을 통째로
  빠져나간다. `undefined variable` 이 나오면 aicc 는 편집
  거리로 현재 스코프의 이름들을 훑어 가깝게 닮은 후보가 있으면
  `did you mean '…'?` 를 덧붙인다. `-fdiagnostics-format=json` 을
  주면 컬러 헤더/캐럿 블록 대신 한 줄씩 개행 구분된 JSON 객체를
  뱉는다 — 에디터/IDE 통합용.
- **진단**: 에러 메시지에 `path:line:col: error: ...` 접두사가 붙고
  문제의 소스 라인과 그 아래 `^` 캐럿을 함께 보여준다. stderr 이
  TTY 일 때 색을 입힌다 (`NO_COLOR=1` 로 끄기 가능). 작은 경고
  프레임워크가 있다(다음 네 가지는 모두 `-Wall` 에 포함):
  `-Wunused-variable` 은 한 번도 읽히지 않은 이름 있는 지역
  변수를, `-Wshadow` 는 이미 보이는 이름을 가리는 지역 선언을,
  `-Wreturn-type` 은 비-`void` 함수가 `return` 없이 본체 끝까지
  떨어지는 경우를(`main` 예외), `-Wformat` 은 `printf` /
  `fprintf` / `sprintf` / `snprintf` / `dprintf` 의 리터럴 포맷
  문자열에 등장하는 `%…` 개수와 가변 인자 개수가 맞지 않을 때를
  경고한다. `-Wno-<이름>` 으로 개별 경고를 끌 수 있고, `-Werror`
  는 경고를 하드 에러로 올린다. `_` 로 시작하는 이름은 예외
  처리된다.

---

## 프로젝트 구조

```
src/           aicc 소스 (약 6000 줄, .c 6개 + aicc.h)
  aicc.h         공용 선언: Token, Type, Node, Obj, Relocation
  tokenize.c     렉서, 이스케이프 처리, 행 시작(BOL) 추적
  preprocess.c   #include / #define / 조건부, 매크로 전개
  parse.c        재귀 하강 파서, 타입 검사, 상수식 평가
  type.c         Type 팩토리, add_type 워커
  codegen.c      arm64 어셈블리 직출력 (IR 없음)
  main.c         드라이버: args → tokenize → preprocess → parse → codegen

include/         최소 시스템 헤더
test/            통합 테스트
  test.sh          assert / assert_raw / assert_file 드라이버
  driver.c         aicc 로 컴파일된 테스트가 호출할 수 있는 헬퍼
  programs/        끝까지 컴파일되는 .c 프로그램
docs/
  architecture.md  파이프라인 설명
CONTRIBUTING.md  작업 흐름 + 세 가지 수용 게이트
.github/
  workflows/ci.yml GitHub Actions: macOS arm64 에서 `make verify`
Makefile         `make`, `make test`, `make selfhost`,
                 `make verify`, `make compile_commands.json`,
                 `make clean`
```

---

## 개발 이력

aicc 는 약 ~90개의 점진적 git 커밋으로 쌓아 올렸다. 각 커밋은 하나
의 검증 가능한 기능("단계")을 추가한다. 대략의 순서: 정수 `return`
→ 산술 → 재귀 하강 파서 → 제어 흐름 → 변수 → 포인터 → 배열 →
함수 → 타입 → 전처리기 → 셀프 호스팅. 각 커밋 메시지에는 해당
단계가 무엇을 더하는지, 필요하면 어떤 ABI / 어셈블리 트릭을 쓰는
지까지 적혀 있다.

목록을 보려면:

```sh
git log --oneline --reverse | head -60
```
