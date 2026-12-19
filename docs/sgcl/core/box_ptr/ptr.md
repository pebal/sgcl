[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::ptr, operator tracked_ptr\<T\>&

```cpp
tracked_ptr<T>& ptr() noexcept;                     // (1)
const tracked_ptr<T>& ptr() const noexcept;         // (2)
operator tracked_ptr<T>&() noexcept;                // (3)
operator const tracked_ptr<T>&() const noexcept;    // (4)
```

The `tracked_ptr` the `box_ptr` holds its object by: its own word where it is traced, the cell's word in unmanaged
memory, either one where a `tracked_ptr` lives. A reference, not a copy: every read through it is the `box_ptr`'s
read and every store its store, with its barrier.

- (1–2) By name.
- (3–4) The same reference as a conversion: a `box_ptr<T>` is passed as it is where a `tracked_ptr<T>&` or a
  `const tracked_ptr<T>&` is taken, which is how the functions of the library take a pointer.

## Parameters

None.

## Return value

A reference to the `tracked_ptr` the object is held by.

## Complexity

Constant.

## Exceptions

None.

## Notes

The reference is for code that takes a `tracked_ptr`, and for an [atomic_ref](../atomic_ref.md) over the
`box_ptr`: `atomic_ref a(p.ptr())` is the atomic of its word, for threads that store into and load from the same
`box_ptr`. A `tracked_ptr` of a base class is made from it as from any `tracked_ptr`:
`tracked_ptr<Base> b = p.ptr();`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int value;
};

int value_of(const tracked_ptr<Node>& node) {
    return node->value;
}

int main() {
    auto* current = new box_ptr<Node>();  // new memory: the object held through a cell
    atomic_ref word(current->ptr());
    word.store(make_tracked<Node>(3));
    tracked_ptr<Node> seen = word.load();

    current->ptr() = make_tracked<Node>(4);
    println("{} {}", seen->value, value_of(*current));
    delete current;
}
```

Output:

```text
3 4
```

## See also

- [get](get.md): the raw pointer
- [atomic_ref](../atomic_ref.md): the atomic of the word
- [sgcl::box_ptr\<T\>](README.md)
