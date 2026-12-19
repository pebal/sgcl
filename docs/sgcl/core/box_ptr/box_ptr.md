[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::box_ptr

```cpp
box_ptr() noexcept;                                                                                                           // (1)
box_ptr(std::nullptr_t) noexcept;                                                                                             // (2)
template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr(const tracked_ptr<U>& p) noexcept;                                                                                    // (3)
template<class U, std::enable_if_t<std::is_convertible_v<typename unique_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr(unique_ptr<U>&& u) noexcept;                                                                                          // (4)
box_ptr(const box_ptr& o) noexcept;                                                                                           // (5)
template<class U, std::enable_if_t<std::is_convertible_v<typename box_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr(const box_ptr<U>& o) noexcept;                                                                                        // (6)
box_ptr(box_ptr&& o) noexcept;                                                                                                // (7)
template<class U, /* see below */>
box_ptr(box_ptr<U>&& o) noexcept;                                                                                             // (8)
template<class U, std::enable_if_t<std::is_convertible_v<U*, element_type*>, int> = 0>
explicit box_ptr(U* p) noexcept;                                                                                              // (9)
template<class U, std::enable_if_t<std::is_convertible_v<typename root_ptr<U>::element_type*, element_type*>, int> = 0>
box_ptr(const root_ptr<U>& r) noexcept;                                                                                       // (10)
box_ptr(const box_ptr& o, barrier::off_t) noexcept;                                                                           // (11)
```

Decides the form by the address of the `box_ptr` (a traced word on a stack or in managed memory, a cell taken from
the thread's cell allocator anywhere else) and stores the pointer from one of the sources below. In unmanaged memory
every constructor takes a cell, the null ones included: the `box_ptr` may be assigned to later.

1. A null pointer.
2. The same as (1).
3. The pointer of `p`, `U*` convertible to `T*`.
4. The object of `u`, released from its owner as a `tracked_ptr` takes it: `box_ptr<T> p = make_tracked<T>(...)`.
   `u` is empty after.
5. The pointer of `o`, shared.
6. The pointer of `o`, `U*` convertible to `T*`.
7. The pointer of `o`, in the form decided here; `o` is null after and keeps its form.
8. The same as (7) from a `box_ptr` of another type, `U*` convertible to `T*` and `U` not `T`: `o` is null after,
   as a `tracked_ptr`'s converting move leaves its source.
9. A raw pointer, under the rules of [tracked_ptr](../tracked_ptr/tracked_ptr.md)'s raw constructor: a managed object
   or a part of it (a member, a base), never an element of a container's buffer, never an object a `unique_ptr` owns.
10. The pointer of a `root_ptr` of another type (a derived class, or `const`).
11. The word of `o` stored without the write barrier, for a node built in place ([store](store.md)).

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer to store |
| `u` | the owner the object is taken from |
| `o` | the `box_ptr` whose pointer is stored |
| `r` | the root whose pointer is stored |

## Complexity

Constant: the test of two address ranges; in unmanaged memory a cell from the thread's allocator, and one managed
allocation per block of cells.

## Exceptions

None.

## Notes

The constructor registers the thread with the collector, as a `tracked_ptr`'s does. No move takes a cell from
another `box_ptr`: a `box_ptr` moved into unmanaged memory takes a cell of its own, and one moved onto a stack or
into managed memory needs none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

struct Node {
    int value;
};

int main() {
    std::vector<box_ptr<Node>> handles;  // a cell each: unmanaged memory
    handles.emplace_back(make_tracked<Node>(1));
    tracked_ptr<Node> first = handles[0];
    box_ptr from_tracked = first;  // on the stack: a traced word
    box_ptr copy = handles[0];
    box_ptr<Node> none;
    println("{} {} {}", from_tracked->value, copy == first, none == nullptr);

    box_ptr moved = std::move(handles[0]);
    println("{} {}", handles[0] == nullptr, moved->value);
}
```

Output:

```text
1 true true
true 1
```

## See also

- [operator=](operator_assign.md): stores another pointer
- [ptr, operator tracked_ptr\<T\>&](ptr.md): the `tracked_ptr` the object is held by
- [sgcl::box_ptr\<T\>](README.md)
