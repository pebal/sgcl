[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::as_span

```cpp
span<const byte> as_span() const noexcept;
```

Returns the bytes of the elements as a [span](../aliases.md)`<const byte>`, the standard's `std::span` under the
library's name, without the owner: the bytes of a byte slice as they are, the bytes of a text slice's characters.
It is the `as_span()` of [family::bytes](../family/bytes.md), what a function that only reads bytes takes
(`span<const byte>`) and what a function over the family calls. Takes part only for a slice of `byte` or of a
character type, `const` or not; the elements of any other type are reached by [as_bytes](as_bytes.md), a slice of
the same owner, or by [operator std::span](operator_conv.md).

## Parameters

None.

## Return value

A span of the bytes, `size_bytes()` of them.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span holds nothing: it is valid while the slice, or another holder of the owner, lives, and is never a field
or a capture of a deferred call. What is kept past the call is the slice, or a `slice<const byte>` made of it with
the same owner.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Reads bytes from any member of family::bytes: a byte slice, a text slice,
// a string, a vector of bytes
size_t count_high(const req::declares<family::bytes> auto& b) {
    size_t n = 0;
    for (byte x : b.as_span()) {
        n += x >= byte{0x80};
    }
    return n;
}

int main() {
    string text = "żółw";
    string_slice word = text.as_slice();
    slice<const byte> bytes = word;
    println("{} {} {}", word.as_span().size(), bytes.as_span().size(), word.size());
    println("{} {} {}", count_high(word), count_high(bytes), count_high(text));
    println("{}", word.as_span().data() == bytes.as_span().data());
}
```

Output:

```text
7 7 7
6 6 6
true
```

## See also

- [as_bytes, as_writable_bytes](as_bytes.md): the bytes of elements of any type, as a slice of the same owner
- [as_string_view](as_string_view.md): the characters of a text slice as a view
- [span](../aliases.md): the view
- [sgcl::slice\<T\>](README.md)
