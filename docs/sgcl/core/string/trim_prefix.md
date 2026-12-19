[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::trim_prefix

```cpp
slice_type trim_prefix(view_type prefix) const noexcept;                     // (1)
template<size_t N>
slice_type trim_prefix(const CharT (&prefix)[N]) const noexcept;             // (2)
slice_type trim_prefix(std::same_as<std::nullptr_t> auto) const = delete;    // (3)
slice_type trim_prefix(std::integral auto) const = delete;                   // (4)
```

Returns the string without `prefix` at its start when it begins with it, as Go's `strings.TrimPrefix`, as a
[slice](../slice/README.md) of this string's object: nothing is copied. When it does not, the slice is the whole of
the string, so a string made of it is this string's object again ([constructor](string.md), 14). The prefix is taken
off once, not as often as it repeats.

1. The prefix as a view: a string, a slice, a `std::string`, a pointer up to its NUL convert to it.
2. The prefix as an array, a literal, read up to its first NUL or its end, whichever comes first.
3. Deleted: `trim_prefix(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*`
   and be read as a C string.
4. Deleted: `trim_prefix(0)`, `trim_prefix(NULL)` and every other integer do not compile, as (3).

## Parameters

| Parameter | Description |
|---|---|
| `prefix` | the text to take off the start |

## Return value

A slice of the characters after `prefix`, which holds this string's object; the whole of the string when it does not
begin with `prefix` or `prefix` is empty; an empty slice without an owner when the string is `prefix` and nothing else.

## Complexity

Linear in the length of `prefix`; no allocation.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string url = "https://example.com";
    println("{}", url.trim_prefix("https://"));
    println("{}", string(url.trim_prefix("ftp://")).object() == url.object());
    println("{}", string("aaab").trim_prefix("a"));
}
```

Output:

```text
example.com
true
aab
```

## See also

- [trim_suffix](trim_suffix.md): without a suffix
- [trim_left](trim_left.md): without white space, or the characters given, at the start
- [mixin::text](../mixin/text/README.md): `starts_with`
- [sgcl::string](README.md)
