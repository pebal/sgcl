[sgcl](../../README.md) › [compress](../README.md) › [snappy](../snappy/README.md) › [writer](README.md)

# sgcl::compress::snappy::writer::is_closed

```cpp
bool is_closed() const;
```

Checks whether the stream was closed: whether [close](close.md) ran past its first checks. A [reset](reset.md)
opens a new stream.

## Parameters

None.

## Return value

`true` after a close, `false` before it and after a reset.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::snappy::writer w(sink);
    println("{}", w.is_closed());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", w.is_closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md)
- [sgcl::compress::snappy::writer](README.md)
