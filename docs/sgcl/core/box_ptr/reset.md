[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::reset

```cpp
void reset() noexcept;                                                                                                        // (1)
template<class U, std::enable_if_t<std::is_convertible_v<typename tracked_ptr<U>::element_type*, element_type*>, int> = 0>
void reset(const tracked_ptr<U>& p) noexcept;                                                                                 // (2)
void reset(element_type* p) noexcept;                                                                                         // (3)
```

Stores another pointer in this `box_ptr`'s word; the form stays.

1. Null: `*this = nullptr`.
2. The pointer of `p`, `U*` convertible to `T*`: `*this = p`.
3. A raw pointer, under the rules of the raw constructor ([(constructor)](box_ptr.md), 9): one store with its
   barrier.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer to store |

## Return value

None.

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
    box_ptr<int> slot = make_tracked<int>(1);
    tracked_ptr next = make_tracked<int>(2);
    slot.reset(next);
    println("{}", *slot);
    slot.reset();
    println("{}", slot == nullptr);
}
```

Output:

```text
2
true
```

## See also

- [operator=](operator_assign.md): stores another pointer
- [sgcl::box_ptr\<T\>](README.md)
