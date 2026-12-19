[sgcl](../../README.md) › [core](../README.md) › [atomic_ref](../atomic_ref.md) › [handle](README.md)

# sgcl::atomic_ref\<H\>::operator=

```cpp
H operator=(const H& h) noexcept;                     // (1)
atomic_ref& operator=(const atomic_ref&) = delete;    // (2)
```

1. `store` of a copy of `h` made first, with `std::memory_order_seq_cst`: the handle viewed holds the object `h` held at the
   call, and the copy is returned.
2. A view is not assignable: it refers to one handle for its life.

## Parameters

| Parameter | Description |
|---|---|
| `h` | the handle stored |

## Return value

A handle to the object stored: the one `h` held at the call.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string greeting;
    atomic_ref a(greeting);
    a = string("hello");  // a store
    string text = a;  // a load
    println("{}", text);
}
```

Output:

```text
hello
```

## See also

- [store](store.md): the same with a memory order
- [load, operator H](load.md): the read
- [sgcl::atomic_ref\<H\>](README.md)
