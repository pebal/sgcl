[sgcl](../../README.md) › [io](../README.md) › [buffered_writer](README.md)

# sgcl::io::buffered_writer::underlying

```cpp
io::writer underlying() const;
```

Returns the stream the writer writes through its block, as the [io::writer](../writer/README.md) it was made of: a copy of
that handle, the same stream. A write to it goes past the block, ahead of the bytes the block still holds.

## Parameters

None.

## Return value

The stream underneath.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    io::buffered_writer w(out);
    w.write("second");
    w.underlying().write("first, ");  // past the block
    w.flush();
    println("{}", out.text());
}
```

Output:

```text
first, second
```

## See also

- [io::writer](../writer/README.md): what it is
- [flush](flush.md): writes the block to it
- [sgcl::io::buffered_writer](README.md)
