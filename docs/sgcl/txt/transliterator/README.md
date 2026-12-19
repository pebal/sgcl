[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::transliterator

```cpp
#include <sgcl/txt/transliterate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class transliterator;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Text from one script to another by CLDR's transform rules (UTS #35 Part 2, section 10): `Привет мир` → `Privet mir`,
`Ελληνικά` → `Ellēniká`, Han in pinyin, Japanese kana in Hepburn, and the Latin of any of them in ASCII. A built-in
transform is found by its ID ([find](find.md): `Cyrillic-Latin`, `Any-Latin`, `Latin-ASCII`, a compound
`Any-Latin; Latin-ASCII`, a filter `[:Greek:] Greek-Latin`), a program's own is read from rules of the same syntax
([from_rules](from_rules.md)). It is ICU's `Transliterator` in what it does, and is held to ICU 78 over every
built-in transform (more than nine thousand cases); the rules are CLDR 46's, where ICU 78 carries CLDR 48's, and the
three places the two differ are named in the test. A program's rules are held to ICU 78's `uconv` over random rules
of segments, sets and quantifiers, and part from it in one place, a key that can match nothing
([from_rules](from_rules.md#notes)). Go has no transliteration in its standard library.

The built-in transforms are 64 of CLDR's: every script's transform to Latin that `Any-Latin` composes (Cyrillic,
Greek, Armenian, Georgian, Hebrew, Arabic, Syriac, Thaana, the Indic scripts through InterIndic, Thai, Hangul,
Hiragana, Katakana, Ethiopic (Williamson), Han), their transforms from Latin where CLDR defines them,
`Latin-ASCII`, `Any-Accents`, `Any-Publishing`, `Hiragana-Katakana` and `Fullwidth-Halfwidth`, with the steps they
call; and the library's own: `NFD`, `NFC`, `NFKD`, `NFKC`, `Lower`, `Upper`, `Title`, `Null`, `Remove`,
`Any-Latin`. CLDR's transforms of one language pair to another (BGN romanizations and the like) are read by
`from_rules` from a program's copy of the CLDR file.

## Rules

- Immutable: a copy shares it ([operator==](operator_cmp.md) says whether two are one), and any number of threads
  transform with one.
- A `transliterator` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::transliterator>` and `atomic_ref<txt::transliterator>`, compared by identity.
- A built-in transform's rules are compiled the first time it is found, and kept for the rest of the program.
- Thai words are parted by spaces where the program has the Thai dictionary ([dictionaries](../dictionaries.md)), as
  ICU parts them; without it Thai-Latin writes the words together.

## How it works

A transform is a list of steps run in turn over the whole text: a pass of conversion rules, another transform, a
normalization, a case mapping — each within a filter where one is given, the text outside it untouched but seen as
context. A pass of rules runs a cursor over the text: at each place, the first rule in order whose key matches there,
with its context before (what earlier rules wrote) and after, is applied; the cursor goes past what it wrote, or to the
rule's `|`, and the rules are tried again from the first; where none matches the cursor goes one code point on. The
rules that could match at a code point are found through an index by the first code point their key may take, so a pass
tries the rules that may begin with the code point at the cursor, not all of them (a rule that may begin with anything
is tried everywhere). Trying a rule costs the elements of its key and contexts it matches: a quantifier or a set
repeated in a context goes as far as the text lets it, so one place may cost the rest of the text. A segment, `( … )`,
is kept as its place in the text and copied only when its rule is written; a segment the match did not take writes
nothing. `Any-Latin` runs each run of one script by that script's transform, the text around it its context. A pass
keeps the text as code points, before and after its cursor, read from UTF-8 and written back 16 ASCII bytes at a time.
The compiled rules — their patterns, the index by first code point and the steps, each filter a record of its own that
the steps of the same filter share — are managed memory, so a transform let go of is counted by the collector's trigger;
the ranges of its sets of code points are plain memory, since sets of the same kind stand in the cache of the property
sets (`[:Greek:]`) kept once for the whole program.

A call is bounded three ways, every step and run together, and a text that passes a bound is answered with a
[transform_error](../transform_error/README.md) of the reason `limit_exceeded`, whose message names the bound — never
with a text whose rest was left as it was:

- **Growth**: the text may grow to 32 times its code points and 1 Mi more; an application that would pass that is
  the error.
- **Work**: 1 024 steps a code point of the text and 1 Mi, a step being an element of a pattern tried, a rule tried, a
  code point the cursor goes back over, each step's text (8 a code point for a normalization or a case mapping, which
  makes two copies of the text for the collector to free), and a quarter step a quantifier of a text of rules, once a
  call, for the memos of its quantified runs (a room of 80 bytes a quantifier, zeroed); finding the memos costs nothing,
  so a filter's run of many `::` steps costs work linear in their number. The built-in transforms stayed below it over
  all of Unicode and the ICU test vectors: measured, not proved, since their tables prove no bound. A rule of one code
  point or one set quantified (`a*`, `[a-z]+`) is read once over its run, however many places it is tried at, so `a* b`
  over a mebibyte of `a` is linear. A match the work cut short is the error wherever it stops, at the last code point of
  a pass or of a filter's run too, never a code point passed as if no rule matched; a transform a rule calls
  (`&Any-Upper($1)`) that runs out of the work answers the work's sentence.
- **Stall**: a rule applied 64 times at one place without the cursor moving on, or 16 applications a code point of a
  pass's text (and 64) that leave the cursor short of where it was. A rule that deletes text of the pass not read
  before, writing nothing, consumes it: that is progress, and a run of such deletions of any length is no stall.
  Deleting text the rules handed back through the cursor is not progress (ICU 78 stops it too): `a > | b…b; b > ;`
  with 64 `b` stops at one place.

The bounds are for rules that hand what they wrote back to themselves through the cursor, which can grow a text or
turn on one place without end; they hold a call's memory (a pass keeps its text as code points, 4 bytes each) and its
time to a multiple of its text. The growth bound is 32 because it must lie above the most a built-in transform makes
of one code point. That was measured by running every built-in over the whole of Unicode: at most 21 code points of
one at any step (U+FDFA inside `Any-Latin`, 18 by NFKD), so 32 gives U+FDFA repeated to any length its whole result
in every built-in, where the 16 the bound was before refused 209 716 copies of it in `to_ascii`. It is a measurement,
not a proof: some built-ins hand what they wrote back to their own rules (`Greek-Latin`, `Hebrew-Latin`, `Han-Latin`
and others that `Any-Latin` reaches), so no arithmetic over their tables puts the bounds out of reach, and every
built-in answers through `expected` as a program's rules do. The 1 Mi lets a short text grow as far as a program's
rules take it; the stall bound of 16 a code point is where ICU 78 stops a loop too, about 16 times the text. A program
cannot raise a bound: a text its own rules grow past 32 times is transformed in pieces, each with a bound of its own,
where the rules need no context across a cut; raising one is a change of the library that gives every call that much
more memory or time before it answers. The growth bound stops holding for the built-ins on the day a version of
Unicode or CLDR makes more than 32 code points of one at a step; the library's tests measure that over the whole of
Unicode.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](transliterator.md) | the identity, or the transform a literal of the program names |
| [find](find.md) | a built-in transform, or a compound of them, by its ID |
| [from_rules](from_rules.md) | a transform of rules in UTS #35's syntax |
| [transform](transform.md) | the text transformed, or the bound it passed |
| [inverse](inverse.md) | the transform the other way |
| [has_inverse](has_inverse.md) | whether it has one |
| [id](id.md) | its ID |
| [ids](ids.md) | the IDs of the built-in transforms |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two are one transform |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transliterator t("Any-Latin; Latin-ASCII");
    for (const char* text : {"Москва", "Αθήνα", "北京", "東京ですか", "Zażółć"}) {
        println("{}", t.transform(text).value());
    }
    return 0;
}
```

Output:

```text
Moskva
Athena
bei jing
dong jingdesuka
Zazolc
```

## See also

- [transliterate](../transliterate.md), [to_ascii](../to_ascii.md)
- [transform_error](../transform_error/README.md)
- [normalize](../normalize.md), [to_lower_full](../to_lower_full.md): steps a transform may take
