# AICC — Artificial Intelligence C Compiler

**Lire ceci en :** [English](README.md) · [中文](README.zh.md) · Français · [Deutsch](README.de.md) · [Español](README.es.md) · [Русский](README.ru.md) · [日本語](README.ja.md) · [한국어](README.ko.md) · [العربية](README.ar.md)

Un petit compilateur C ciblant `arm64-apple-darwin` (macOS sur Apple
Silicon), écrit depuis zéro et construit en ~90 étapes incrémentales.
Le sous-ensemble de C pris en charge est suffisamment large pour que
aicc se compile **lui-même**, octet pour octet identique entre deux
générations.

Le compilateur a été conçu et implémenté en collaboration entre un
humain au volant et un assistant IA, une petite étape par commit git :
c'est d'où vient le « AI » dans le nom.

---

## Démarrage rapide

```sh
make                          # construit ./aicc avec le cc du système
make test                     # lance la suite de tests
make selfhost                 # recompile aicc avec aicc deux fois et compare
make verify                   # acceptation : test + selfhost + stage2 tests
make bench                    # chronomètre une auto-compilation (20 itérations par défaut)
make compile_commands.json    # émet un fichier lisible par clangd/IDE
```

GitHub Actions lance `make verify` sur macOS arm64 à chaque push /
PR (voir [.github/workflows/ci.yml](.github/workflows/ci.yml)).

Compiler puis exécuter un programme :

```sh
./aicc hello.c -o hello.s        # ou : ./aicc hello.c > hello.s
cc -o hello hello.s
./hello
```

Mode inline pour tester rapidement :

```sh
./aicc -e 'int main() { return 42; }' -o tmp.s && cc -o t tmp.s && ./t; echo $?
```

Ajouter des chemins de recherche d'en-têtes système avec `-I` :

```sh
./aicc -I vendor/include foo.c -o foo.s
```

Passer `-c` fait transmettre la sortie au `as` système et produit
directement un fichier objet Mach-O :

```sh
./aicc -c foo.c -o foo.o
cc -o foo foo.o
```

`-E` s'arrête après le prétraitement et imprime le flux de tokens
résultant sur stdout (utile pour inspecter les expansions de
macros).

Sortie de dépendances via la famille `-M` habituelle : `-M` imprime
une règle Makefile listant chaque fichier tiré par `#include` ;
`-MM` enlève les en-têtes système de la liste ; `-MD` compile
normalement *et* écrit un `.d` à côté. `-MF <fichier>` pilote le
chemin de sortie et `-MT <cible>` remplace la cible. Pratique pour
un `make -include .d` incrémental.

Les options Makefile fréquentes (`-std=`, `-Wall`/`-W…`, `-f…`,
`-O…`, `-g`, `-pipe`, `-pthread`, `-ansi`, `-pedantic`, `-m…`,
`-L…`, `-l…`, `-Wl,…`, `-S`) sont acceptées et ignorées
silencieusement pour qu'aicc s'insère dans un script de build
existant sans renommage préalable.

Un « `-` » en position de `<file>` lit depuis l'entrée standard.
De façon symétrique, `-o -` écrit la sortie sur stdout. Les
response files sont également acceptés : préfixez un chemin d'un
`@` (par exemple `aicc @build.flags foo.c`), aicc insère le
contenu du fichier dans argv à raison d'un argument par ligne.

---

## Ce que aicc prend en charge

### Types

| Catégorie | Détails |
|---|---|
| Scalaires | `void`, `char` (1 octet), `_Bool` (1), `short` (2), `int` (4), `long` (8), `float` (4), `double` (8 ; `long double` y est mappé aussi). `<stdbool.h>` fournit `bool`/`true`/`false`. `3.14`, `1e6` → `double` par défaut, suffixe `f`/`F` pour `float`. |
| Dérivés | pointeurs, tableaux (multi-dimensionnels), pointeurs de fonction |
| Agrégats | `struct` et `union` (avec étiquettes, déclarations avant, récursion du type `struct Cell { struct Cell *next; }`, `struct { ... };` / `union { ... };` anonymes imbriqués dont les membres sont accessibles directement sur l'agrégat extérieur, champs de bits `int x:3;` / `unsigned x:4;` — lecture par décalage + extension de signe (signé) ou extension zéro (non signé), écriture par lecture-modification-écriture de l'unité de stockage, et tableau flexible `T xs[];` en queue de struct qui contribue 0 octet à `sizeof`) |
| Nommés | `typedef`, `enum` |
| Qualificateurs | `const`, `volatile`, `restrict`, `inline`, `_Noreturn`, `_Thread_local` / `__thread` / `thread_local` (mots-clés TLS acceptés, ramenés à du `static` — aicc est mono-thread), `_Alignas`, `_Atomic` / `_Atomic(T)` (tous acceptés, sans effet — aicc est mono-thread et les atomiques dégénèrent en opérations ordinaires) ; `signed` / `unsigned` avec sémantique unsigned complète — chargements zéro-étendus, `udiv`/`urem`, `lsr` pour le décalage à droite, comparaisons `lo`/`ls`/`hi`/`hs`, élargis selon les conversions arithmétiques usuelles de C. Les alias GCC à double soulignement sont acceptés partout : `__const__`, `__volatile__` / `__volatile`, `__restrict__` / `__restrict`, `__signed__`, `__inline__` / `__inline`, `__extension__` (ignoré silencieusement). Les instructions `asm` / `__asm__` sont analysées puis ignorées. |
| Classes de stockage | `static` (portée fichier et fonction), `extern` |
| Inférence de type | `auto` (C23) et `__auto_type` (extension GCC) : type déduit de l'initialiseur, équivalent à `typeof(initialiseur)`. Un initialiseur est obligatoire. |
| Combinaisons de spécificateurs | `long long`, `short int`, `int const`, etc. (indépendant de l'ordre) |

### Opérateurs

Tous les `+ - * / %`, `== != < <= > >=`, `& | ^ << >>`, `&& ||`
(court-circuit), `! ~`, les unaires `+ -`, `&` pour l'adresse et `*`
pour le déréférencement, pré/post `++` et `--`, chaque affectation
composée (`+= -= *= /= %= &= |= ^= <<= >>=`), l'opérateur virgule,
le ternaire `?:`, `sizeof(expr)` et `sizeof(type)`, `_Alignof(expr)` et `_Alignof(type)` (alias : `alignof` / `__alignof__`), `typeof(expr)` et `typeof(type)`
(utilisables dans un déclarateur), les expressions-instructions GCC
`({ stmts; expr; })`, les conversions à la C `(type)expr`, `a.b`, `a->b`, `a[i]`.

### Littéraux

Entiers en décimal, `0x…` hexadécimal, `0…` octal, et `0b…`
binaire à la GCC, avec suffixes `L` / `U` optionnels (acceptés mais
non différenciés). Littéraux flottants en décimal (`3.14`, `1e6`)
et en hexadécimal-avec-exposant (`0x1.8p+2`) ; suffixe `f`/`F`
pour `float`. Les séparateurs de chiffres C23 sont acceptés dans
tous les littéraux numériques — `1'000'000`, `0xff'ff'ff`,
`0b1010'1010`, `1'500.0e-3` — les apostrophes sont éliminées à
la tokenisation. Littéraux de caractère `'a'` y compris les
échappements courants
(`\a \b \t \n \v \f \r \0 \\ \' \"`). Les littéraux chaîne
`"hello\n"` deviennent des globales anonymes. Les littéraux chaîne
adjacents sont concaténés au moment de l'analyse lexicale
(`"ab" "cd"` → `"abcd"`). Les variantes larges et Unicode sont
toutes supportées : `L"…"` / `wchar_t` sont mappés sur `int`
(4 octets), `U"…"` / `char32_t` sur `unsigned int`, `u"…"` /
`char16_t` sur `unsigned short` (2 octets), et `u8"…"` reste
étroit. Chaque code-point est stocké en little-endian dans un slot
de la largeur correspondante. Les formes caractère `L'c'`, `U'c'`,
`u'c'`, `u8'c'` évaluent de même au code-point correspondant.

### Instructions

`if`/`else`, `while`, `do { ... } while (cond);`, `for` (incluant la
forme C99 `for (int i = 0; …; )`), `switch`/`case`/`default` (les
étiquettes `case` acceptent toute expression constante, y compris les
noms d'énumérateurs ; les étiquettes de plage GCC `case LO ... HI:`
sont aussi prises en charge), `break`, `continue`, `goto` avec étiquettes
(références avant résolues), `return` (avec ou sans valeur), blocs
`{ … }`, instructions expression, instructions vides.

Les labels-as-values de GCC sont aussi pris en charge : `&&label`
donne un `void *` pointant sur l'étiquette, et `goto *expr;` y saute
indirectement — utile pour les boucles d'interpréteur threadées.

### Déclarations et initialiseurs

```c
int g = 42;                     // global scalaire évalué à la compilation
int arr[] = {1, 2, 3};          // tableau, taille déduite
int a[10] = {[5] = 42};         // initialiseur désigné de tableau
char msg[] = "hello";           // tableau de char à partir d'un littéral
char *tbl[] = {"a", "b", "c"};  // tableau de pointeurs vers littéraux
struct Point p = {.y = 7, .x = 5};  // initialiseur désigné de struct
static Type ty_int = {.kind = TY_INT, .size = 4, .align = 4};
int *p = (int[]){10, 20, 30};        // littéral composé (anonyme)
f(&(struct Point){5, 7});            // adresse d'un littéral composé
```

Les déclarations locales supportent les mêmes formes entre accolades
(tableaux et structs) ; l'initialisation en accolades d'un struct
met d'abord tout à zéro, puis applique les champs donnés. Les
globales pointeur ou tableau peuvent s'initialiser depuis `&var` ou
depuis des littéraux chaîne, produisant les bonnes relocations.

`_Static_assert(expr, "msg");` est honoré au niveau fichier comme au
niveau bloc : l'expression est évaluée à l'analyse, et la compilation
s'interrompt avec `error: static assertion failed: msg` si elle vaut 0.
La forme sans message C23 `_Static_assert(expr);` ainsi que l'alias
`static_assert` sont également acceptés.

`_Generic(ctrl, T1: e1, T2: e2, default: eN)` choisit le bras dont
le type d'association correspond à celui de `ctrl` ; la
correspondance est structurelle (kind + base pointeur/tableau).
Les autres bras sont analysés puis ignorés. Le builtin GCC
`__builtin_choose_expr(const_expr, then, else)` est similaire mais
sélectionne sur une condition entière connue à la compilation ; le
bras non choisi est analysé mais ni typé ni évalué.

Les tableaux de taille variable (VLA) sont supportés en portée
fonction : `T arr[n]` où `n` est une expression runtime alloue sur
la pile (`sub sp, sp, taille` arrondi à 16 octets) ; l'allocation
est libérée à la sortie de la fonction (l'épilogue réinitialise
`sp` depuis `x29`). aicc réécrit la déclaration en un slot `T *` et
émet une instruction `ND_VLA_ALLOC` qui enregistre le nouveau `sp`
dans le slot. Contrepartie pratique : `sizeof(arr)` renvoie la
taille d'un pointeur plutôt que celle de l'allocation réelle —
l'indexation et la décroissance pointeur fonctionnent normalement.
Les paramètres à type variable comme `int f(int n, int a[n])`
parsent aussi : les paramètres précédents sont liés dans la portée
de la liste de paramètres pendant que les suivants sont analysés,
et les paramètres tableau (taille fixe ou VLA) sont rabattus sur
`T *` en sortie, comme en C standard.

Les spécificateurs d'attributs sont acceptés dans les deux formes,
`__attribute__((...))` de GCC et `[[name(...)]]` de C23 / C++11,
à tous les emplacements où les en-têtes tiers ou le code C23 moderne
les placent (avant un déclarateur, entre `struct`/`union` et
l'étiquette, après un déclarateur, ou en position d'instruction
pour `[[fallthrough]];`). La plupart des attributs sont consommés
puis ignorés, mais deux sont honorés sur les types struct : `packed`
(et `__packed__`) supprime le padding entre membres et force
l'alignement du struct à 1 ; `aligned(N)` (et `__aligned__(N)`)
relève l'alignement — et donc le `sizeof` — à au moins N. Les deux
positions (avant l'étiquette et après `}`) sont reconnues.

`_Alignas(N)` (équivalent à `__attribute__((aligned(N)))`) sur une
déclaration de variable relève l'alignement de stockage de cette
variable : les globales obtiennent un `.p2align` plus fort et les
locales sont placées à un offset de pile arrondi à N. `#pragma pack(N)`,
`#pragma pack(push, N)`, `#pragma pack(pop)` et `#pragma pack()`
plafonnent l'alignement des membres pour toute définition de struct
qui suit, à la position où le pragma apparaît ; le préprocesseur
injecte un marqueur dans le flot de tokens pour que chaque struct
récupère la valeur de pack active à sa position source.

### Fonctions

Définitions, prototypes (`int f(int, int);`) et appels récursifs.
Les 8 premiers paramètres passent par `x0`–`x7` conformément à l'ABI
Darwin arm64. Les appels variadiques (par ex. `printf`) passent les
arguments variadiques sur la pile selon la convention d'Apple, donc
`printf("%d\n", 42)` appelle réellement le `printf` de la libc. La
réception de variadiques passe par un `va_list`/`va_start`/`va_arg`/
`va_end` intégré (via `<stdarg.h>`).

Les structs de toute taille peuvent être passés et retournés par
valeur. Deux chemins selon AAPCS64 : ≤ 16 octets — découpés en un
ou deux GPR consécutifs (8 octets de poids faible d'abord), et au
retour l'appelant spille `x0`/`x1` dans un emplacement relatif à
x29. > 16 octets — chemin « pointeur caché » : l'appelant memcpy
l'argument dans un tampon côté appelant et passe son adresse comme
un pointeur ordinaire, et pour le retour il confie au callee
l'adresse du tampon de destination via `x8` — le callee y écrit
directement avant `ret`.

Les définitions de fonction K&R à l'ancienne sont également
acceptées :

```c
int add(a, b)
    int a;
    int b;
{ return a + b; }
```

La liste de paramètres n'est qu'un enchaînement d'identifiants ;
les types viennent des déclarations entre `)` et `{`. Les noms
absents de cette liste gardent le `int` implicite. Les paramètres
entiers étroits (`char`, `short`) et `float` fonctionnent aussi :
les promotions par défaut à l'appel (char/short → int, float →
double) remplissent le registre, et l'appelé relit son type étroit
déclaré depuis ce même registre.

Les pointeurs de fonction fonctionnent de bout en bout et les
déclarateurs complexes se composent (`int (*p)[3]`, `int
*(*fp)(int *)`, `int (*pick())[3]` — pointeur sur tableau,
pointeur sur fonction renvoyant un pointeur, fonction renvoyant
un pointeur sur tableau — tous analysent et s'exécutent) :
`int (*fp)(int, int) = add; fp(1, 2);`. Les tableaux de pointeurs de
fonction aussi.

### Préprocesseur

`#include "file"` est résolu relativement au répertoire du fichier
qui inclut. `#include <file>` parcourt une petite liste de chemins
de recherche (actuellement le dossier `include/` fourni plus un chemin
absolu vers ce dépôt). `#define NOM body` crée des macros « objet » ;
un body vide compte tout de même comme « défini » (les gardes
d'inclusion fonctionnent donc). `#define F(a, b) body` crée des
macros fonctionnelles ; les arguments sont délimités au site d'appel
par comptage des parenthèses, substitués positionnellement dans le
body, et le résultat est rescanné pour expansion des macros imbriquées.
Un `...` en fin de liste de paramètres rend le macro variadique ; le
reste des arguments atterrit dans `__VA_ARGS__` et peut être transmis
tel quel. `__VA_OPT__(tokens)` (C23/GCC) se développe en `tokens` si
`__VA_ARGS__` est non vide, sinon en rien ; zéro argument variadique est
permis sans virgule finale. `#undef` masque une macro en
non-défini. `#ifdef` / `#ifndef` / `#if` (expression constante C
complète : arithmétique, comparaisons, `&&`/`||`/`!`, bit à bit,
décalages, ternaire, et `defined(X)` / `defined X`) / `#elif` /
`#else` / `#endif` avec imbrication correcte. `#error` arrête la
compilation avec le message ; `#warning` écrit sur stderr et continue ;
`#pragma` est accepté mais ignoré. Le remplacement
de macro est au niveau identifiant. Les continuations de ligne
antislash-retour sont fusionnées avant l'analyse lexicale, donc les
`#define` sur plusieurs lignes et les longues lignes sources marchent.

Un petit ensemble de macros prédéfinies est toujours disponible :
`__FILE__` (le fichier source courant, sous forme de littéral
chaîne), `__LINE__` (le numéro de ligne courant), `__COUNTER__`
(entier monotone), `__DATE__` et `__TIME__` (chaînes de
compilation) ; étiquettes plate-forme `__APPLE__`, `__aarch64__`,
`__arm64__`, `__AICC__`, `__STDC__`, `__STDC_HOSTED__` (chacune à
`1`) ; `__STDC_VERSION__` (`201112L`) ; et les macros de taille
LP64 `__SIZEOF_INT__`, `__SIZEOF_LONG__`, `__SIZEOF_SHORT__`,
`__SIZEOF_POINTER__`, `__SIZEOF_SIZE_T__`, `__SIZEOF_PTRDIFF_T__`,
`__LP64__`.

`_Pragma("...")` est analysé puis ignoré (comme `#pragma`).
`#pragma once` est pris en compte — le chemin du fichier est noté
et les `#include` ultérieurs du même fichier sont sautés.
`#include_next` est accepté et traité comme `#include`. `#line N
"file"` renumérote la ligne / renomme le fichier pour les tokens
suivants (affecte `__LINE__` / `__FILE__` et les diagnostics).
`#embed "file"` / `#embed <file>` de C23 lit le fichier en octets
bruts et se développe en une liste de littéraux entiers séparés
par des virgules — pratique pour inclure un blob binaire dans un
`static const unsigned char buf[] = { #embed "blob" };`.

`__has_include(<foo.h>)` utilise les mêmes chemins de recherche
que `#include` et renvoie `1` ou `0`. `__has_feature(...)` /
`__has_builtin(...)` / `__has_attribute(...)` renvoient toujours
`0`, ce qui fait retomber les shims de compatibilité sur leur
chemin portable. L'identifiant C99 `__func__` s'étend en un
littéral chaîne anonyme contenant le nom de la fonction englobante.

Une poignée de `__builtin_*` GCC/clang sont enregistrés comme
macros prédéfinies : `__builtin_expect(e, v)` renvoie `e`,
`__builtin_unreachable()` devient `(void)0`,
`__builtin_constant_p(x)` et `__builtin_types_compatible_p(a, b)`
renvoient toujours `0`, et `__builtin_offsetof(T, m)` utilise la
ruse classique du pointeur nul. Des builtins de comptage de bits et
utilitaires sont également fournis via des macros à expression-instruction :
`__builtin_popcount` / `__builtin_popcountl` / `__builtin_popcountll`
(bits à 1), `__builtin_clz` / `__builtin_clzl` / `__builtin_clzll`
(zéros de tête), `__builtin_ctz` / `__builtin_ctzl` / `__builtin_ctzll`
(zéros de queue), `__builtin_ffs` / `__builtin_ffsl` / `__builtin_ffsll`
(position du bit 1 de poids faible, base 1 ; 0 si l'entrée vaut 0),
`__builtin_parity` / `__builtin_parityl` / `__builtin_parityll`
(bit de parité du popcount), `__builtin_bswap16` / `__builtin_bswap32`
/ `__builtin_bswap64` (inversion d'octets), et `__builtin_abs` /
`__builtin_labs` / `__builtin_llabs` (valeur absolue).
Le `nullptr` de C23 est lui aussi
une macro prédéfinie développée en `((void*)0)`, et `<stddef.h>`
expose `nullptr_t` comme alias de `void *`.

Les options `-D name[=val]` et `-U name` de la ligne de commande
s'appliquent à la table des macros avant le prétraitement, ce qui
colle aux conventions cc/gcc.

Dans le body d'un macro, `#param` (stringification du texte source de
l'argument en littéral C) et `a ## b` (concaténation textuelle de
deux jetons puis retokenisation) sont tous deux pris en charge.

### En-têtes fournis

`include/` contient des prototypes minimaux pour le code qui appelle
la libc :

```
```

Ce ne sont pas des en-têtes C99 complets — ils déclarent uniquement
les quelques fonctions/types que les sources de aicc (et les
helpers de test) utilisent réellement. `stdin`/`stdout`/`stderr` sont
des macros qui se développent en `__stdinp`/`__stdoutp`/`__stderrp`
de Darwin pour que l'éditeur de liens dynamique trouve les symboles.
`stddef.h` fournit aussi `offsetof(T, m)` (via l'astuce classique
`&((T*)0)->m`, que aicc replie en l'offset entier à la génération).

---

## Auto-hébergement

`make selfhost` reproduit l'amorçage classique en 3 étapes :

```
stage-1 aicc ← cc     (le compilateur système amorce aicc)
stage2/aicc  ← aicc   (aicc compile ses propres sources)
stage3/aicc  ← stage2/aicc
```

puis compare l'assembleur de l'étape 2 avec celui de l'étape 3. Ils
sont **identiques octet pour octet** — le point fixe classique de
correction du compilateur. Les deux binaires auto-hébergés passent
aussi toute la suite de tests avec
`AICC=./stage2/aicc ./test/test.sh`.

---

## Ce que aicc **ne fait pas**

- **Fonctions** : pas de `inline`, pas de fonctions imbriquées.
- **Optimisation** : pas d'allocateur de registres — chaque
  expression aller-retour via la pile push/pop ; un unique
  peephole fusionne `push();pop(reg);` quand ils sont adjacents,
  c'est tout. Les valeurs sont étendues en signe / à zéro à 64
  bits au chargement et tronquées au stockage. Le code est
  volumineux mais correct.
- **Infos de debug** : uniquement les numéros de ligne DWARF
  (directives `.file` / `.loc` par instruction source, que le `as`
  système transforme en table `__debug_line` dans le Mach-O).
  Suffit pour poser des points d'arrêt `lldb` ; pas d'info
  variables/types.
- **Récupération d'erreurs** : un `setjmp` / `longjmp` entoure
  chaque déclaration au niveau fichier, ce qui permet de continuer
  après une erreur. On saute jusqu'au prochain point de sync (`;`
  ou `}`) et on collecte jusqu'à 20 erreurs par invocation avant
  d'abandonner. La granularité reste grossière : une erreur
  imbriquée sort toujours de la déclaration englobante. Sur
  `undefined variable`, aicc scanne les bindings en scope par
  distance d'édition et ajoute `did you mean '…'?` quand un
  candidat proche ressemble à une faute de frappe.
  `-fdiagnostics-format=json` remplace le bloc en-tête/caret coloré
  par un objet JSON séparé par des sauts de ligne par diagnostic,
  pour les intégrations éditeur / IDE qui préfèrent un flux
  structuré.
- **Diagnostics** : les erreurs incluent `path:line:col: error: ...`
  avec la ligne source fautive ré-affichée et un `^` en dessous.
  Couleur appliquée quand stderr est un TTY (désactivable avec
  `NO_COLOR=1`). Un petit framework d'avertissements existe (les
  quatre sont aussi regroupés dans `-Wall`) : `-Wunused-variable`
  prévient des locaux jamais lus ; `-Wshadow` prévient quand une
  déclaration locale réutilise un nom déjà visible ; `-Wreturn-type`
  prévient quand une fonction non-`void` retombe en fin de bloc
  sans jamais rencontrer de `return` (`main` exempté) ; `-Wformat`
  compte les `%…` dans la chaîne de format littérale des appels
  `printf` / `fprintf` / `sprintf` / `snprintf` / `dprintf` et
  prévient quand le nombre d'arguments variadiques fournis ne
  correspond pas. `-Wno-<nom>` désactive un avertissement précis ;
  `-Werror` promeut les avertissements en erreurs dures. Les noms
  qui commencent par `_` sont exemptés.

---

## Arborescence du projet

```
src/           source de aicc (~6000 lignes, 6 .c + aicc.h)
  aicc.h         déclarations partagées : Token, Type, Node, Obj, Relocation
  tokenize.c     lexeur, échappements, suivi de début de ligne
  preprocess.c   #include / #define / conditionnels, expansion de macros
  parse.c        parseur descendant récursif, vérif. de types, const-expr
  type.c         fabriques de Type, visiteur add_type
  codegen.c      émetteur arm64 direct (pas d'IR)
  main.c         pilote : args → tokenize → preprocess → parse → codegen

include/         en-têtes système minimaux
test/            tests d'intégration
  test.sh          pilote assert / assert_raw / assert_file
  driver.c         helpers que les tests aicc peuvent appeler
  programs/        programmes .c compilés de bout en bout
docs/
  architecture.md  visite guidée du pipeline
CONTRIBUTING.md  workflow + les trois portes de validation
.github/
  workflows/ci.yml GitHub Actions : `make verify` sur macOS arm64
Makefile         `make`, `make test`, `make selfhost`,
                 `make verify`, `make compile_commands.json`,
                 `make clean`
```

---

## Historique du développement

aicc a été construit en ~45 commits git incrémentaux, chaque commit
ajoutant une fonctionnalité testable (une « étape »). L'ordre est en
gros : `return` entier → arithmétique → parseur descendant → flux de
contrôle → variables → pointeurs → tableaux → fonctions → types →
préprocesseur → auto-hébergement. Chaque message de commit décrit ce
qu'il ajoute et, si pertinent, les astuces ABI / assembleur utilisées.

Pour voir la liste :

```sh
git log --oneline --reverse | head -60
```
