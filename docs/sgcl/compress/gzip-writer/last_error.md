[sgcl](../../README.md) › [compress](../README.md) › [gzip](../gzip/README.md) › [writer](README.md)

# sgcl::compress::gzip::writer::last_error

```cpp
const optional<io::error>& last_error() const;
```

Returns the first error the writer gave — a failure of `out`, a write or a flush after the close, a header the format
cannot write — kept: every write, flush and close after it gave that error at once and wrote nothing. A program that
wants to react before the close looks here, or at the result of a single write. A [reset](reset.md) clears it.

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
    compress::gzip::writer w(sink);
    println("{}", w.last_error().has_value());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    w.write("too late");
    w.write("and again");
    println("{}", w.last_error()->message());
}
```

Output:

```text
false
write gzip: stream closed
```

## See also

- [close](close.md): gives the same error
- [sgcl::compress::gzip::writer](README.md)
