[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::trim_suffix

```cpp
slice trim_suffix(view_type suffix) const noexcept;                     // (1)
slice trim_suffix(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
slice trim_suffix(std::integral auto) const = delete;                   // (3)
```

The text without `suffix` when it ends with it, the text as it is otherwise, as Go's `strings.TrimSuffix`: a slice
of the same owner, nothing copied; the empty slice, without an owner, when the text is the suffix. Takes part only
for a slice of a character type `CharT`, whose `view_type` is `std::basic_string_view<CharT>`, `string_view` for a
`string_slice` ([member types](README.md#member-types)).

(2) and (3) are deleted: `trim_suffix(nullptr)`, `trim_suffix(0)`, `trim_suffix(NULL)` and every other integer do not
compile, where they would otherwise reach (1) through a null `const CharT*` and be read as a C string;
`trim_suffix({})` is still (1) with an empty view.

## Parameters

| Parameter | Description |
|---|---|
| `suffix` | the suffix to drop |

## Return value

A slice of the characters before the suffix, or of the whole slice, with the same owner; the empty slice, without
one, when nothing is left.

## Complexity

Linear in the size of `suffix`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string file = "archive.tar.gz";
    string_slice s = file;
    println("{} {}", s.trim_suffix(".gz"), s.trim_suffix(".zip"));
}
```

Output:

```text
archive.tar archive.tar.gz
```

## See also

- [trim_prefix](trim_prefix.md): the same at the start
- [remove_suffix](remove_suffix.md): drops a number of characters, in place
- [sgcl::slice\<T\>](README.md)
