[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::operator=

```cpp
box_ptr& operator=(const box_ptr& o) noexcept;                                                                                // (1)
template<class U, std::enable_if_t<std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr& operator=(const box_ptr<U>& o) noexcept;                                                                             // (2)
box_ptr& operator=(box_ptr&& o) noexcept;                                                                                     // (3)
template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr& operator=(const tracked_ptr<U>& p) noexcept;                                                                         // (4)
template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr& operator=(unique_ptr<U>&& u) noexcept;                                                                               // (5)
box_ptr& operator=(std::nullptr_t) noexcept;                                                                                  // (6)
template<class U, /* see below */>
box_ptr& operator=(box_ptr<U>&& o) noexcept;                                                                                  // (7)
```

Stores another pointer in this `box_ptr`: a store into the `tracked_ptr` it holds its object by, with its barrier.
The form stays (a traced word, or a cell): no assignment allocates.

1. The pointer of `o`.
2. The pointer of `o`, `U*` convertible to `T*`.
3. The pointer of `o`; `o` is null after and keeps its form. A move into itself changes nothing.
4. The pointer of `p`.
5. The object of `u`, released to the collector; `u` is empty after.
6. Null: the object lives on if anything else reaches it.
7. The same as (3) from a `box_ptr` of another type, `U*` convertible to `T*` and `U` not `T`: `o` is null after.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the `box_ptr` whose pointer is stored |
| `p` | the pointer to store |
| `u` | the owner the object is taken from |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Notes

No store allocates, so two threads storing into the same `box_ptr` race on one atomic word, as they do on a
`tracked_ptr`, and never on the making of a cell: a cell is taken by the constructor alone.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    box_ptr<int> current;
    current = make_tracked<int>(1);
    box_ptr<int> previous;
    previous = current;
    current = tracked_ptr(make_tracked<int>(2));
    println("{} {}", *previous, *current);

    previous = std::move(current);
    println("{} {}", *previous, current == nullptr);
}
```

Output:

```text
1 2
2 true
```

## See also

- [(constructor)](box_ptr.md): decides the form and stores the pointer
- [reset](reset.md): stores null or another pointer
- [sgcl::box_ptr\<T\>](README.md)
