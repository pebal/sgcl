[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::spell_out

```cpp
template<class T>
string spell_out(T n, const locale& l = {}, const spell_options& o = {});
```

A number in words, by the rules of the locale's language ([spelled numbers](spell.md)): `sto dwadzieścia trzy`,
`one hundred twenty-three`; with the style `ordinal` `one hundred twenty-third`, `digits_ordinal` `123rd`, `year`
`nineteen eighty-four`, or a rule set of the language by its name for a gender or a case
([spell_options](spell_options.md)).

`T` is any arithmetic type but `bool`: a whole number, negative ones with the language's word for minus (an unsigned
one above 2^63 - 1 as a double); a floating one with a fraction as the language's rules say it, `jeden przecinek pięć`,
`one point five`, infinity and not-a-number by the rules' words where they have them. The digits of the fraction are
those of the number's shortest text, as it prints: 123.45 is `one hundred twenty-three point four five`, never the
digits of its fraction in binary (0.45000000000000284).

The number is written in digits, as [format_number](format_number.md) writes it, where the locale's header is not
included or its language has no rule set of the style (Polish has no ordinals in CLDR).

## How it works

The text is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows,
each doubling copying what was written so far into the new room (fewer than 2n characters copied in all), the rooms of a
text of n characters adding up to less than 4n, and the string returned keeps at most as much room again as its length.

A rule hands a part of the number to another rule or rule set by a call, a level a hand-over: the rules of CLDR go
at most 24 levels for the numbers they are written for, and where they loop (Maltese's `spellout-numbering-year`
over 999999999999999999) the level past 64 writes the rest of its number in digits: an integer in ASCII digits with
no grouping (`999999999999999999 kvadriljun …`), a number with a fraction as [format_number](format_number.md) writes
it. So does a level where the stack the thread has left is under the library's
reserve (32 KB in an optimized build, 64 KB in one with assertions, 256 KB under a sanitizer): the words up to it and
digits from it, never the end of the stack. How deep a small stack holds depends on the build: a level takes about 500
bytes of the stack optimized and 2.1 KB without optimisation, so on a thread of 128 KB an optimized build spells every
number as on the main thread, and one without optimisation every number whose rules end, the loop in digits from about
its thirtieth level.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number |
| `l` | the locale whose language spells it |
| `o` | the style, or a rule set by its name |

## Return value

The words.

## Complexity

Linear in the number of its digits; the first call of a thread for a language's rules reads them once, for all the
locales they serve (`en`, `en-US`, `en-150`).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/spell/en.h>
#include <sgcl/txt/spell/pl.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl"), en("en");
    println(txt::spell_out(123, pl));
    println(txt::spell_out(123, pl, {.rule_set = string("spellout-cardinal-feminine")}));
    println(txt::spell_out(-2000005, pl));
    println(txt::spell_out(1.5, pl));
    println(txt::spell_out(123.45, en));
    println(txt::spell_out(123, en));
    println(txt::spell_out(123, en, {.style = txt::spell_style::ordinal}));
    println(txt::spell_out(123, en, {.style = txt::spell_style::digits_ordinal}));
    println(txt::spell_out(1984, en, {.style = txt::spell_style::year}));
}
```

Output:

```text
sto dwadzieścia trzy
sto dwadzieścia trzy
minus dwa miliony pięć
jeden przecinek pięć
one hundred twenty-three point four five
one hundred twenty-three
one hundred twenty-third
123rd
nineteen eighty-four
```

## See also

- [spell_amount](spell_amount.md): an amount in words
- [spell_options](spell_options.md), [spell_style](spell_style.md)
- [spelled numbers](spell.md): the headers of the rules
- [sgcl::txt](README.md)
