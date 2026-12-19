[sgcl](../../README.md) › [core](../README.md) › [dynamic_array](README.md)

# sgcl::dynamic_array\<T\>::as_span

```cpp
span<const byte> as_span() const noexcept requires std::is_same_v<T, byte>;
```

Returns the bytes of a `dynamic_array<byte>` as a [span](../aliases.md)`<const byte>`, the standard's `std::span` under the
library's name, without the owner: `data()` and `size()` of them, nothing copied. It is the `as_span()` of
[family::bytes](../family/bytes.md), which the container declares when its elements are bytes: what a function
that only reads bytes takes, and what a function over the family calls. Takes part only for `T` = `byte`; the
elements of any other type are read through a `span<const T>`, which `std::span`'s range constructor makes of the
container (`span<const int> s = v;`), and kept through a slice ([as_slice](as_slice.md)).

A `dynamic_array<byte>` is a buffer of bytes sized once; `as_span()` hands its bytes to a function that reads
bytes (a hash, an encoder, a parser) without a copy and without the barrier a slice costs: the span is made of the
buffer's address and the size, no slice is made and no owner copied (measured: 0.36 ns a call, where a span read
through a slice took 2.9 ns). A default-constructed or moved-from array gives an empty span.

## Parameters

None.

## Return value

A span of the bytes, `size()` of them; empty for an empty array.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span holds nothing and views the buffer the array holds: it is valid while the array is not assigned over, moved from or destroyed. It is never a field or a capture of a deferred call; what is kept past
the call is a `slice<const byte>` made of the container ([slice](../slice/slice.md)), or a `string` of the bytes
([string](../string/string.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

size_t count_zero(span<const byte> bytes) {
    size_t n = 0;
    for (byte b : bytes) {
        n += b == byte{0};
    }
    return n;
}

int main() {
    dynamic_array<byte> buffer = {byte{1}, byte{0}, byte{0}};
    println("{} {}", buffer.as_span().size(), count_zero(buffer.as_span()));
    println("{} {}", buffer.as_span().data() == buffer.data(),
            req::declares<decltype(buffer), family::bytes>);
}
```

Output:

```text
3 2
true true
```

## See also

- [as_slice, operator slice](as_slice.md): the elements as a slice that holds them, to keep
- [data](data.md): the elements as a plain pointer
- [family::bytes](../family/bytes.md): the family this answers; [span](../aliases.md): the view
- [sgcl::dynamic_array\<T\>](README.md)
