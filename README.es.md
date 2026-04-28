# AICC — Artificial Intelligence C Compiler

**Léelo en:** [English](README.md) · [中文](README.zh.md) · [Français](README.fr.md) · [Deutsch](README.de.md) · Español · [Русский](README.ru.md) · [日本語](README.ja.md) · [한국어](README.ko.md) · [العربية](README.ar.md)

Un pequeño compilador de C para `arm64-apple-darwin` (macOS en Apple
Silicon), escrito desde cero en ~90 etapas incrementales. El
subconjunto de C admitido es lo bastante grande como para que aicc se
compile **a sí mismo**, produciendo ensamblador idéntico byte a byte
entre dos generaciones.

El compilador se diseñó e implementó de forma colaborativa entre una
persona al mando y un asistente de IA, una etapa pequeña por cada
commit de git: de ahí viene el «AI» del nombre.

---

## Inicio rápido

```sh
make                          # construye ./aicc con el cc del sistema
make test                     # ejecuta la suite de integración
make selfhost                 # recompila aicc con aicc dos veces y compara
make verify                   # aceptación: test + selfhost + stage2 tests
make bench                    # mide una auto-compilación (20 iteraciones por defecto)
make compile_commands.json    # archivo legible por clangd / herramientas IDE
```

GitHub Actions corre `make verify` en macOS arm64 en cada push / PR
(ver [.github/workflows/ci.yml](.github/workflows/ci.yml)).

Compilar y ejecutar un programa:

```sh
./aicc hello.c -o hello.s        # o: ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

Modo en línea para experimentar rápido:

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

Añadir más rutas para los encabezados del sistema con `-I`:

```sh
./aicc -I vendor/include foo.c -o foo.s
```

Con `-c`, aicc pasa la salida por el ensamblador del sistema y
emite directamente un objeto Mach-O:

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` se detiene tras el preprocesado e imprime el flujo de tokens
resultante por stdout (útil para inspeccionar expansiones de
macros).

Generación de dependencias con la familia `-M` habitual: `-M`
imprime una regla Makefile listando cada archivo traído por
`#include`; `-MM` excluye cabeceras del sistema; `-MD` compila
normalmente y *además* escribe un `.d` al lado. `-MF <archivo>`
cambia la ruta de salida y `-MT <target>` cambia el target.
Cómodo para `make -include .d` incremental.

Los flags frecuentes de Makefile (`-std=`, `-Wall`/`-W…`, `-f…`,
`-O…`, `-g`, `-pipe`, `-pthread`, `-ansi`, `-pedantic`, `-m…`,
`-L…`, `-l…`, `-Wl,…`, `-S`) se aceptan y se descartan sin aviso
para que aicc encaje en un script de build existente sin renombrar
flags.

Un «`-`» en lugar de `<file>` lee desde la entrada estándar.
Simétricamente, `-o -` escribe la salida en stdout. Los
response-files también se aceptan: prefija una ruta con `@` (por
ejemplo `aicc @build.flags foo.c`) y aicc inyecta el contenido del
archivo en argv a razón de un argumento por línea.

---

## Lo que aicc admite

### Tipos

| Categoría | Detalles |
|---|---|
| Escalares | `void`, `char` (1 byte), `_Bool` (1), `short` (2), `int` (4), `long` (8), `float` (4), `double` (8; `long double` también se mapea aquí). `<stdbool.h>` provee `bool`/`true`/`false`. `3.14`, `1e6` son `double` por defecto; sufijo `f`/`F` los hace `float`. |
| Derivados | punteros, arreglos (multidimensionales), punteros a función |
| Agregados | `struct` y `union` (con etiquetas, declaraciones adelantadas, recursión tipo `struct Cell { struct Cell *next; }`, `struct { ... };` / `union { ... };` anidados anónimos cuyos miembros se alcanzan directamente en el agregado exterior, campos de bits `int x:3;` / `unsigned x:4;` — lectura vía desplazamiento + extensión de signo (con signo) o extensión cero (sin signo), escritura vía read-modify-write de la unidad de almacenamiento, y miembros de arreglo flexible `T xs[];` al final de un struct que aportan 0 bytes a `sizeof`) |
| Con nombre | `typedef`, `enum` |
| Cualificadores | `const`, `volatile`, `restrict`, `inline`, `_Noreturn`, `_Thread_local` / `__thread` / `thread_local` (palabras clave TLS aceptadas, reducidas a `static` ordinario — aicc es monohilo), `_Alignas`, `_Atomic` / `_Atomic(T)` (todos aceptados, sin efecto — aicc es monohilo y los atómicos degeneran en operaciones ordinarias); `signed` / `unsigned` con semántica unsigned completa — cargas con extensión a cero, `udiv`/`urem`, `lsr` para el desplazamiento a la derecha, comparaciones `lo`/`ls`/`hi`/`hs`, ensanchadas según las conversiones aritméticas usuales de C. Los alias GCC de doble guion bajo se aceptan en cualquier lugar: `__const__`, `__volatile__` / `__volatile`, `__restrict__` / `__restrict`, `__signed__`, `__inline__` / `__inline`, `__extension__` (consumido en silencio). Las instrucciones `asm` / `__asm__` se analizan y descartan. |
| Clases de almacenamiento | `static` (alcance de archivo y de función), `extern` |
| Inferencia de tipo | `auto` (C23) y `__auto_type` (extensión GCC): tipo deducido de la expresión inicializadora, equivalente a `typeof(inicializador)`. El inicializador es obligatorio. |
| Combinaciones de especificadores | `long long`, `short int`, `int const`, etc. (orden indiferente) |

### Operadores

Todos los `+ - * / %`, `== != < <= > >=`, `& | ^ << >>`, `&& ||`
(cortocircuito), `! ~`, los unarios `+ -`, `&` para dirección y `*`
para desreferencia, pre/post `++` y `--`, cada asignación compuesta
(`+= -= *= /= %= &= |= ^= <<= >>=`), la coma, el ternario `?:`,
`sizeof(expr)` y `sizeof(tipo)`, `_Alignof(expr)` y `_Alignof(tipo)` (alias: `alignof` / `__alignof__`), `typeof(expr)` y `typeof(tipo)`
(utilizables en un declarador), expresiones-sentencia GCC
`({ stmts; expr; })`, cast estilo C `(tipo)expr`, `a.b`,
`a->b`, `a[i]`.

### Literales

Literales enteros en decimal, `0x…` hex, `0…` octal y `0b…`
binario (extensión GCC); literales de punto flotante en decimal
(`3.14`, `1e6`) y hexadecimal-con-exponente (`0x1.8p+2`); el
sufijo `f`/`F` los hace `float`. Los enteros aceptan sufijos
`L`/`U` opcionales (aceptados pero sin diferenciación). Los
separadores de dígitos de C23 se aceptan en todos los literales
numéricos — `1'000'000`, `0xff'ff'ff`, `0b1010'1010`,
`1'500.0e-3` — las comillas simples se descartan en la
tokenización. Literales de
carácter `'a'` con los escapes comunes (`\a \b \t \n \v \f \r \0 \\ \' \"`).
Los literales de cadena `"hello\n"` pasan a ser globales anónimos.
Los literales de cadena adyacentes se concatenan en el análisis léxico
(`"ab" "cd"` → `"abcd"`). Las variantes anchas y con prefijo
Unicode están todas soportadas: `L"…"` / `wchar_t` se mapean a
`int` (4 bytes), `U"…"` / `char32_t` a `unsigned int`, `u"…"` /
`char16_t` a `unsigned short` (2 bytes), y `u8"…"` se mantiene
estrecho. Cada code-point ocupa little-endian una ranura del
ancho correspondiente. Las formas de carácter `L'c'`, `U'c'`,
`u'c'`, `u8'c'` evalúan al code-point correspondiente.

### Sentencias

`if`/`else`, `while`, `do { ... } while (cond);`, `for` (incluida la
forma C99 `for (int i = 0; …; )`), `switch`/`case`/`default` (las etiquetas
`case` aceptan cualquier expresión constante, incluyendo nombres de
enumeradores; las etiquetas de rango GCC `case LO ... HI:` también
están soportadas), `break`, `continue`, `goto` con etiquetas (las
referencias hacia adelante se resuelven), `return` (con o sin valor),
bloques `{ … }`, sentencias-expresión, sentencias vacías.

También se admiten los labels-as-values de GCC: `&&label` da un
`void *` a la etiqueta y `goto *expr;` realiza un salto indirecto —
útil para bucles de intérpretes threaded.

### Declaraciones e inicializadores

```c
int g = 42;                     // global escalar evaluada en compilación
int arr[] = {1, 2, 3};          // arreglo con tamaño deducido
int a[10] = {[5] = 42};         // inicializador designado de arreglo
char msg[] = "hello";           // arreglo de char desde literal
char *tbl[] = {"a", "b", "c"};  // arreglo de punteros a literales
struct Point p = {.y = 7, .x = 5};  // inicializador designado de struct
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // literal compuesto (anónimo)
f(&(struct Point){5, 7});            // dirección de un literal compuesto
```

Las declaraciones locales admiten las mismas formas entre llaves
(arreglos y estructuras); la inicialización entre llaves de una
estructura primero pone todo a cero y luego aplica los campos
especificados. Las globales de tipo puntero o arreglo pueden
inicializarse con `&var` o literales de cadena y producir relocaciones
correctas.

`_Static_assert(expr, "msg");` se respeta a nivel de archivo y de
bloque: la expresión se evalúa en tiempo de análisis y la compilación
se detiene con `error: static assertion failed: msg` si es 0. La
forma sin mensaje C23 `_Static_assert(expr);` y el alias de palabra
clave `static_assert` también se aceptan.

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` elige la rama cuyo
tipo de asociación coincide con el tipo de `ctrl`; la comparación
es estructural (kind + tipo base de puntero/arreglo). Las otras
ramas se analizan pero se descartan. El builtin de GCC
`__builtin_choose_expr(const_expr, then, else)` es análogo pero
selecciona según una condición entera conocida en compilación; la
rama no elegida se analiza pero no se tipa ni se evalúa.

Los arreglos de longitud variable (VLA) funcionan en ámbito de
función: `T arr[n]` con un `n` en tiempo de ejecución asigna en la
pila (`sub sp, sp, size` redondeado a 16 bytes) y se libera
automáticamente al salir de la función (el epílogo restaura `sp`
desde `x29`). aicc reescribe la declaración como un slot `T *` y
emite una sentencia `ND_VLA_ALLOC` que guarda el nuevo `sp` en el
slot. Contrapartida práctica: `sizeof(arr)` devuelve el tamaño de
un puntero en lugar del tamaño real de la asignación — la
indexación y la decaimiento a puntero funcionan normalmente. Los
parámetros de tipo variable como `int f(int n, int a[n])` también
parsean: los parámetros previos quedan ligados en el ámbito de la
lista de parámetros mientras se analizan los siguientes, y los
parámetros arreglo (tamaño fijo o VLA) decaen a `T *` al salir,
igual que en C estándar.

Los especificadores de atributos se aceptan en ambas formas —
`__attribute__((...))` estilo GCC y `[[name(...)]]` de C23 /
C++11 — en todas las posiciones donde los headers de terceros o
el código C23 moderno los colocan (antes de un declarador, entre
`struct`/`union` y la etiqueta, tras un declarador, o en posición
de sentencia para cosas como `[[fallthrough]];`). La mayoría se
analizan y descartan, pero dos sí se honran sobre tipos struct:
`packed` (y `__packed__`) elimina el padding entre miembros y
fuerza el alineamiento del struct a 1; `aligned(N)` (y
`__aligned__(N)`) eleva el alineamiento — y por tanto el `sizeof` —
a al menos N. Ambas posiciones (antes de la etiqueta y después de
`}`) se reconocen.

`_Alignas(N)` (equivalente a `__attribute__((aligned(N)))`) sobre la
declaración de una variable eleva la alineación de almacenamiento de
esa variable: los globales reciben un `.p2align` más fuerte y los
locales se colocan en un offset de pila redondeado a N.
`#pragma pack(N)`, `#pragma pack(push, N)`, `#pragma pack(pop)` y
`#pragma pack()` actúan como tope de alineación de miembros para las
definiciones de struct que siguen; el preprocesador inyecta un
marcador sintético en el flujo de tokens para que cada struct tome
el valor de pack activo en su posición fuente.

### Funciones

Definiciones, prototipos (`int f(int, int);`) y llamadas recursivas.
Los primeros 8 parámetros se pasan por `x0`–`x7` según la ABI Darwin
arm64. Las llamadas variádicas (por ejemplo `printf`) pasan los
argumentos variádicos por la pila según la convención de Apple, así
que `printf("%d\n", 42)` realmente llega al `printf` de libc. La
recepción de variádicos usa un `va_list`/`va_start`/`va_arg`/`va_end`
integrado (desde `<stdarg.h>`).

Structs de cualquier tamaño pueden pasarse y devolverse por valor.
Dos rutas según AAPCS64: ≤ 16 bytes — se reparten en 1 o 2 GPR
consecutivos (primero los 8 bytes bajos), y al retornar el llamador
derrama `x0`/`x1` a un emplazamiento relativo a x29. > 16 bytes —
ruta de "puntero oculto": el llamador memcopia el argumento a un
buffer propio y pasa su dirección como puntero ordinario; al
retornar, pasa al callee la dirección del buffer de destino en
`x8` y el callee escribe ahí directamente antes de `ret`.

Las definiciones de función al estilo K&R también se aceptan:

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

La lista de parámetros son sólo identificadores; los tipos
vienen de las declaraciones entre `)` y `{`. Los nombres
ausentes de esa lista conservan el `int` implícito. Los parámetros
enteros estrechos (`char`, `short`) y `float` también funcionan:
las promociones por defecto en la llamada (char/short → int,
float → double) rellenan el registro y el receptor relee el tipo
estrecho declarado desde el mismo registro.

Los punteros a función funcionan de principio a fin:
`int (*fp)(int, int) = add; fp(1, 2);`. Los arreglos de punteros a
función también. Los declaradores complejos se componen:
`int (*p)[3]` (puntero a arreglo), `int *(*fp)(int *)` (puntero a
función que devuelve un puntero) e incluso `int (*pick())[3]`
(función que devuelve puntero a arreglo) — todos parsean y corren.

### Preprocesador

`#include "file"` se resuelve relativo al directorio del fichero que
incluye. `#include <file>` recorre una pequeña lista de rutas de
búsqueda (actualmente el directorio `include/` incluido más una ruta
absoluta a este repo). `#define NOMBRE cuerpo` crea macros de objeto;
un cuerpo vacío sigue contando como «definido» (así funcionan los
include guards). `#define F(a, b) cuerpo` crea macros tipo función;
los argumentos se delimitan en la llamada contando paréntesis, se
sustituyen por posición en el cuerpo, y el resultado se reescanea en
busca de macros anidadas. Un `...` al final de la lista de
parámetros hace variádica la macro; los argumentos restantes se
agrupan en `__VA_ARGS__` y pueden reenviarse tal cual. `__VA_OPT__(tokens)`
(C23/GCC) se expande a `tokens` si `__VA_ARGS__` es no vacío, y a nada en
caso contrario; se permiten cero argumentos variádicos sin coma final.
`#undef` enmascara un macro a no-definido.
`#ifdef` / `#ifndef` / `#if` (expresión constante C completa:
aritmética, comparaciones, `&&`/`||`/`!`, bit a bit, desplazamientos,
ternario, `defined(X)` / `defined X`) / `#elif` / `#else` / `#endif`
con anidamiento correcto. `#error` aborta la compilación con el
mensaje; `#warning` escribe en stderr y continúa; `#pragma` se acepta
pero se ignora. La sustitución de macros
ocurre a nivel de identificador. Las continuaciones de línea con
barra invertida + nueva línea se fusionan antes del análisis léxico,
así que funcionan tanto las `#define` en varias líneas como las
líneas fuente largas.

Hay un conjunto pequeño de macros predefinidas siempre disponibles:
`__FILE__` (el fichero fuente actual, como literal de cadena),
`__LINE__` (el número de línea actual), `__COUNTER__` (entero
monótono), `__DATE__` y `__TIME__` (cadenas de compilación);
etiquetas de plataforma `__APPLE__`, `__aarch64__`, `__arm64__`,
`__AICC__`, `__STDC__`, `__STDC_HOSTED__` (cada una a `1`);
`__STDC_VERSION__` (`201112L`); y las macros de tamaño LP64
`__SIZEOF_INT__`, `__SIZEOF_LONG__`, `__SIZEOF_SHORT__`,
`__SIZEOF_POINTER__`, `__SIZEOF_SIZE_T__`, `__SIZEOF_PTRDIFF_T__`,
`__LP64__`.

`_Pragma("...")` se analiza y se descarta (equivale a `#pragma`).
`#pragma once` sí surte efecto — la ruta se recuerda y los
siguientes `#include` del mismo archivo se saltan. `#include_next`
se acepta y se trata como `#include`. `#line N "file"` remapea la
línea/ruta de los tokens posteriores (afecta a `__LINE__` /
`__FILE__` y a los diagnósticos). `#embed "file"` / `#embed <file>`
de C23 lee el archivo como bytes crudos y se expande a una lista
de literales enteros separada por comas — útil para empotrar un
blob binario en `static const unsigned char buf[] = { #embed "blob" };`.

`__has_include(<foo.h>)` usa las mismas rutas de búsqueda que un
`#include` real y devuelve `1` o `0`. `__has_feature(...)` /
`__has_builtin(...)` / `__has_attribute(...)` devuelven siempre
`0` para que los shims de compatibilidad caigan en el camino
portable. El identificador C99 `__func__` se expande al nombre
de la función envolvente como un literal de cadena anónimo.

Un puñado de `__builtin_*` de GCC/clang vienen predefinidos como
macros: `__builtin_expect(e, v)` devuelve `e`,
`__builtin_unreachable()` se convierte en `(void)0`,
`__builtin_constant_p(x)` y `__builtin_types_compatible_p(a, b)`
devuelven siempre `0`, y `__builtin_offsetof(T, m)` usa el clásico
truco del puntero nulo. También se proveen builtins de conteo de bits
vía macros de expresiones-sentencia: `__builtin_popcount` /
`__builtin_popcountl` / `__builtin_popcountll` (bits a 1),
`__builtin_clz` / `__builtin_clzl` / `__builtin_clzll` (ceros
iniciales), `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`
(ceros finales), `__builtin_ffs` / `__builtin_ffsl` / `__builtin_ffsll`
(posición del 1 menos significativo, base 1; 0 si la entrada es 0),
`__builtin_parity` / `__builtin_parityl` / `__builtin_parityll`
(paridad del popcount), `__builtin_bswap16` / `__builtin_bswap32` /
`__builtin_bswap64` (inversión de bytes), y `__builtin_abs` /
`__builtin_labs` / `__builtin_llabs` (valor absoluto).
El `nullptr` de C23 también es una macro
predefinida que se expande a `((void*)0)`, y `<stddef.h>` ofrece
`nullptr_t` como alias de `void *`.

Los flags `-D name[=val]` y `-U name` de la línea de comandos se
aplican a la tabla de macros antes del preprocesado, siguiendo
las convenciones de cc/gcc.

Tanto `#parámetro` (convierte el texto fuente del argumento en un
literal de cadena C) como `a ## b` (pega el texto de dos tokens y
lo vuelve a tokenizar) se admiten en el cuerpo del macro.

### Cabeceras incluidas

`include/` contiene prototipos recortados para código que llama a la
libc:

```
```

No son cabeceras C99 completas: solo declaran el puñado de funciones
/ tipos que las propias fuentes de aicc (y los helpers de test)
utilizan. `stdin`/`stdout`/`stderr` se expanden como macros a
`__stdinp`/`__stdoutp`/`__stderrp` reales de Darwin, para que el
enlazador dinámico los resuelva.
`stddef.h` también define `offsetof(T, m)` (con el clásico
`&((T*)0)->m`, que aicc pliega al desplazamiento entero en la
generación de código).

---

## Auto-hospedaje

`make selfhost` reproduce el clásico bootstrap de 3 etapas:

```
stage-1 aicc ← cc     (el compilador del sistema arranca aicc)
stage2/aicc  ← aicc   (aicc compila su propia fuente)
stage3/aicc  ← stage2/aicc
```

y compara el ensamblador de la etapa 2 con el de la etapa 3. Son
**idénticos byte a byte** — el clásico punto fijo de corrección del
compilador. Ambos binarios auto-hospedados también pasan la suite
completa de tests con
`AICC=./stage2/aicc ./test/test.sh`.

---

## Lo que aicc **no** hace

- **Funciones**: sin `inline`, sin funciones anidadas.
- **Optimización**: sin asignador de registros — cada expresión
  pasa por la pila push/pop; un único peephole fusiona un
  `push();pop(reg);` adyacente a `mov reg, x0`, y nada más. Los
  valores se extienden (signo o cero) a 64 bits al cargar y se
  truncan al guardar. El código es grande pero correcto.
- **Info de depuración**: sólo números de línea DWARF (directivas
  `.file` / `.loc` por sentencia, que el ensamblador del sistema
  convierte en una tabla `__debug_line` en el Mach-O). Suficiente
  para que `lldb` ponga breakpoints por línea C; sin info de
  variables ni de tipos.
- **Recuperación de errores**: un `setjmp` / `longjmp` alrededor de
  cada declaración a nivel de fichero permite continuar tras un
  error. Saltamos al siguiente punto de sincronización (`;` o `}`)
  y reunimos hasta 20 errores por invocación antes de rendirnos.
  La granularidad es deliberadamente gruesa: un error dentro de un
  bloque sigue saliendo de la declaración que lo contiene. Ante
  `undefined variable`, aicc recorre los bindings visibles por
  distancia de edición y añade `did you mean '…'?` cuando el
  candidato más cercano parece un typo plausible.
  `-fdiagnostics-format=json` cambia el bloque coloreado por un
  objeto JSON por diagnóstico separado por saltos de línea, útil
  para integraciones de editor / IDE.
- **Diagnósticos**: los errores llevan prefijo
  `path:line:col: error: ...` con la línea fuente ofensora y un `^`
  debajo. Se pinta con color cuando stderr es un TTY (desactivable
  con `NO_COLOR=1`). Hay un pequeño framework de advertencias
  (las cuatro vienen también en `-Wall`): `-Wunused-variable` avisa
  sobre locales con nombre que nunca se leen; `-Wshadow` avisa
  cuando una declaración local reutiliza un nombre ya visible;
  `-Wreturn-type` avisa cuando una función no-`void` cae del
  cuerpo sin `return` (`main` queda exento); `-Wformat` cuenta los
  `%…` en la cadena de formato literal de `printf`/`fprintf`/
  `sprintf`/`snprintf`/`dprintf` y avisa si el número de
  argumentos variádicos suministrados no coincide. `-Wno-<nombre>`
  apaga un aviso concreto; `-Werror` convierte las advertencias en
  errores duros. Los nombres que empiezan por `_` quedan exentos.

---

## Estructura del proyecto

```
src/           fuentes de aicc (~6000 líneas, 6 .c + aicc.h)
  aicc.h         declaraciones compartidas: Token, Type, Node, Obj, Relocation
  tokenize.c     lexer, escapes, seguimiento de inicio de línea
  preprocess.c   #include / #define / condicionales, expansión de macros
  parse.c        parser descendente recursivo, chequeo de tipos, const-expr
  type.c         fábricas de Type, visitante add_type
  codegen.c      emisor directo a arm64 (sin IR)
  main.c         driver: args → tokenize → preprocess → parse → codegen

include/         cabeceras mínimas
test/            tests de integración
  test.sh          driver assert / assert_raw / assert_file
  driver.c         helpers invocables desde tests compilados con aicc
  programs/        programas .c completos compilados end-to-end
docs/
  architecture.md  recorrido del pipeline
CONTRIBUTING.md  flujo de trabajo + las tres puertas de aceptación
.github/
  workflows/ci.yml GitHub Actions: `make verify` en macOS arm64
Makefile         `make`, `make test`, `make selfhost`,
                 `make verify`, `make compile_commands.json`,
                 `make clean`
```

---

## Historia de desarrollo

aicc se construyó en ~45 commits de git incrementales, cada uno
añadiendo una característica verificable (una «etapa»). El orden
aproximado: `return` de entero → aritmética → parser descendente →
flujo de control → variables → punteros → arreglos → funciones →
tipos → preprocesador → auto-hospedaje. Cada mensaje de commit
describe lo que añade y, cuando corresponde, los detalles de ABI /
ensamblador en los que se apoya.

Para ver la lista:

```sh
git log --oneline --reverse | head -60
```
