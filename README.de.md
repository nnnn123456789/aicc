# AICC — Artificial Intelligence C Compiler

**Lies dies auf:** [English](README.md) · [中文](README.zh.md) · [Français](README.fr.md) · Deutsch · [Español](README.es.md) · [Русский](README.ru.md) · [日本語](README.ja.md) · [한국어](README.ko.md) · [العربية](README.ar.md)

Ein kleiner C-Compiler für `arm64-apple-darwin` (macOS auf Apple
Silicon), von Grund auf in ~90 aufeinanderfolgenden Stufen geschrieben.
Die unterstützte C-Teilmenge ist groß genug, dass aicc **sich selbst**
kompiliert — zwei aufeinanderfolgende Generationen liefern Byte für
Byte identische Assembly.

Der Compiler wurde gemeinsam von einem menschlichen Fahrer und einem
KI-Assistenten entworfen und umgesetzt, pro Stufe ein git-Commit.
Daher das „AI" im Namen.

---

## Schnellstart

```sh
make                          # baut ./aicc mit dem System-cc
make test                     # führt die Integrationstestsuite aus
make selfhost                 # aicc zweimal mit aicc bauen und vergleichen
make verify                   # Vollabnahme: test + selfhost + stage2 Tests
make bench                    # misst eine Selbstkompilierung (Standard: 20 Iterationen)
make compile_commands.json    # Datei für clangd / IDE-Tooling erzeugen
```

GitHub Actions fährt `make verify` auf macOS arm64 bei jedem Push /
PR (siehe [.github/workflows/ci.yml](.github/workflows/ci.yml)).

Ein Programm kompilieren und ausführen:

```sh
./aicc hello.c -o hello.s        # oder: ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

Inline-Modus zum Herumprobieren:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

Zusätzliche Suchpfade für System-Header mit `-I`:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

Mit `-c` leitet aicc die Ausgabe an den System-Assembler weiter und
liefert direkt eine Mach-O-Objektdatei:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` stoppt nach dem Preprocessing und schreibt den Token-Stream
auf stdout (nützlich, um Makro-Expansionen zu beobachten).

Dependency-Ausgabe über die üblichen `-M`-Flags: `-M` druckt eine
Makefile-Regel mit jeder per `#include` geladenen Datei; `-MM`
lässt System-Header weg; `-MD` kompiliert normal und schreibt *außerdem*
eine `.d`-Datei daneben. `-MF <Datei>` wählt den Ausgabepfad,
`-MT <Ziel>` ersetzt das Regel-Target. Praktisch für
`make -include .d`-Inkrementalbuilds.

Übliche Makefile-Flags (`-std=`, `-Wall`/`-W…`, `-f…`, `-O…`,
`-g`, `-pipe`, `-pthread`, `-ansi`, `-pedantic`, `-m…`, `-L…`,
`-l…`, `-Wl,…`, `-S`) werden stillschweigend akzeptiert und
verworfen, damit aicc in ein bestehendes Build-Skript ohne
Flag-Umbenennung passt.

Ein „`-`" anstelle von `<file>` liest von stdin. Symmetrisch
schreibt `-o -` auf stdout. Response-Files sind ebenfalls
unterstützt: Pfad mit `@` präfixen (z. B. `aicc @build.flags foo.c`),
aicc splittet den Inhalt eine Zeile pro Argument in argv.

---

## Was aicc unterstützt

### Typen

| Kategorie | Einzelheiten |
|---|---|
| Skalare | `void`, `char` (1 Byte), `_Bool` (1), `short` (2), `int` (4), `long` (8), `float` (4), `double` (8; `long double` wird darauf abgebildet). `<stdbool.h>` liefert `bool`/`true`/`false`. `3.14`, `1e6` sind standardmäßig `double`, mit `f`/`F`-Suffix `float`. |
| Abgeleitet | Zeiger, Arrays (mehrdimensional), Funktionszeiger |
| Aggregate | `struct` und `union` (mit Tags, Vorwärtsdeklarationen, Rekursion wie `struct Cell { struct Cell *next; }`, anonym verschachtelte `struct { ... };` / `union { ... };`, deren Felder direkt am äußeren Aggregat erreichbar sind, Bitfelder `int x:3;` / `unsigned x:4;` — gelesen per Shift + Vorzeichenerweiterung (vorzeichenbehaftet) oder Null-Erweiterung (vorzeichenlos), geschrieben per Read-Modify-Write der Speichereinheit, und Flexible-Array-Members `T xs[];` am Ende eines Structs, die 0 Bytes zu `sizeof` beitragen) |
| Benannt | `typedef`, `enum` |
| Qualifizierer | `const`, `volatile`, `restrict`, `inline`, `_Noreturn`, `_Thread_local` / `__thread` / `thread_local` (TLS-Schlüsselwörter akzeptiert, zu gewöhnlichem `static` herabgestuft — aicc ist single-threaded), `_Alignas`, `_Atomic` / `_Atomic(T)` (alle akzeptiert, ohne Wirkung — aicc ist single-threaded, Atomics werden zu normalen Operationen); `signed` / `unsigned` mit voller Unsigned-Semantik — zero-extending Loads, `udiv`/`urem`, `lsr` beim Rechts-Shift, Vergleiche per `lo`/`ls`/`hi`/`hs`, gewidmet laut C's usual arithmetic conversions. GCC-Doppelunterstrich-Aliase werden überall akzeptiert: `__const__`, `__volatile__` / `__volatile`, `__restrict__` / `__restrict`, `__signed__`, `__inline__` / `__inline`, `__extension__` (lautlos verbraucht). `asm` / `__asm__`-Anweisungen werden geparst und verworfen. |
| Speicherklassen | `static` (Datei- und Funktionsbereich), `extern` |
| Typinferenz | `auto` (C23) und `__auto_type` (GCC-Erweiterung): Typ wird aus dem Initialisierungsausdruck abgeleitet, äquivalent zu `typeof(initializer)`. Ein Initialisierungsausdruck ist erforderlich. |
| Kombinationen | `long long`, `short int`, `int const` usw. (reihenfolgeunabhängig) |

### Operatoren

Alle von `+ - * / %`, `== != < <= > >=`, `& | ^ << >>`, `&& ||`
(Kurzschluss), `! ~`, unäre `+ -`, `&` für Adresse und `*` für
Dereferenzierung, prä/post `++` und `--`, jede zusammengesetzte
Zuweisung (`+= -= *= /= %= &= |= ^= <<= >>=`), der Komma-Operator,
Ternär `?:`, `sizeof(expr)` und `sizeof(typ)`, `_Alignof(expr)` und `_Alignof(typ)` (Aliase: `alignof` / `__alignof__`), `typeof(expr)` und `typeof(typ)`
(in Deklaratoren einsetzbar), GCC-Anweisungsausdrücke
`({ stmts; expr; })`, C-Casts `(typ)expr`,
`a.b`, `a->b`, `a[i]`.

### Literale

Ganzzahlliterale in Dezimal, `0x…` Hex, `0…` Oktal und GCC-
Binär `0b…`, mit zusätzlich Fließkommaliterale in Dezimal
(`3.14`, `1e6`) und hexadezimal-mit-Exponent (`0x1.8p+2`);
`f`/`F` macht sie zu `float`. Ganzzahlliterale akzeptieren
optionalem `L`/`U`-Suffix (Suffix erkannt, aber nicht differenziert).
C23-Ziffern­trenner sind in allen numerischen Literalen erlaubt —
`1'000'000`, `0xff'ff'ff`, `0b1010'1010`, `1'500.0e-3` — die
Hochkommas werden beim Tokenisieren verworfen.
Zeichenliterale `'a'` inklusive der gebräuchlichen Escapes
(`\a \b \t \n \v \f \r \0 \\ \' \"`). Stringliterale `"hello\n"`
werden zu anonymen Globals. Benachbarte Stringliterale werden bereits
beim Tokenisieren zusammengefügt (`"ab" "cd"` → `"abcd"`). Wide-
und Unicode-Varianten werden alle unterstützt: `L"…"` / `wchar_t`
liegt auf `int` (4 Byte), `U"…"` / `char32_t` auf `unsigned int`,
`u"…"` / `char16_t` auf `unsigned short` (2 Byte), und `u8"…"`
bleibt schmal. Jeder Codepoint liegt little-endian in einem Slot
der passenden Breite. Die Zeichenformen `L'c'`, `U'c'`, `u'c'`,
`u8'c'` werten ebenso zum entsprechenden Codepoint aus.

### Anweisungen

`if`/`else`, `while`, `do { ... } while (cond);`, `for` (inklusive
C99-Form `for (int i = 0; …; )`), `switch`/`case`/`default`
(`case`-Labels akzeptieren jeden konstanten Ausdruck, auch
Enumeratoren-Namen; GCC-Bereichslabels `case LO ... HI:` werden
ebenfalls unterstützt), `break`, `continue`, `goto` mit Labels
(Vorwärtsreferenzen aufgelöst), `return` (mit oder ohne Wert), Blöcke
`{ … }`, Ausdrucksanweisungen, leere Anweisungen.

GCC-Labels-as-Values werden ebenfalls unterstützt: `&&label` liefert
einen `void *` auf das Label, `goto *expr;` springt indirekt dorthin
— nützlich für Threaded-Interpreter-Schleifen.

### Deklarationen und Initialisierer

```c
int g = 42;                     // skalare Globale, Compile-Time-Auswertung
int arr[] = {1, 2, 3};          // Array, Größe abgeleitet
int a[10] = {[5] = 42};         // benannter Array-Initialisierer
char msg[] = "hello";           // char-Array aus Stringliteral
char *tbl[] = {"a", "b", "c"};  // Array von String-Zeigern
struct Point p = {.y = 7, .x = 5};  // benannter Struct-Initialisierer
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // Compound-Literal (anonym)
f(&(struct Point){5, 7});            // Adresse eines Compound-Literals
```

Lokale Deklarationen unterstützen dieselben Klammerformen (Arrays und
Structs); die Klammer-Initialisierung eines Structs füllt zuerst alle
Mitglieder mit Null und schreibt dann die angegebenen Felder. Zeiger-
und Array-Globals können aus `&var` oder einem Stringliteral
initialisiert werden und erzeugen dabei korrekte Relocations.

`_Static_assert(expr, "msg");` wird auf Datei- und Block-Ebene
berücksichtigt: der Ausdruck wird beim Parsen ausgewertet, und der
Compile bricht mit `error: static assertion failed: msg` ab, wenn er 0 ist.
Die nachrichtenlose C23-Form `_Static_assert(expr);` und der
Schlüsselwort-Alias `static_assert` werden ebenfalls akzeptiert.

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` wählt den Zweig,
dessen Assoziationstyp zu `ctrl`'s Typ passt; der Vergleich ist
strukturell (Kind + Zeiger-/Array-Basistyp). Die übrigen Zweige
werden geparst, aber verworfen. Das GCC-Builtin
`__builtin_choose_expr(const_expr, then, else)` ist analog, wählt
aber anhand einer ganzzahligen Compile-Zeit-Bedingung; der nicht
gewählte Zweig wird geparst, aber weder typgeprüft noch ausgewertet.

Variable-length arrays (VLA) sind im Funktions-Scope unterstützt:
`T arr[n]` mit einem Laufzeit-`n` allokiert auf dem Stack (`sub sp,
sp, size` auf 16 Byte gerundet); die Freigabe passiert automatisch
bei Funktionsende (der Epilog setzt `sp` aus `x29` zurück). aicc
schreibt die Deklaration in einen `T *`-Slot um und emittiert eine
`ND_VLA_ALLOC`-Anweisung, die den neuen `sp` in den Slot schreibt.
Trade-off: `sizeof(arr)` liefert die Zeigergröße statt der echten
Allokationsgröße — Index-Zugriff und Pointer-Decay funktionieren
normal. Variably-modified Parameter wie `int f(int n, int a[n])`
parsen ebenfalls: frühere Parameter werden im Parameter-Scope
gebunden, während die späteren geparst werden, und Array-Parameter
(feste Größe oder VLA) werden beim Verlassen auf `T *` dekomponiert
— wie im C-Standard.

Attributspezifizierer werden in beiden Formen akzeptiert — GCCs
`__attribute__((...))` und C23 / C++11 `[[name(...)]]` — an allen
Stellen, wo Fremd-Header oder moderner C23-Code sie platzieren (vor
einem Declarator, zwischen `struct`/`union` und Tag, nach einem
Declarator, und an Statement-Position für z. B. `[[fallthrough]];`).
Die meisten Attribute werden geparst und verworfen, zwei sind aber
auf Struct-Typen wirksam: `packed` (und `__packed__`) entfernt das
Padding zwischen Mitgliedern und erzwingt Struct-Alignment 1;
`aligned(N)` (und `__aligned__(N)`) hebt das Alignment — und damit
auch `sizeof` — auf mindestens N. Beide Positionen (vor dem Tag
und nach `}`) werden erkannt.

`_Alignas(N)` (entspricht `__attribute__((aligned(N)))`) auf einer
Variablendeklaration hebt die Speicher-Ausrichtung dieser Variable
an: Globale erhalten ein stärkeres `.p2align`, lokale Variablen
liegen an einem auf N aufgerundeten Stack-Offset. `#pragma pack(N)`,
`#pragma pack(push, N)`, `#pragma pack(pop)` und `#pragma pack()`
deckeln das Member-Alignment für jede danach folgende Struct-
Definition. Der Präprozessor injiziert einen synthetischen
Positionsmarker in den Token-Strom, damit jede Struct den Pack-
Wert übernimmt, der an ihrer Quellposition aktiv war.

### Funktionen

Definitionen, Prototypen (`int f(int, int);`) und rekursive Aufrufe.
Die ersten 8 Parameter werden gemäß der Darwin-arm64-ABI in `x0`–`x7`
übergeben. Variadische Aufrufe (z. B. `printf`) legen die variadischen
Argumente auf den Stack (Apples Konvention), sodass
`printf("%d\n", 42)` tatsächlich libc's `printf` aufruft. Das Empfangen
variadischer Argumente läuft über ein eingebautes `va_list`/`va_start`/
`va_arg`/`va_end` (aus `<stdarg.h>`).

Structs beliebiger Größe können per Wert übergeben und
zurückgegeben werden. Zwei Pfade gemäß AAPCS64: ≤ 16 Byte — in
ein oder zwei aufeinanderfolgende GPRs aufgeteilt (untere 8 Byte
zuerst), beim Rückgabewert spillt der Aufrufer `x0`/`x1` in einen
x29-relativen Scratch. > 16 Byte — „hidden pointer": der Aufrufer
memcpyt das Argument in einen eigenen Buffer und übergibt dessen
Adresse als normalen Zeiger, und für den Rückgabewert bekommt der
Callee die Zieladresse via `x8` und schreibt dort direkt vor dem
`ret` hinein.

K&R-Funktionsdefinitionen alten Stils werden ebenfalls akzeptiert:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

Die Parameterliste ist nur eine Folge von Bezeichnern; die Typen
kommen aus den Deklarationen zwischen `)` und `{`. Fehlt ein Name
in dieser Liste, bleibt das implizite `int`. Schmale Ganzzahlen
(`char`, `short`) und `float` als Parameter funktionieren auch —
die Default-Argument-Promotion beim Aufruf (char/short → int,
float → double) füllt das Register, und der Callee liest den
deklarierten schmalen Typ aus demselben Register wieder heraus.

Funktionszeiger funktionieren durchgängig:
`int (*fp)(int, int) = add; fp(1, 2);`. Auch Arrays aus Funktionszeigern.
Komplexe Declarators lassen sich schachteln: `int (*p)[3]`
(Zeiger auf Array), `int *(*fp)(int *)` (Zeiger auf Funktion, die
einen Zeiger zurückgibt), sogar `int (*pick())[3]` (Funktion, die
einen Zeiger auf Array zurückgibt) — alle parsen und laufen.

### Präprozessor

`#include "file"` wird relativ zum Verzeichnis der einschließenden
Datei aufgelöst. `#include <file>` durchsucht eine kleine Liste von
Pfaden (derzeit das mitgelieferte `include/`-Verzeichnis plus einen
absoluten Pfad in dieses Repo). `#define NAME body` erzeugt
objektartige Makros; ein leerer Body gilt trotzdem als „definiert"
(Include-Guards funktionieren also). `#define F(a, b) body` erzeugt
funktionsartige Makros; die Argumente werden am Aufrufort durch
Klammerzählung getrennt, positional in den Body eingesetzt, und das
Ergebnis wird erneut nach verschachtelten Makros durchsucht. Ein
abschließendes `...` in der Parameterliste macht das Makro variadisch;
die restlichen Argumente landen in `__VA_ARGS__` und können unverändert
weitergereicht werden. `__VA_OPT__(tokens)` (C23/GCC) expandiert zu
`tokens`, wenn `__VA_ARGS__` nicht leer ist, sonst zu nichts; null
variadic-Argumente sind ohne abschließendes Komma erlaubt.
`#undef` macht ein Makro wieder
undefiniert. `#ifdef` / `#ifndef` / `#if` (vollständiger konstanter
Ausdruck: Arithmetik, Vergleiche, `&&`/`||`/`!`, Bitweise, Shifts,
ternär, `defined(X)` / `defined X`) / `#elif` / `#else` / `#endif` mit
korrekter Verschachtelung. `#error` bricht die Übersetzung mit der
Meldung ab; `#warning` schreibt auf stderr und fährt fort; `#pragma`
wird akzeptiert und ignoriert.
Makroersetzung findet auf Identifier-Ebene statt. Backslash-Newline-
Zeilenfortsetzungen werden vor dem Tokenisieren entfernt, sodass
mehrzeilige `#define`-Direktiven und lange Quellzeilen funktionieren.

Eine kleine Sammlung vordefinierter Makros ist immer verfügbar:
`__FILE__` (die enthaltende Quelldatei als Stringliteral), `__LINE__`
(die aktuelle Zeilennummer), `__COUNTER__` (monoton wachsender
Zähler), `__DATE__` und `__TIME__` (Compile-Time-Strings);
Plattform-Tags `__APPLE__`, `__aarch64__`, `__arm64__`, `__AICC__`,
`__STDC__`, `__STDC_HOSTED__` (alle `1`); `__STDC_VERSION__`
(`201112L`); und die LP64-Größenmakros `__SIZEOF_INT__`,
`__SIZEOF_LONG__`, `__SIZEOF_SHORT__`, `__SIZEOF_POINTER__`,
`__SIZEOF_SIZE_T__`, `__SIZEOF_PTRDIFF_T__`, `__LP64__`.

`_Pragma("...")` wird geparst und verworfen (wie `#pragma`).
`#pragma once` wird beachtet — der Pfad wird gemerkt und spätere
`#include`s derselben Datei übersprungen. `#include_next` wird
akzeptiert und wie `#include` behandelt. `#line N "file"` bildet
Zeile/Pfad der Folge-Tokens um (wirkt auf `__LINE__` / `__FILE__`
und auf Diagnosen). C23 `#embed "file"` / `#embed <file>` liest die
Datei als Rohbytes ein und expandiert zu einer kommaseparierten
Liste von Integer-Literalen — praktisch für Binärblobs in
`static const unsigned char buf[] = { #embed "blob" };`.

`__has_include(<foo.h>)` nutzt dieselben Suchpfade wie ein echtes
`#include` und liefert `1` oder `0`. `__has_feature(...)` /
`__has_builtin(...)` / `__has_attribute(...)` liefern immer `0`,
damit Kompat-Shims auf den portablen Pfad zurückfallen. C99's
`__func__` expandiert zum Namen der umgebenden Funktion als
anonymes Stringliteral.

Eine Handvoll GCC/clang-`__builtin_*` sind als vordefinierte
Makros registriert: `__builtin_expect(e, v)` gibt `e` zurück,
`__builtin_unreachable()` wird zu `(void)0`,
`__builtin_constant_p(x)` und `__builtin_types_compatible_p(a, b)`
liefern immer `0`, und `__builtin_offsetof(T, m)` nutzt den
klassischen Null-Pointer-Trick. Weitere builtins stehen als
Statement-Expression-Makros bereit: `__builtin_popcount` /
`__builtin_popcountl` / `__builtin_popcountll` (gesetzte Bits),
`__builtin_clz` / `__builtin_clzl` / `__builtin_clzll` (führende
Nullen), `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`
(nachfolgende Nullen), `__builtin_ffs` / `__builtin_ffsl` /
`__builtin_ffsll` (Position des niedrigstwertigen 1-Bits, 1-basiert;
0 falls Eingabe 0 ist), `__builtin_parity` / `__builtin_parityl` /
`__builtin_parityll` (Paritätsbit des Popcount), `__builtin_bswap16`
/ `__builtin_bswap32` / `__builtin_bswap64` (Byteumkehr), sowie
`__builtin_abs` / `__builtin_labs` / `__builtin_llabs` (Absolutwert). C23 `nullptr` ist ebenfalls ein
vordefiniertes Makro, das zu `((void*)0)` expandiert; `<stddef.h>`
liefert zusätzlich `nullptr_t` als Typedef für `void *`.

Die Kommandozeilenflags `-D name[=val]` und `-U name` greifen in
die Makrotabelle vor dem Preprocessing — passt zur cc/gcc-Konvention.

Im Makrokörper sind sowohl `#param` (Stringifizierung des
Argumenttextes zu einem C-Stringliteral) als auch `a ## b`
(textuelles Zusammenkleben zweier Tokens mit anschließender
erneuter Tokenisierung) unterstützt.

### Mitgelieferte Header

`include/` enthält verschlankte Prototypen für Code, der libc aufruft:

```
```

Das sind keine vollständigen C99-Header — sie deklarieren nur die
Funktionen/Typen, die aicc's eigene Quellen (und die Test-Helfer)
tatsächlich verwenden. `stdin`/`stdout`/`stderr` expandieren per
Makro zu Darwins realen `__stdinp`/`__stdoutp`/`__stderrp`, damit der
dynamische Linker die Symbole auflöst.
`stddef.h` stellt zusätzlich `offsetof(T, m)` bereit (über das
klassische `&((T*)0)->m`, das aicc bei der Codegen zur
Byte-Offset-Konstante faltet).

---

## Selbst-Hosting

`make selfhost` reproduziert den klassischen Dreistufen-Bootstrap:

```
stage-1 aicc ← cc     (System-Compiler bootstrappt aicc)
stage2/aicc  ← aicc   (aicc kompiliert die eigenen Quellen)
stage3/aicc  ← stage2/aicc
```

und vergleicht dann die Assembly von Stufe 2 und Stufe 3. Sie sind
**byteweise identisch** — der klassische Fixpunkt der
Compiler-Korrektheit. Beide selbst gehosteten Binaries bestehen
zudem die volle Testsuite, wenn sie mit
`AICC=./stage2/aicc ./test/test.sh` eingespeist werden.

---

## Was aicc **nicht** kann

- **Funktionen**: kein `inline`, keine verschachtelten Funktionen.
- **Optimierung**: kein Register-Allocator — jeder Ausdruck läuft
  über den Push/Pop-Stack; ein einziges Peephole fusioniert
  aufeinanderfolgendes `push();pop(reg);` zu `mov reg, x0`, das
  war's. Werte werden beim Laden auf 64 Bit vorzeichen- oder
  nullextendiert und beim Speichern abgeschnitten. Code ist groß,
  aber korrekt.
- **Debug-Info**: nur DWARF-Zeilennummern (`.file` / `.loc` je
  Quellanweisung, die der System-Assembler in eine
  `__debug_line`-Tabelle im Mach-O übersetzt). Genügt für
  `lldb`-Breakpoints nach C-Zeile; keine Variablen-/Typ-Info.
- **Fehlerbehandlung**: `setjmp` / `longjmp` um jede Deklaration auf
  Dateiebene erlaubt, nach einem Fehler weiterzumachen. Wir springen
  zum nächsten Sync-Punkt (`;` oder `}`), sammeln bis zu 20 Fehler
  pro Aufruf und brechen dann ab. Die Granularität ist absichtlich
  grob — ein Fehler in einem Block beendet weiterhin die äußere
  Deklaration. Bei `undefined variable` scannt aicc die im Scope
  sichtbaren Bindings per Edit-Distance und hängt `did you mean '…'?`
  an, wenn ein naher Kandidat plausibel ein Tippfehler ist.
  `-fdiagnostics-format=json` ersetzt den bunten Header/Caret-Block
  durch ein zeilenweise JSON-Objekt pro Diagnose, passend für
  Editor-/IDE-Integrationen.
- **Diagnosen**: Fehler haben das Präfix `path:line:col: error: ...`,
  mit der fehlerhaften Quellzeile und einem `^`-Caret darunter.
  Farbcodes werden gesetzt, wenn stderr ein TTY ist (mit
  `NO_COLOR=1` unterdrückbar). Ein kleines Warn-Framework ist
  verdrahtet (alle vier sind auch in `-Wall` gebündelt):
  `-Wunused-variable` warnt bei benannten Locals, die nie gelesen
  werden; `-Wshadow` warnt, wenn eine lokale Deklaration einen
  bereits sichtbaren Namen wiederverwendet; `-Wreturn-type` warnt,
  wenn eine Nicht-`void`-Funktion ohne `return` durchläuft (`main`
  ist ausgenommen); `-Wformat` zählt `%…`-Konversionen im
  literalen Formatstring der `printf`/`fprintf`/`sprintf`/
  `snprintf`/`dprintf`-Aufrufe und warnt, wenn die Anzahl der
  variadischen Argumente nicht übereinstimmt. `-Wno-<name>`
  schaltet einzelne Warnungen ab; `-Werror` befördert Warnungen zu
  harten Fehlern. Namen, die mit `_` beginnen, sind ausgenommen.

---

## Projektstruktur

```
src/           aicc-Quellen (~6000 Zeilen, 6 .c + aicc.h)
  aicc.h         gemeinsame Deklarationen: Token, Type, Node, Obj, Relocation
  tokenize.c     Lexer, Escape-Behandlung, BOL-Tracking
  preprocess.c   #include / #define / Bedingungen, Makroexpansion
  parse.c        rekursiv-absteigender Parser, Typprüfung, const-expr
  type.c         Type-Fabriken, add_type-Walker
  codegen.c      direkter arm64-Emitter (keine IR)
  main.c         Treiber: args → tokenize → preprocess → parse → codegen

include/         minimale System-Header
test/            Integrationstests
  test.sh          Treiber mit assert / assert_raw / assert_file
  driver.c         Helfer, die aicc-kompilierte Tests aufrufen können
  programs/        komplette .c-Programme, End-to-End kompiliert
docs/
  architecture.md  Pipeline-Walkthrough
CONTRIBUTING.md  Workflow + die drei Akzeptanz-Gates
.github/
  workflows/ci.yml GitHub Actions: `make verify` auf macOS arm64
Makefile         `make`, `make test`, `make selfhost`,
                 `make verify`, `make compile_commands.json`,
                 `make clean`
```

---

## Entwicklungsverlauf

aicc wurde in rund ~90 inkrementellen git-Commits gebaut, jeder Commit
fügt ein testbares Feature hinzu (eine „Stufe"). Die Reihenfolge: ein
integer `return` → Arithmetik → rekursiver Parser → Kontrollfluss →
Variablen → Zeiger → Arrays → Funktionen → Typen → Präprozessor →
Selbst-Hosting. Jede Commit-Nachricht beschreibt, was sie hinzufügt
und — falls nötig — welche ABI- / Assembly-Tricks dahinterstecken.

Für eine Übersicht:

```sh
git log --oneline --reverse | head -60
```
