[sgcl](../../README.md) › [core](../README.md) › [box](README.md)

# sgcl::box\<T\>::get

```cpp
T* get() noexcept;                // (1)
const T* get() const noexcept;    // (2)
```

Returns the address of the value: in the room of the `box`, or in the managed object the `box` owns.

- (1–2) The same address; through a `const box` a pointer to `const`.

## Parameters

None.

## Return value

The address of the value; null only for a `box` moved from in unmanaged memory.

## Complexity

Constant.

## Exceptions

None.

## Notes

The one member a `box` that holds nothing may be read through: [operator\*, operator->](operator_deref.md) assert
on it in debug builds. Two `box`es never give the same address: each holds a value of its own.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    box<int> first(std::in_place, 7);
    box<int> second = first;
    println("{} {}", *first.get(), first.get() == second.get());
}
```

Output:

```text
7 false
```

## See also

- [operator\*, operator->](operator_deref.md): the value
- [sgcl::box\<T\>](README.md)
