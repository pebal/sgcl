[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::erase, sgcl::erase_if (sgcl::inplace_vector)

```cpp
template<class T, size_t N, class U = T>
constexpr size_t erase(inplace_vector<T, N>& c, const U& value);    // (1)
template<class T, size_t N, class Pred>
constexpr size_t erase_if(inplace_vector<T, N>& c, Pred pred);      // (2)
```

Removes elements in one pass, the others keeping their order.

1. The elements equal to `value`. `value` may be an element of `c` (`erase(c, c[0])`). For a `T` that can be
   swapped (one that can be move constructed and move assigned, or has a `swap` of its own) no copy of it is made,
   for a `T` without a copy constructor and in a constant expression too, and the elements removed are those equal
   to it as it was at the call. For a `T` that cannot be swapped (move assignable, not move constructible) such an
   element is compared as `std::remove` compares it, where it stands while the removal moves elements over it, as
   `std::erase` does. Afterwards the reference names the slot it named, which may hold another element by then, or
   none. A `value` of another type `U` is never taken for an element and is compared as `std::erase` compares it.
2. The elements `pred` accepts.

## How it works

(1) with a `value` of a type `T` that can be swapped, whose address lies among the elements (in a constant
expression, where addresses of different objects cannot be ordered, always), makes the one pass of `std::remove`,
comparing with the value where it stands. A kept element whose move would land on the value's slot is exchanged
with the value instead, so the value goes on to the slot just read, behind every later write, and is never
overwritten while it is compared with. That costs a swap where `std::remove` would make a move, nothing else: no
allocation and no copy of the value. Any other `value`, and every `value` of a `T` that cannot be swapped, takes
`std::remove` itself.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the vector |
| `value` | the value to remove |
| `pred` | the predicate |

## Return value

The number of elements removed.

## Complexity

Linear in the size.

## Exceptions

- What the comparison or the predicate throws.
- What the move assignment of `T` throws, and in (1), when `value` is an element of `c` and `T` can be swapped,
  what its swap throws (`T`'s own, or `std::swap`'s move construction and two move assignments).

The vector then keeps its size, every element valid and their values unspecified, some of them moved from.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 8> v = {1, 2, 1, 3, 1};
    println("{} {}", erase(v, 1), v);
    println("{} {}", erase_if(v, [](int x) { return x > 2; }), v);

    inplace_vector<int, 8> w = {1, 2, 1, 2};
    println("{} {}", erase(w, w[0]), w);  // the value an element of the vector
}
```

Output:

```text
3 [2, 3]
1 [2]
2 [2, 2]
```

## See also

- [erase](erase.md): by position
- [sgcl::inplace_vector\<T, N\>](README.md)
