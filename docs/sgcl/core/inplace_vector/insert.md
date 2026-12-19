[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::insert

```cpp
iterator insert(const_iterator pos, const T& value);                    // (1)
iterator insert(const_iterator pos, T&& value);                         // (2)
iterator insert(const_iterator pos, size_type n, const T& value);       // (3)
template<std::input_iterator InputIt>
iterator insert(const_iterator pos, InputIt first, InputIt last);       // (4)
iterator insert(const_iterator pos, std::initializer_list<T> ilist);    // (5)
```

Inserts elements before `pos`: they are made at the end and rotated into place, so a value may be an element of
the vector.

1. A copy of `value`.
2. `value`, moved.
3. `n` copies of `value`.
4. The elements of `[first, last)`, a range of one pass too.
5. The elements of the list.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | where the elements go, an iterator of this vector |
| `value` | the value to insert |
| `n` | the number of copies |
| `first, last` | the elements to insert |
| `ilist` | the elements to insert |

## Return value

An iterator to the first element inserted, or `pos` when none was.

## Complexity

Linear in the number of elements inserted plus those after `pos`.

## Exceptions

- `bad_alloc` when the elements do not fit; the vector is as it was (those made at the end are destroyed). A count,
  the list and iterators that measure their distance (a pointer, a `vector`'s) are checked against the room left,
  `N - size()`, before anything is made: a count near `SIZE_MAX` is refused as any other, with no sum to wrap.
  Other iterators (a `list`'s, a range of one pass) make the elements until the room ends.
- What the copy or the move of `T` throws while the elements are made, at any of the `n` copies of (3) too: the
  vector is as it was, the elements made so far destroyed, the last first. While they turn into place: every
  element stays valid, their order unspecified.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 8> v = {1, 5};
    v.insert(v.begin() + 1, 2);
    v.insert(v.begin() + 2, 2, 3);
    v.insert(v.end(), {6, 7});
    println("{}", v);
    try {
        v.insert(v.begin(), {8, 9});
    } catch (const std::bad_alloc&) {
        println("as it was: {}", v);
    }
}
```

Output:

```text
[1, 2, 3, 3, 5, 6, 7]
as it was: [1, 2, 3, 3, 5, 6, 7]
```

## See also

- [insert_range](insert_range.md)
- [emplace](emplace.md)
- [erase](erase.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
