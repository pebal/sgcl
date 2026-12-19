[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::fuzzy_score

```cpp
optional<int> fuzzy_score(string_view pattern, string_view text,
                          const fuzzy_options& o = {}) noexcept;
```

One pattern asked of one text: what `fuzzy_pattern(pattern, o).score(text)` answers. A loop over many texts prepares
the [fuzzy_pattern](fuzzy_pattern/README.md) once instead.

The pattern and the text are only read, so each is taken as a [string_view](../core/aliases.md), the standard's view,
and read where it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up
to its NUL. A null pointer and an array without a NUL are not texts here, as for `std::string_view`. The pattern is
prepared for the call and keeps no string of it, where a `fuzzy_pattern` keeps the string it was made of. A string or
a slice passed costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern |
| `text` | the text |
| `o` | how characters are compared |

## Return value

The score of the best placement, or nothing when the pattern's characters are not all in the text in order.

## Complexity

Linear in the length of the text times the length of the pattern.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{} {}", *txt::fuzzy_score("ab", "a_b"), *txt::fuzzy_score("ab", "ab"));
}
```

Output:

```text
58 57
```

## See also

- [fuzzy_find](fuzzy_find.md): where, too
- [fuzzy_pattern](fuzzy_pattern/README.md)
- [sgcl::txt](README.md)
