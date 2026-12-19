[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::substr

```cpp
slice_type substr(size_type pos = 0, size_type n = npos) const;
```

Returns the characters `[pos, pos + n)`, `n` cut to the size, as a [slice](../slice/README.md) of this string's
object, `string_slice` of a `string`: nothing is copied. `substr(pos)` is every character from `pos` on, and
`substr(size())` is empty. When the range is the whole string (`pos` 0 and `n` at least `size()`), the slice is the
whole of the object, and a string made of it is the same object, at any length; an empty range gives
an empty slice without an owner, which keeps nothing alive.

The slice converts to a string by itself ([constructor](string.md), 14), so it goes where a string is taken as it
is, and is copied then: `string part = s.substr(1, 3)` is a string of its own.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position of the first character |
| `n` | the number of characters, at most `size() - pos` |

## Return value

A slice of the characters that holds this string's object; an empty slice without an owner for an empty range.

## Complexity

Constant; no allocation.

## Exceptions

`out_of_range` when `pos > size()`. The string is unchanged.

## Notes

A slice holds the whole object, so a short part kept for long keeps the whole text alive; `string(s.substr(pos, n))`
makes a string of its own, its object no larger than its characters. Unlike `std::string::substr`, the result does
not own a copy: it is `std::string_view::substr`'s piece that, being a slice, holds what it views.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string line = "hello, world";
    println("{} {} {}", line.substr(7), line.substr(0, 5), line.substr(line.size()).empty());
    string whole = line.substr(), world = line.substr(7);
    println("{} {}", whole.object() == line.object(), world.object() == line.object());

    string_slice piece = line.substr(7);
    line = "replaced";  // the piece holds the old object
    println("{} {}", piece, piece.owner() != nullptr);

    try {
        line.substr(20);
    } catch (const out_of_range&) {
        println("out_of_range");
    }
}
```

Output:

```text
world hello true
true false
world true
out_of_range
```

## See also

- [as_slice, operator slice_type](as_slice.md): the same piece by the library's name
- [split](split.md): the pieces between the occurrences of a separator
- [sgcl::string](README.md)
