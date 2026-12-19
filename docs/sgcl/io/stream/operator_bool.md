[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the value holds a stream. A default-constructed value holds none, and so does one made of an empty
handle (a default-constructed [file](../file/README.md)) or of a null pointer to a stream of the program's.

## Parameters

None.

## Return value

`true` when the value holds a stream, `false` when it is empty.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::stream none;
    io::file no_file;
    io::stream from_empty = no_file;
    io::file f = io::create("bool.bin").value();
    io::stream open = f;
    println("{} {} {}", bool(none), bool(from_empty), bool(open));
    if (auto done = open.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
false false true
```

## See also

- [(constructor)](stream.md)
- [sgcl::io::stream](README.md)
