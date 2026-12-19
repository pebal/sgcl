[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::spell_options

```cpp
#include <sgcl/txt/spell.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct spell_options {
        spell_style style = spell_style::cardinal;
        string rule_set;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::spell_options` says which words [spell_out](spell_out.md) and [spell_amount](spell_amount.md) write: a
[style](spell_style.md), or a rule set of the language by its name, which reaches the genders and cases a style does
not ([spell_rule_sets](spell_rule_sets.md) lists them). A name the language does not have leaves the style's.

## Member objects

| Field | Description |
|---|---|
| `style` | the style; `cardinal` by default |
| `rule_set` | a rule set's name, `spellout-cardinal-feminine`; empty by default: the style's |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/spell/pl.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    for (const char* set : {"spellout-cardinal-masculine", "spellout-cardinal-feminine", "spellout-cardinal-neuter"}) {
        println(txt::spell_out(2, pl, {.rule_set = string(set)}));
    }
}
```

Output:

```text
dwa
dwie
dwa
```

## See also

- [spell_out](spell_out.md)
- [sgcl::txt](README.md)
