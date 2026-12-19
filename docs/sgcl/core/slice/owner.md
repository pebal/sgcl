[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::owner

```cpp
const tracked_ptr<const void>& owner() const noexcept;
```

The managed object the elements lie in, which the slice holds: the string, the buffer of a vector, the block of a
reader. Null for an empty slice: a default one and every empty piece ([subslice](subslice.md), [first](first.md),
[last](last.md), [substr](substr.md), the trims, the empty pieces of a string's `split`), which keeps nothing alive;
an empty range given with its owner, `slice(owner, p, p)`, and the slice of a container's empty buffer still hold it.
A non-empty piece holds the same owner as the slice it was cut from. A slice made again of the same owner and a piece
of its range, `slice(s.owner(), s.data(), n)`, is a piece of the same object.

## Parameters

None.

## Return value

A reference to the owner's tracked pointer.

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
    string text = "abcdef";
    string_slice whole = text;
    string_slice piece(whole.owner(), whole.data() + 2, 3);  // the same owner, explicitly
    slice<int> empty;
    println("{} {} {}", piece, piece.owner() == whole.owner(), empty.owner() == nullptr);
}
```

Output:

```text
cde true true
```

## See also

- [(constructor)](slice.md): a slice of an owner
- [sgcl::slice\<T\>](README.md)
