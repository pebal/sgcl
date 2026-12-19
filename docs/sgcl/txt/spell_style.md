[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::spell_style

```cpp
#include <sgcl/txt/spell.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    enum class spell_style : uint8_t {
        cardinal,
        ordinal,
        numbering,
        year,
        digits_ordinal,
    };
}
```

`sgcl::txt::spell_style` is which words [spell_out](spell_out.md) writes a number in: a style is a rule set of the
language's rules, `spellout-cardinal` and the others, or the first whose name starts with it where the language has
only gendered ones (Polish `spellout-cardinal-masculine`).

| Value | Description |
|---|---|
| `cardinal` | a count: "twenty-three", "dwadzieścia trzy" |
| `ordinal` | a place: "twenty-third", where the language has the rules |
| `numbering` | the numbering of a count, which some languages write apart from the cardinal |
| `year` | a year: "nineteen eighty-four" |
| `digits_ordinal` | digits with an ordinal's ending: "23rd", "23." |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/spell/en.h>

using namespace sgcl;

int main() {
    for (auto s : {txt::spell_style::cardinal, txt::spell_style::ordinal, txt::spell_style::year,
                   txt::spell_style::digits_ordinal}) {
        println(txt::spell_out(2001, txt::locale("en"), {.style = s}));
    }
}
```

Output:

```text
two thousand one
two thousand first
two thousand one
2,001st
```

## See also

- [spell_out](spell_out.md), [spell_options](spell_options.md)
- [sgcl::txt](README.md)
