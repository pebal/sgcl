[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::trim

```cpp
slice trim() const noexcept;                                     // (1)
slice trim(view_type chars) const noexcept;                      // (2)
slice trim(std::u32string_view set) const noexcept;              // (3)
slice trim(std::same_as<std::nullptr_t> auto) const = delete;    // (4)
slice trim(std::integral auto) const = delete;                   // (5)
```

The text without the given characters at both ends, a slice of the same owner, nothing copied. The members take
part only for a slice of a character type `CharT`, whose `view_type` is the standard's view of its characters,
`std::basic_string_view<CharT>`: `string_view` for a `string_slice` ([member types](README.md#member-types)).

1. Without white space: Unicode's, a code point at a time in UTF-8 (`unicode::is_space`), a unit at a time in a wide
   text.
2. Without the characters of `chars`, each a code unit.
3. Without the code points of `set`, the text walked by code points: `trim(U"«» ")`. Not for a slice of `char32_t`,
   whose (2) takes code points.
4. Deleted: `trim(nullptr)` does not compile, which in a slice of `char32_t` (where no (3) stands beside (2) to make
   the call ambiguous) would otherwise reach (2) through a null `const CharT*` and be read as a C string.
5. Deleted: `trim(0)`, `trim(NULL)` and every other integer do not compile, as (4).

A text that is all trimmed gives the empty slice, without an owner ([owner](owner.md) null, `data()` null): an empty
piece keeps nothing alive, as a [string](../string/trim.md)'s does.

## Parameters

| Parameter | Description |
|---|---|
| `chars` | the code units to trim |
| `set` | the code points to trim |

## Return value

A slice of the characters that remain, with the same owner; the empty slice, without one, when none remain.

## Complexity

Linear in the characters trimmed.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = " \t value \n";
    string dashed = "--value--";
    string quoted = "«quoted»";
    string_slice s = text;
    println("[{}] [{}] [{}]", s.trim(), dashed.as_slice().trim("-"), quoted.as_slice().trim(U"«»"));
}
```

Output:

```text
[value] [value] [quoted]
```

## See also

- [trim_left](trim_left.md), [trim_right](trim_right.md): one end only
- [trim_prefix](trim_prefix.md), [trim_suffix](trim_suffix.md): a given prefix or suffix
- [sgcl::slice\<T\>](README.md)
