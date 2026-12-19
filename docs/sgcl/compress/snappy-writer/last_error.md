[sgcl](../../README.md) › [compress](../README.md) › [snappy](../snappy/README.md) › [writer](README.md)

# sgcl::compress::snappy::writer::last_error

```cpp
const optional<io::error>& last_error() const;
```

Returns the first error the writer gave — a failure of `out`, a write after the close — kept: every write,
flush and close after it gave that error at once and wrote nothing. A [reset](reset.md) clears it.

## Parameters

None.

## Return value

The first error, or `nullopt` while there was none.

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
    if (auto done = w.close(); !done) println("{}", done.error().message());
    w.write("late");
    println("{}", w.last_error()->message());
    println("{}", w.close().error().message());
}
```

Output:

```text
write snappy: stream closed
write snappy: stream closed
```

## See also

- [close](close.md): gives the same error
- [sgcl::compress::snappy::writer](README.md)
