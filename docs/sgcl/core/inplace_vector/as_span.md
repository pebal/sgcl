[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::as_span

```cpp
span<T> as_span() noexcept;                // (1)
span<const T> as_span() const noexcept;    // (2)
```

Returns the elements as a [span](../aliases.md), the standard's `std::span` under the library's name: `data()` and
`size()` of them, nothing copied, no owner.

1. The elements to read and write: what a function that writes into the caller's memory takes.
2. The elements to read. For an `inplace_vector<byte, N>` it is the `as_span()` of
   [family::bytes](../family/bytes.md), which the vector declares when its elements are bytes: what a function over
   the family calls.

The elements lie inside the object, where no owner is known, so the vector hands out a span and never a slice. An
`inplace_vector<byte, N>` is a small buffer of bytes with no allocation (the fields of a protocol's header), and
`as_span()` hands its bytes to a function that reads bytes without a copy.

## Parameters

None.

## Return value

A span of the elements, `size()` of them.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span holds nothing and views the elements inside the object, `size()` of them: it is valid while the vector
is, and sees what a later push or pop does to the elements it covers. It is never a field or a capture of a
deferred call; what is kept past the call is a copy, a [vector](../vector/README.md) or a `string` of the bytes
([string](../string/string.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

size_t count_zero(span<const byte> bytes) {
    size_t n = 0;
    for (byte b : bytes) {
        n += b == byte{0};
    }
    return n;
}

int sum(span<const int> values) {
    int n = 0;
    for (int x : values) {
        n += x;
    }
    return n;
}

int main() {
    inplace_vector<byte, 4> buffer = {byte{1}, byte{0}, byte{0}};
    println("{} {}", buffer.as_span().size(), count_zero(buffer.as_span()));
    println("{} {}", buffer.as_span().data() == buffer.data(),
            req::declares<decltype(buffer), family::bytes>);

    inplace_vector<int, 8> v = {4, 5, 6};
    v.as_span()[0] = 10;
    println("{} {}", sum(v.as_span()), v);
}
```

Output:

```text
3 2
true true
21 [10, 5, 6]
```

## See also

- [data](data.md): the elements as a plain pointer
- [family::bytes](../family/bytes.md): the family this answers; [span](../aliases.md): the view
- [slice](../slice/README.md): a range that holds its owner
- [sgcl::inplace_vector\<T, N\>](README.md)
