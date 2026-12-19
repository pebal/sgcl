[sgcl](../../README.md) › [core](../README.md) › [array](README.md)

# sgcl::array\<T, N\>::as_span

```cpp
span<T> as_span() noexcept;                // (1)
span<const T> as_span() const noexcept;    // (2)
```

Returns the elements as a [span](../aliases.md), the standard's `std::span` under the library's name: `data()` and
`size()` of them, nothing copied, no owner.

1. The elements to read and write: what a function that writes into the caller's memory takes (a read into a
   buffer, a fill, an encode into place).
2. The elements to read. For an `array<byte, N>` it is the `as_span()` of [family::bytes](../family/bytes.md),
   which the array declares when its elements are bytes: what a function over the family calls.

An array's elements lie inside the value, on a stack, in a static or inside an object, where no owner is known, so
the array hands out a span and never a slice.

## Parameters

None.

## Return value

A span of the elements, `size()` of them.

## Complexity

Constant.

## Exceptions

None.

## Notes

The span holds nothing and views the elements inside the object: it is valid while the array is. It is never a
field or a capture of a deferred call. What is kept past the call is a copy of the elements, a
[vector](../vector/README.md) or a `string` of the bytes, or a slice of an array that lives in an object of its own:
`tracked_ptr p = make_tracked<array<T, N>>()`, then `slice<T>(p, p->data(), N)` with that object as the owner.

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

void fill_squares(span<int> out) {
    for (size_t i : range(out.size())) {
        out[i] = int(i * i);
    }
}

int main() {
    array<byte, 3> buffer = {byte{1}, byte{0}, byte{0}};
    println("{} {}", buffer.as_span().size(), count_zero(buffer.as_span()));
    println("{} {}", buffer.as_span().data() == buffer.data(),
            req::declares<decltype(buffer), family::bytes>);

    array<int, 4> squares = {};
    fill_squares(squares.as_span());
    println("{}", squares);
}
```

Output:

```text
3 2
true true
[0, 1, 4, 9]
```

Elements kept past the call are sliced from an array in an object of its own:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    tracked_ptr table = make_tracked<array<int, 4>>();
    table->fill(7);
    slice<const int> kept(table, table->data(), table->size());  // holds the array's object
    table = nullptr;
    println("{} {}", kept, kept.owner() != nullptr);
}
```

Output:

```text
[7, 7, 7, 7] true
```

## See also

- [data](data.md): the elements as a plain pointer
- [family::bytes](../family/bytes.md): the family this answers; [span](../aliases.md): the view
- [slice](../slice/README.md): a range that holds its owner
- [sgcl::array\<T, N\>](README.md)
