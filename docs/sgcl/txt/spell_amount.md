[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::spell_amount

```cpp
string spell_amount(double amount, const currency& c, const locale& l = {}, const spell_options& o = {});
```

An amount in words as an invoice or a cheque writes it: the whole units spelled out, the currency's name in the plural
form of that number, and the minor units in digits over their count — `sto dwadzieścia trzy złote polskie 45/100`, the form a
Polish invoice gives the amount to pay in. The amount is rounded to the currency's digits (half to even); a currency
with none has no fraction part. An amount too large for its minor units to be counted in 64 bits (about 9.2 × 10^18 of
them), an infinity or not-a-number has its units spelled as [spell_out](spell_out.md) spells that double and no minor
units (`00/100`). The name comes from the [display names](names.md) of the locale (its code where their
header is not included), the words from the [rules](spell.md); the options choose the rule set, the masculine of a
language with genders by default (`dwa złote polskie`; `dwie korony czeskie` with `spellout-cardinal-feminine`).

## How it works

The text is written once, straight into the string returned: no `std::string` between, and no copy at the end but for a
text that fills less than half of its room, which goes into a string of its exact size. Its room doubles as it grows,
each doubling copying what was written so far into the new room (fewer than 2n characters copied in all), the rooms of a
text of n characters adding up to less than 4n, and the string returned keeps at most as much room again as its length.

## Parameters

| Parameter | Description |
|---|---|
| `amount` | the amount |
| `c` | its currency |
| `l` | the locale whose language writes it |
| `o` | the rule set of the words |

## Return value

The amount in words.

## Complexity

Linear in the number of its digits.

## Exceptions

What the display names throw where they are asked for a name; nothing else.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/names/pl.h>
#include <sgcl/txt/spell/pl.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    println(txt::spell_amount(123.45, txt::currency("PLN"), pl));
    println(txt::spell_amount(2, txt::currency("PLN"), pl));
    println(txt::spell_amount(5.5, txt::currency("PLN"), pl));
    println(txt::spell_amount(1000, txt::currency("JPY"), pl));
}
```

Output:

```text
sto dwadzieścia trzy złote polskie 45/100
dwa złote polskie 00/100
pięć złotych polskich 50/100
tysiąc jenów japońskich
```

## See also

- [spell_out](spell_out.md)
- [currency::display_name](currency/display_name.md)
- [sgcl::txt](README.md)
