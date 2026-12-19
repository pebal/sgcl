[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [writer](README.md)

# sgcl::compress::flate::writer::is_closed

```cpp
bool is_closed() const;
```

Checks whether the stream was closed: whether [close](close.md) ran, whatever it gave. A [reset](reset.md) opens a
new stream.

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
    compress::flate::writer w(sink);
    println("{}", w.is_closed());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", w.is_closed());
    w.reset(io::buffer());
    println("{}", w.is_closed());
}
```

Output:

```text
false
true
false
```

## See also

- [close](close.md)
- [sgcl::compress::flate::writer](README.md)
