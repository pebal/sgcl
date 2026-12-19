[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::operator=

```cpp
inplace_vector& operator=(const inplace_vector& other);                                                       // (1)
inplace_vector& operator=(inplace_vector&& other)                                                             // (2)
    noexcept(N == 0 || (std::is_nothrow_move_assignable_v<T> && std::is_nothrow_move_constructible_v<T>));
inplace_vector& operator=(std::initializer_list<T> ilist);                                                    // (3)
```

Replaces the elements: the ones there are assigned over, the rest made or destroyed.

1. Copies of `other`'s elements; a bitwise copy for a trivially copyable `T`.
2. `other`'s elements moved. `other` is empty after a move that completed when `T` is not trivially copyable, its
   elements destroyed as [clear](clear.md) destroys them; for a trivially copyable `T` it keeps its elements, as
   C++26's. A move into itself changes nothing. When an element's move throws, `other` keeps its elements, those
   moved from among them, and `*this` keeps what it holds at that point: the elements assigned or made so far, then
   those of its own not yet assigned over.
3. The elements of the list.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the vector whose elements to take |
| `ilist` | the elements |

## Return value

`*this`.

## Complexity

- (1–2) Linear in the sizes of both; for a trivially copyable `T`, one copy of the whole object, its `N` slots and
  the size, whatever the sizes.
- (3) Linear in the sizes of both.

## Exceptions

- (3) `bad_alloc` when the list holds more than `N` elements, before anything changes.
- What the copy or the move of `T` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<string, 4> a = {"a", "b", "c"};
    inplace_vector<string, 4> b = {"x"};
    a = b;
    println("{} {}", a, b);
    a = {"p", "q"};
    println("{}", a);
}
```

Output:

```text
["x"] ["x"]
["p", "q"]
```

## See also

- [assign](assign.md): replace the elements by a count of copies or a range
- [sgcl::inplace_vector\<T, N\>](README.md)
