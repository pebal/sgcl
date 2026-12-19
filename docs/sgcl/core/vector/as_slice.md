[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::as_slice, operator slice

```cpp
slice<T> as_slice() noexcept;                                                 // (1)
slice<const T> as_slice() const noexcept;                                     // (2)
slice<T> as_slice(size_type pos, size_type n = size_type(-1));                // (3)
slice<const T> as_slice(size_type pos, size_type n = size_type(-1)) const;    // (4)
operator slice<T>() noexcept;                                                 // (5)
operator slice<const T>() const noexcept;                                     // (6)
```

Returns the elements as a [slice](../slice/README.md) that holds the buffer they lie in.

- (1–2) All the elements.
- (3–4) The elements `[pos, pos + n)`, `n` cut to the size: `as_slice(pos)` is every element from `pos` on.
- (5–6) The conversion: the same as (1–2), so that a function that takes a slice takes a vector as it is.

The slice holds the buffer whatever the vector does next: a reallocation gives the vector a new buffer and leaves
the slice on the old one, never on freed memory. What the old buffer then holds depends on the type of the
elements, since the vector destroys its moved-from elements as `std::vector` does:

| Element type | After a reallocation, or the vector's destruction |
|---|---|
| trivially copyable and holding no tracked word (`int`, `double`, a struct of them) | the slice reads the elements as they were: their bytes were copied, the old ones left in place |
| `tracked_ptr<T>` | the same: the pointers were copied as words, the old ones left in place, their objects alive while the slice is |
| any other (`string`, `std::string`, a struct holding one) | the elements in the slice are moved-from and destroyed: they may be read only while the vector neither reallocates nor removes or destroys them, as with a `std::span` |

A change that keeps the buffer works in place, on the buffer the slice is on: for example a write through
`operator[]`, `erase`, `clear`, `pop_back`, a shrinking `resize`, a `push_back`, `insert`, `emplace`, `assign` or
growing `resize` within the capacity, `sort`, `reverse`, `fill`. An element it moves the slice sees moved, and one
it destroys the slice sees destroyed, a `tracked_ptr` as null and an element of the last row destroyed; one of the
first row stays as it was.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position of the first element of the slice |
| `n` | the number of elements, at most `size() - pos` |

## Return value

A slice of the elements, which keeps their buffer alive.

## Complexity

Constant.

## Exceptions

- (1–2), (5–6) None.
- (3–4) `out_of_range` when `pos > size()`.

## Notes

`as_slice` has no counterpart in `std::vector`: a `std::span` of a vector points to freed memory after a
reallocation, a slice keeps the old buffer (what it reads there is in the table above). A vector converts to a
slice by itself, so a function that takes a slice takes a vector as it is: `f(v)`, not `f(v.as_slice())`. A slice
of a vector is what a stream reads into, `r.read(v)`, and what a function of the library takes as a range of
elements.

A write through the slice and a write through the vector reach the same element only while the vector keeps the
buffer the slice was taken from.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int sum(const slice<const int>& values) {
    int total = 0;
    for (int x : values) {
        total += x;
    }
    return total;
}

int main() {
    vector v = {1, 2, 3};
    slice<int> all = v.as_slice();
    slice<int> tail = v.as_slice(1);
    println("{} {} sum {}", all, tail, sum(v));

    v.shrink_to_fit();
    v.push_back(4);  // a new buffer: the slices keep the old one
    v[0] = 10;
    println("{} {} {}", v, all, tail);
}
```

Output:

```text
[1, 2, 3] [2, 3] sum 6
[10, 2, 3, 4] [1, 2, 3] [2, 3]
```

## See also

- [slice](../slice/README.md): a view of elements that holds their buffer
- [data](data.md): the buffer as a plain pointer
- [sgcl::vector\<T\>](README.md)
