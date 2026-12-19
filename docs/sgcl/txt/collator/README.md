[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::collator

```cpp
#include <sgcl/txt/collate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class collator;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::collator` puts text in the order a reader expects, which is not the order the bytes fall in. Sorted by
bytes, a Polish list ends `ćma łoś źrebak żaba` — every letter with a mark after every letter without one — and
`Zebra` comes before `ada`, because a capital Z is byte 0x5A and a small a is 0x61. The algorithm of
[UTS #10](https://www.unicode.org/reports/tr10/) gives every character weights at three levels — the letter, the
accent, the case — and compares them a level at a time, so that a difference of letters settles the question before
an accent is looked at, and an accent before a capital: `ada < Ala < zebra`, the case never entering into it, and
`resume < RESUME < résumé`, the accent outranking the case.

A collator is a comparator and a sort key in one: [compare](compare.md) and
[operator()](operator_call.md) put two texts in order, and [key](key.md) gives the bytes that
compare the same way, for an index. It is ICU's `Collator` and Go's `collate.Collator`, with the order of the root
— CLDR's — and of 105 locales from CLDR, and Chinese, Japanese and Korean as [optional headers](../collation.md);
how much of a difference counts is a [strength](../strength.md), and the settings CLDR names are
[options](../collator-options.md). It also finds one text inside another counting as equal what it counts as equal
([find](find.md)), section 8 of the algorithm.

The locale is the same [locale](../locale/README.md) the case mappings take, and it is read as CLDR reads it: the
language, and its script and region where CLDR has an order of their own (`sr-Latn`, `fr-CA`, `zh-Hant`), so
`locale("pl")`, `locale("pl-PL")` and `locale("pl_PL.UTF-8")` are one and the same, and `zh-TW` sorts as `zh-Hant`.

## Rules

- A collator is a handle of one word to what it was made with, shared by its copies, cheap to copy; it is a
  comparator wherever one is asked for, a `std::sort` or the comparison of a
  [sorted_map](../../core/sorted_map/README.md).
- A `collator` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::collator>` and `atomic_ref<txt::collator>`, compared by identity: `==` compares the settings (two
  collators made with the same settings are equal, and a pattern prepared by one is taken by a text prepared by the
  other), but the atomic's compare-exchange compares the word, so two collators equal by `==` can still fail it.
- Nothing in a collator changes after it is built: one collator may be used by any number of threads at once.
  Everything it was given is settled where it is built, so a setting that was not asked for costs nothing.
- Whatever the strength, a text is the same text however it was written: the elements are worked out on the
  decomposed form, so `café` written with one code point and with two compare equal at every level.
- A program that uses a collator links every language's tailoring, since the locale arrives while the program runs;
  one that never names `collator` links none of this, and no compilation flag is involved either way. Chinese,
  Japanese and Korean are the exception: their orders are headers a program includes ([collation](../collation.md)).
- A sort key is a key of the library's version: an index of keys is rebuilt when the library changes (the change to
  CLDR's root changed many, below).

### The root order and a language's own

The root order is **CLDR's root**, the table of the standard (the DUCET) as CLDR writes it, and it already knows a
great deal: that a capital is the same letter, that an accent is a smaller difference than a letter, that `ł`
belongs beside `l`. A collator with no locale uses it, and for a list in no particular language it is the right
answer. A language then moves a handful of letters, and those differences come from **CLDR**:

| Language | What it moves |
|---|---|
| Polish | `ą ć ę ł ń ó ś ź ż` each become a letter of their own, right after the one they are made from |
| Danish, Norwegian | `æ ø å` come after `z`, and `aa` sorts as `å` (`da` and `no`; `nb` and `nn` are not tags of their own here) |
| Swedish | `å ä ö` come after `z`, in that order — which is not the Danish one |
| German | nothing: `ä ö ü` stay where `a o u` are, which is what the root order already does. Only a phone book puts them elsewhere, and that is a collation of its own, not the language's |
| Czech | `ch` is one letter, between `h` and `i` |
| Hungarian | `cs dz dzs gy ly ny sz ty zs` are each one letter |
| Spanish | `ñ` comes after `n` |
| Turkish | `ç ğ ı i ö ş ü` take their own places, and a dotless `ı` is not an `i` |

105 locales are in the tables: `aa`, `af`, `am`, `ar`, `as`, `az`, `bal`, `bal-Latn`, `be`, `bg`, `bn`, `bo`, `br`,
`bs`, `bs-Cyrl`, `ceb`, `chr`, `cs`, `cu`, `cy`, `da`, `dsb`, `dz`, `ee`, `el`, `eo`, `es`, `et`, `fa`, `fa-AF`,
`ff-Adlm`, `fi`, `fil`, `fo`, `fr-CA`, `fy`, `gl`, `gu`, `ha`, `haw`, `he`, `hi`, `hr`, `hsb`, `hu`, `hy`, `ig`, `is`,
`ka`, `kk`, `kk-Arab`, `kl`, `km`, `kn`, `kok`, `ku`, `ky`, `lkt`, `ln`, `lo`, `lt`, `lv`, `mk`, `ml`, `mn`, `mr`,
`mt`, `my`, `ne`, `no`, `nso`, `om`, `or`, `pa`, `pl`, `ps`, `ro`, `ru`, `se`, `si`, `sk`, `sl`, `smn`, `sq`, `sr`,
`sr-Latn`, `ssy`, `sv`, `ta`, `te`, `th`, `tk`, `tn`, `to`, `tr`, `ug`, `uk`, `ur`, `uz`, `vi`, `vo`, `wae`, `wo`,
`yi`, `yo`. A language not on it asks for nothing the root order does not already do: English, French, Italian and
Dutch are there by their absence. [tailored](tailored.md) says whether the library has an order of its own for the
locale it was given; where it has none, the collator falls back to the root order, which is an answer rather than a
failure. A locale is looked for as CLDR looks: with its script and region filled in by the likely subtags, then
without its script where that is the language's usual one (`fr-CA`), then without its region (`sr-Latn`, `zh-Hant`),
then the language alone — but not where the script is one the language is not usually written in: `pa-Arab` is not
`pa`.

### Scripts in an order of their own

A language may move whole scripts as well as letters: `[reorder]` in CLDR. Ukrainian, Russian and Serbian put the
Cyrillic letters before the Latin ones, Arabic and Persian the Arabic ones, Greek the Greek, each of the ten Indic
scripts comes first in its own language and the other nine follow in an order of its own, Chinese puts the
ideographs first and Japanese Latin, then the kana, then the ideographs. Fifty of the locales ask for it. The groups
CLDR moves are the spaces, the punctuation, the symbols, the currency signs, the digits and every script, and they
stay in front of what a language moves unless it names them. Within one script nothing changes: what moves is a
list that mixes scripts (the second program of the example below).

A script that moves is a run of whole high bytes of the first weight — the generator numbers the root so — and the
order a language asks for is one table of 256 bytes, read once an element; a language that asks for no order of
scripts reads its weights as they stand and pays nothing.

### What changed with CLDR's root

Before CLDR's root the root was the DUCET as the UCA writes it. CLDR's root is the same order of the same weights
with four differences (the first three rows below), and with it came the orders of scripts; every row is a change of
what a collator answers:

| Where | Before (the DUCET) | Now (CLDR's root) |
|---|---|---|
| [punctuation::shifted](../punctuation.md) | spaces, punctuation **and symbols** weigh only at the fourth level | spaces and punctuation (CLDR's `maxVariable`, `punct`); `+ < = © ° ×` count at the first level: `"a+b"` is not `"ab"` |
| U+FFFE and U+FFFF | weighed as any noncharacter | the lowest and the highest letters |
| Tibetan | — | ten contractions of the subjoined RA and LA with the vowel signs |
| A list that mixes scripts, in a language that asks for an order of them | the root's order of scripts, Latin first | the language's (above) |
| [tailored](tailored.md) of `ru bg sr el he ka am chr lo mn ne` | `false` | `true` |
| Sort keys | — | other bytes for all of the above: an index of keys is rebuilt |

A list in one script with the punctuation counted sorts as it did.

### Chinese, Japanese and Korean

Their orders are optional headers, [sgcl/txt/collation/](../collation.md): Chinese by pinyin, by strokes, by Bopomofo
and by radical and strokes, which is the [collation type](../collation_type.md) a collator asks for (`zh-u-co-stroke`)
or its language's default (`zh-TW` sorts by strokes); Japanese with its length mark read as the vowel it lengthens;
Korean with each hanja beside the syllable of its reading. Without the header a collator of those languages sorts by
the root order and says so with [tailored](tailored.md).

### What is not implemented

`[suppressContractions]` and `[normalization on]` are read and not honoured; neither changes an answer here, the
first because the contractions it names are the root's and the second because every text is treated as though it
were normalized in any case. A caller's own order of scripts (CLDR's `kr`, ICU's `setReorderCodes`) and shifting the
symbols too (`kv`) are not settings of a collator.

### The tables

The tables, as `tools/unicode_tables.py` prints them: 255.6 KB for CLDR's root order (42.3 KB for the letters whose
weight runs with the code point, 158.8 KB for the pool of the others and its index, 27.2 KB for the index's own
table, 26.5 KB for the 974 contractions, 0.8 KB for the ideographs weighed by arithmetic), 112.1 KB for the 105
locales and 6.8 KB for their orders of scripts. The CJK collations are optional headers of their own
([collation](../collation.md)).

A language needs somewhere to put its own letters, so the root's weights are held apart: between two neighbouring
letters of the root there are 65536 places at the first level, 128 at the second and 1024 at the third. That costs
nothing in the tables — the root's weights are stored as the standard writes them and shifted where they are
compared.

### What it is held to

The root order is held to `CollationTest_CLDR` of CLDR, every one of its lines — 204519 with the
punctuation counted and 225756 shifted — a list of texts in
the order the root puts them, where each must compare at or before the one after it, and its key must compare the
same way byte by byte, with the punctuation counted and shifted. The test header carries every third line; the whole
files are run by hand before a change lands.

The orders of scripts and the CJK collations are held to ICU 78: every language that asks for an order of scripts,
over its own letters and the letters of twenty other scripts, and each CJK order over ideographs sampled across it,
kana, hanja, Bopomofo and pinyin.

The tailorings are held to **ICU**, which is the same standard from other hands and other data: 80 languages and
4663 texts, each language's own letters in the order ICU sorts them. The eight languages for which ICU carries no
tailoring of its own are named in the generated header and left out of that comparison — Church Slavonic among
them, which CLDR 46 has and the data ICU 78 is built from does not, so the three settings its rules ask for are
honoured here and cannot be checked against ICU.

The settings are held to ICU as well, and there in the way that catches what they invite: 29 settings of the
collator over 46 texts, the order ICU puts them in and, for every neighbouring pair, whether it calls them different
or equal. Every setting that changes the order changes the sort key with it, and that is the fault these invite — a
level written into the key that the comparison does not look at, or compared and not written, or written the wrong
way round — so both the comparison and the key are held to that, and a second test asks every combination of the
settings about every pair of a list of texts made for the purpose, some four hundred thousand pairs, and requires
the key to give the sign the comparison gives.

The search is held to the same rules the folded one is: that a match takes whole letters — `ss` finds a `ß`, `s`
does not find half of one, and an `a` is not half of a Danish `aa` — and that the positions of the elements ascend,
asked of a dozen texts made to be awkward (marks out of canonical order, a contraction reached across a mark,
Hangul, Tibetan) under every strength and both kinds of punctuation.

### Where it differs from ICU

A fuzzer asks the collator and ICU 78.3 the same questions about any text (`tests/txt/fuzz/txt_icu_fuzz.cpp`); where
they part by design or by version, this is where, and the fuzzer leaves those cases out by name.

| Difference | What it is |
|---|---|
| Unicode 16 and 17 | The tables are Unicode 16's and ICU 78's are 17's: a code point 17 assigned, a property 17 changed (`ʕ` is a cased letter in 16), and the ideographs, which UCA 17 weighs by radical and stroke where UCA 16 weighs them by block and code point, sort differently. |
| Shifted punctuation | ICU's answers around a control between a variable element and its mark are no order at all (`_` < `_\x03\u0300` while each equals `_\u0300`). |
| CLDR 46 and 48 | The tables are CLDR 46's and ICU 78's CLDR 48's: a reading of an ideograph that changed between the two puts it elsewhere in Chinese. |
| Half-width voiced marks | `ﾞ` and `ﾟ` weigh only at the second level; ICU gives them the case of a normal kana there, and `case_level` and `case_order` give an element with no first weight no case here. |
| A letter of several elements with cases of their own | `case_level` and `case_order` read the case of a letter from its code points, ICU of each element from the root's third weight: `ǅ` is a titlecase letter here and a capital and a small letter to ICU. |
| A language's contraction across a mark | A language's contraction is matched where its code points stand together, not across a mark of a lower class between them as UCA S2.1 lets it: Swedish `Ô` followed by U+0334 is `ô` to ICU and `O` here. |

## Member types

| Type | Definition |
|---|---|
| [match](../collator-match.md) | where a search found its pattern: the byte position and the bytes of the text it covers |
| [options](../collator-options.md) | the strength and the six settings CLDR names, what a collator is made with |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](collator.md) | constructs a collator of the root order or of a language, with a strength or options |
| `(destructor)` | drops the reference to what the collator was made with |

#### Comparison

| Function | Description |
|---|---|
| [compare](compare.md) | compares two texts: negative, zero or positive |
| [equal](equal.md) | checks whether two texts are one and the same to this collator |
| [operator()](operator_call.md) | checks whether a text comes before another: the collator as a comparator |
| [key](key.md) | the sort key of a text, bytes that compare the same way |
| [key_to](key_to.md) | the sort key written into a buffer of the caller's |

#### Search

| Function | Description |
|---|---|
| [find](find.md) | where a pattern is found in a text, counting as equal what the collator does |
| [contains](contains.md) | checks whether a pattern is found in a text |
| [starts_with](starts_with.md) | checks whether a text begins with a pattern |
| [ends_with](ends_with.md) | checks whether a text ends with a pattern |

#### Observers

| Function | Description |
|---|---|
| [where](where.md) | the locale it was made with |
| [level](level.md) | the strength |
| [shifts_punctuation](shifts_punctuation.md) | whether punctuation is shifted to the fourth level |
| [capitals_first](capitals_first.md) | whether capitals come before small letters |
| [case_level](case_level.md) | whether the case is a level of its own |
| [backwards](backwards.md) | whether the accents are compared from the end |
| [numeric](numeric.md) | whether a run of digits is compared as a number |
| [tailored](tailored.md) | whether the library has an order of its own for the language |
| [type](type.md) | the collation type it sorts by: standard, or Chinese's pinyin, stroke, zhuyin, radical and strokes |
| [operator==](operator_cmp.md) | checks whether two collators put text in the same order |

## Complexity

A comparison walks the first level of both texts side by side and stops at the first letter that differs, which in
a sorted list is nearly always the first one: neither text is taken apart any further than that, and a short word
needs no allocation at all. At worst it is linear in the lengths of the two texts. A key is linear in the length of
its text ([Benchmarks: collation](../benchmarks.md#collation)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <algorithm>

using namespace sgcl;

int main() {
    vector<string> words = {"żaba", "zamek", "ćma", "cebula", "łoś", "lis", "źrebak"};

    auto show = [&](const char* what, auto&& less) {
        auto list = words;
        std::sort(list.begin(), list.end(), less);
        print("{}", what);
        for (auto& w : list) {
            print("{} ", w);
        }
        println();
    };
    show("bajty  : ", [](const string& a, const string& b) { return a < b; });
    show("root   : ", txt::collator());
    show("polski : ", txt::collator(txt::locale("pl")));
}
```

Output:

```text
bajty  : cebula lis zamek ćma łoś źrebak żaba 
root   : cebula ćma lis łoś żaba zamek źrebak 
polski : cebula ćma lis łoś zamek źrebak żaba 
```

The root puts `żaba` before `zamek`, because to the root a `ż` is a `z` with a mark on it and `zaba` comes before
`zamek`. Polish makes it a letter of its own, after `z`, and the word moves to the end.

A language that moves a whole script: Ukrainian puts the Cyrillic letters before the Latin ones.

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <algorithm>

using namespace sgcl;

int main() {
    vector<string> names = {"Zoe", "Борис", "Adam", "Яна", "Ольга"};
    for (auto tag : {"en", "uk"}) {
        auto list = names;
        std::sort(list.begin(), list.end(), txt::collator(tag));
        print("{}:", tag);
        for (auto& name : list) {
            print(" {}", name);
        }
        println();
    }
}
```

Output:

```text
en: Adam Zoe Борис Ольга Яна
uk: Борис Ольга Яна Adam Zoe
```

## See also

- [options](../collator-options.md), [strength](../strength.md): what a collator is asked for
- [collation](../collation.md), [collation_type](../collation_type.md): Chinese, Japanese and Korean
- [collated_text](../collated_text/README.md), [collated_searcher](../collated_searcher/README.md),
  [collated_matches](../collated_matches/README.md): a search by collation prepared for a loop
- [find_fold](../find_fold.md), [find_normalized](../find_normalized.md): the folded and normalized searches
- [locale](../locale/README.md): the locale a collator takes
- [sorted_map](../../core/sorted_map/README.md): takes a collator as its comparison
