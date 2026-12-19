[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::operator box_ptr\<void\>&

```cpp
operator box_ptr<void>&() noexcept;                // (1)
operator const box_ptr<void>&() const noexcept;    // (2)
```

Every `box_ptr<T>` is a `box_ptr<void>&`: the same word seen without its type, in its form (traced, or the cell's
address), so a function taking a `box_ptr<void>&` takes any of them, as a `tracked_ptr<T>` is a
[tracked_ptr\<void\>&](../tracked_ptr/operator_conv.md). [type](type.md), [is](is.md) and [as](as.md) still work on it,
since the type is the object's, not the pointer's. A `box_ptr<void>` by value is made through the converting
constructor (`T*` converts to `void*`).

## Parameters

None.

## Return value

This pointer, as a reference to a `box_ptr<void>`.

## Complexity

Constant.

## Exceptions

None.

## Notes

A store through the reference is a store into this pointer, with its barrier.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

bool holds_int(const box_ptr<void>& p) {
    return p.is<int>();
}

int main() {
    box_ptr<int> number = make_tracked<int>(1);
    box_ptr<void>& ref = number;  // the same word
    box_ptr<void> copy = number;
    println("{} {} {}", ref.is<int>(), copy.is<int>(), holds_int(number));

    ref = nullptr;
    println("{}", number == nullptr);
}
```

Output:

```text
true true true
true
```

## See also

- [(constructor)](box_ptr.md): constructs the pointer, a `box_ptr<void>` from any of them
- [type](type.md): the type the object was created with
- [sgcl::box_ptr\<T\>](README.md)
