[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::inplace_vector

```cpp
inplace_vector() noexcept;                                          // (1)
explicit inplace_vector(size_type n);                               // (2)
inplace_vector(size_type n, const T& value);                        // (3)
template<std::input_iterator InputIt>
inplace_vector(InputIt first, InputIt last);                        // (4)
template<std::ranges::input_range R>
inplace_vector(from_range_t, R&& r);                                // (5)
inplace_vector(std::initializer_list<T> ilist);                     // (6)
inplace_vector(const inplace_vector& other);                        // (7)
inplace_vector(inplace_vector&& other)                              // (8)
    noexcept(N == 0 || std::is_nothrow_move_constructible_v<T>);
```

Constructs the vector; the constructors that take elements are `constexpr` for a `T` that is trivially copyable
and trivially default constructible.

1. Empty.
2. `n` elements made by `T()`.
3. `n` copies of `value`.
4. The elements of `[first, last)`.
5. The elements of a range whose elements convert to `T` implicitly, a range of one pass too (C++23's
   `from_range`): `inplace_vector<int, 8>(from_range, v)`.
6. The elements of the list.
7. A copy of `other`'s elements; a bitwise copy, trivial, for a trivially copyable `T`.
8. `other`'s elements moved. `other` is empty after a move that completed when `T` is not trivially copyable, its
   elements destroyed as [clear](clear.md) destroys them; for a trivially copyable `T` it keeps its elements and the
   move is a trivial copy of bytes, as C++26's. When an element's move throws, `other` keeps its elements, those moved
   from among them, and the elements made in `*this` so far are destroyed.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of elements, at most `N` |
| `value` | the value to copy |
| `first, last` | the elements to copy |
| `r` | the range to copy |
| `ilist` | the elements |
| `other` | the vector to copy or move |

## Complexity

- (1–6) Linear in the number of elements made, and in `N` for an element that may hold a tracked word, whose slots
  are zeroed first.
- (7–8) As (1–6), the elements made those of `other`; for a trivially copyable `T`, one copy of the whole object,
  its `N` slots and the size, whatever the size.

## Exceptions

- `bad_alloc` when more than `N` elements are asked for: at once, before anything is made, any count up to
  `SIZE_MAX` included, for (2), (3), (6), (4) with iterators that measure their distance (a pointer, a
  `vector`'s) and (5) with a sized range, whatever its iterators (a `list` by its size); as soon as the elements
  pass `N` for other iterators (a `list`'s) and other ranges (a filtered view, a range of one pass).
- What the constructor, the copy or the move of `T` throws.

If an exception is thrown, the elements made so far are destroyed.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 8> a = {1, 2, 3};
    inplace_vector<int, 8> b(3, 7);
    vector<int> v = {10, 11, 12, 13};
    inplace_vector<int, 8> c(from_range, v);
    println("{} {} {}", a, b, c);
    try {
        inplace_vector<int, 2> d(5);
    } catch (const std::bad_alloc&) {
        println("no room for 5");
    }
}
```

Output:

```text
[1, 2, 3] [7, 7, 7] [10, 11, 12, 13]
no room for 5
```

## See also

- [operator=](operator_assign.md), [assign](assign.md): replace the elements
- [sgcl::inplace_vector\<T, N\>](README.md)
