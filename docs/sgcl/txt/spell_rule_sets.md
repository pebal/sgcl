[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::spell_rule_sets

```cpp
vector<string> spell_rule_sets(const locale& l = {});
```

The names of the public rule sets of the locale's language, in the order its file lists them: what
[spell_options](spell_options.md)'s `rule_set` takes for a gender, a case or a variant the styles do not reach
(`spellout-cardinal-feminine`, `spellout-ordinal-masculine-genitive`, `spellout-cardinal-verbose`). None where the
locale's header is not included.

## Parameters

| Parameter | Description |
|---|---|
| `l` | the locale |

## Return value

The names, without the `%` of the rules.

## Complexity

Linear in the number of the rule sets.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/spell/en.h>

using namespace sgcl;

int main() {
    for (auto& name : txt::spell_rule_sets(txt::locale("en"))) {
        println(name);
    }
}
```

Output:

```text
spellout-numbering-year
spellout-numbering
spellout-numbering-verbose
spellout-cardinal
spellout-cardinal-verbose
spellout-ordinal
spellout-ordinal-verbose
digits-ordinal
```

## See also

- [spell_out](spell_out.md)
- [sgcl::txt](README.md)
