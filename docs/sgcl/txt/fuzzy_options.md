[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::fuzzy_options

```cpp
#include <sgcl/txt/fuzzy.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct fuzzy_options {
        bool smart_case = true;
        bool ignore_accents = true;
    };
}
```

`sgcl::txt::fuzzy_options` says how a [fuzzy_pattern](fuzzy_pattern/README.md) compares characters. By default a
pattern with no capital letter is matched without case and one with a capital with it (the smart case of fzf and
Vim: who types a capital means it), and a letter with accents matches the letter without them, either way round:
the base of its canonical decomposition, and for the Latin letters with a stroke, which have none, the letter
without it (`ł` is `l`, `đ` `d`, `ø` `o`, `ħ` `h`).

## Member objects

| Field | Description |
|---|---|
| `smart_case` | with case when the pattern has a capital letter, without otherwise; `false`: never with case. `true` by default |
| `ignore_accents` | a letter matches the same letter without its accents. `true` by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{} {}", txt::fuzzy_score("lodz", "Łódź").has_value(),
            txt::fuzzy_score("lodz", "Łódź", {.ignore_accents = false}).has_value());
    println("{} {}", txt::fuzzy_score("Abc", "abc").has_value(),
            txt::fuzzy_score("Abc", "abc", {.smart_case = false}).has_value());
}
```

Output:

```text
true false
false true
```

## See also

- [fuzzy_pattern](fuzzy_pattern/README.md)
- [sgcl::txt](README.md)
