[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::trim_prefix

```cpp
slice trim_prefix(view_type prefix) const noexcept;                     // (1)
slice trim_prefix(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
slice trim_prefix(std::integral auto) const = delete;                   // (3)
```

The text without `prefix` when it starts with it, the text as it is otherwise, as Go's `strings.TrimPrefix`: a
slice of the same owner, nothing copied; the empty slice, without an owner, when the text is the prefix. Takes part
only for a slice of a character type `CharT`, whose `view_type` is `std::basic_string_view<CharT>`, `string_view`
for a `string_slice` ([member types](README.md#member-types)).

(2) and (3) are deleted: `trim_prefix(nullptr)`, `trim_prefix(0)`, `trim_prefix(NULL)` and every other integer do not
compile, where they would otherwise reach (1) through a null `const CharT*` and be read as a C string;
`trim_prefix({})` is still (1) with an empty view.

## Parameters

| Parameter | Description |
|---|---|
| `prefix` | the prefix to drop |

## Return value

A slice of the characters after the prefix, or of the whole slice, with the same owner; the empty slice, without
one, when nothing is left.

## Complexity

Linear in the size of `prefix`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string header = "Bearer abc123";
    string_slice s = header;
    println("{} {}", s.trim_prefix("Bearer "), s.trim_prefix("Basic "));
}
```

Output:

```text
abc123 Bearer abc123
```

## See also

- [trim_suffix](trim_suffix.md): the same at the end
- [remove_prefix](remove_prefix.md): drops a number of characters, in place
- [sgcl::slice\<T\>](README.md)
