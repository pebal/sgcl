[sgcl](../../README.md) › [core](../README.md) › [box](README.md)

# sgcl::box\<T\>::operator=

```cpp
box& operator=(const box& o) noexcept(/* see below */);    // (1)
box& operator=(box&& o) noexcept(/* see below */);         // (2)
```

Assigns the value of another `box` to this one; each `box` keeps its place.

1. The value of `o` copied: `*this` holds a value of its own equal to `o`'s.
2. The value of `o` moved, `o` left with what the move of `T` leaves. Between two `box`es in unmanaged memory the
   object is handed over instead: the value this `box` held is destroyed at once, `o` holds nothing after, and
   neither value is moved.

A `box` that holds nothing (moved from in unmanaged memory) gets a value of its own again. Self-assignment leaves
the value as it is. (1) takes part only when `T` is copy-constructible and copy-assignable, (2) when it is
move-constructible and move-assignable; each is noexcept when the operations of `T` it calls are.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the `box` whose value is assigned |

## Return value

`*this`.

## Complexity

Constant, and the assignment of `T`; one managed allocation when a `box` that holds nothing gets a value.

## Exceptions

What the assignment, or for a `box` that holds nothing the constructor, of `T` throws; none when it is noexcept.
The value is left as the assignment of `T` leaves it.

## Notes

A value is assigned through the constructor that copies or moves one in: `b = value` makes a `box` of it and assigns
that by (2).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    box<string> greeting(string("hello"));
    box<string> other(string("bye"));
    other = greeting;  // a copy of the value
    *greeting = string("hello!");
    println("{} {}", *greeting, *other);

    greeting = string("hi");
    println("{} {}", *greeting, *other);
}
```

Output:

```text
hello! hello
hi hello
```

## See also

- [(constructor)](box.md): makes the value
- [swap](swap.md): exchanges the values of two `box`es
- [sgcl::box\<T\>](README.md)
