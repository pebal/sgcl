[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::trim_right

```cpp
slice trim_right() const noexcept;                                     // (1)
slice trim_right(view_type chars) const noexcept;                      // (2)
slice trim_right(std::u32string_view set) const noexcept;              // (3)
slice trim_right(std::same_as<std::nullptr_t> auto) const = delete;    // (4)
slice trim_right(std::integral auto) const = delete;                   // (5)
```

The text without the given characters at its end, a slice of the same owner, as [trim](trim.md) trims both ends:
white space (1), the code units of `chars` (2), the code points of `set` (3), the text walked by code points; (3)
not for a slice of `char32_t`, whose (2) takes code points. A text that is all trimmed gives the empty slice, without
an owner. The members take part only for a slice of a character type `CharT`, whose `view_type` is
`std::basic_string_view<CharT>`, `string_view` for a `string_slice` ([member types](README.md#member-types)).

(4) and (5) are deleted: `trim_right(nullptr)`, `trim_right(0)`, `trim_right(NULL)` and every other integer do not
compile, where in a slice of `char32_t` (no (3) beside (2) to make the call ambiguous) they would otherwise reach (2)
through a null `const CharT*` and be read as a C string.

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
    string line = "data\r\n";
    string number = "1.500";
    string_slice s = line;
    println("[{}] [{}]", s.trim_right(), number.as_slice().trim_right("0"));
}
```

Output:

```text
[data] [1.5]
```

## See also

- [trim](trim.md): both ends
- [trim_left](trim_left.md): the start
- [sgcl::slice\<T\>](README.md)
