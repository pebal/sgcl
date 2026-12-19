[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::trim_suffix

```cpp
slice_type trim_suffix(view_type suffix) const noexcept;                     // (1)
template<size_t N>
slice_type trim_suffix(const CharT (&suffix)[N]) const noexcept;             // (2)
slice_type trim_suffix(std::same_as<std::nullptr_t> auto) const = delete;    // (3)
slice_type trim_suffix(std::integral auto) const = delete;                   // (4)
```

Returns the string without `suffix` at its end when it ends with it, as Go's `strings.TrimSuffix`, as a
[slice](../slice/README.md) of this string's object: nothing is copied. When it does not, the slice is the whole of
the string, so a string made of it is this string's object again ([constructor](string.md), 14). The suffix is taken
off once, not as often as it repeats.

1. The suffix as a view: a string, a slice, a `std::string`, a pointer up to its NUL convert to it.
2. The suffix as an array, a literal, read up to its first NUL or its end, whichever comes first.
3. Deleted: `trim_suffix(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*`
   and be read as a C string.
4. Deleted: `trim_suffix(0)`, `trim_suffix(NULL)` and every other integer do not compile, as (3).

## Parameters

| Parameter | Description |
|---|---|
| `suffix` | the text to take off the end |

## Return value

A slice of the characters before `suffix`, which holds this string's object; the whole of the string when it does not
end with `suffix` or `suffix` is empty; an empty slice without an owner when the string is `suffix` and nothing else.

## Complexity

Linear in the length of `suffix`; no allocation.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string file = "report.tar.gz";
    println("{}", file.trim_suffix(".gz"));
    println("{}", string(file.trim_suffix(".zip")).object() == file.object());
    println("{}", string(".gz").trim_suffix(".gz").empty());
}
```

Output:

```text
report.tar
true
true
```

## See also

- [trim_prefix](trim_prefix.md): without a prefix
- [trim_right](trim_right.md): without white space, or the characters given, at the end
- [mixin::text](../mixin/text/README.md): `ends_with`
- [sgcl::string](README.md)
