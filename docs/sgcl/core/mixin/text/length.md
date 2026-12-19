[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [text](README.md)

# sgcl::mixin::text\<D, CharT, Traits\>::length

```cpp
size_type length() const noexcept(/* see below */);
```

Returns the number of characters of the text the class gives, in units of `CharT`, so bytes in a UTF-8 text: the
size of its `as_string_view()`, else of its own `as_slice()`, else of the string its `as_string()` builds for the
call. The number of code points is [rune_count](rune_count.md).

## Parameters

None.

## Return value

The number of units of `CharT`.

## Complexity

Constant for a string, a text slice and a class whose characters are stable; what the class's `as_string()` costs
for a text built on each call.

## Exceptions

None for a string, a text slice and a class with `as_string_view()` or an own `as_slice()`, where the member is
`noexcept`; what the class's `as_string()` throws for a text built on each call, the member `noexcept` when that
`as_string()` is.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string s = "żółw";
    println("{} {} {}", s.length(), s.size(), s.rune_count());
    println("{}", s.as_slice(2).length());
}
```

Output:

```text
7 7 4
5
```

## See also

- [rune_count](rune_count.md): the number of code points
- [sgcl::mixin::text\<D, CharT, Traits\>](README.md)
