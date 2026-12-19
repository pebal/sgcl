[sgcl](../../README.md) › [compress](../README.md) › [lzma](../lzma/README.md) › [writer](README.md)

# sgcl::compress::lzma::writer::last_error

```cpp
const optional<io::error>& last_error() const;
```

Returns the first error the writer gave — a failure of `out`, options out of range, a write after the close — kept:
every write and close after it gave that error at once and wrote nothing. A [reset](reset.md) clears it.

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
    compress::lzma::writer w(sink, {.level = compress::level::huffman_only});
    w.write("first");
    w.write("second");
    println("{}", w.last_error()->message());
    println("{}", w.close().error().message());
}
```

Output:

```text
write lzma: invalid argument
write lzma: invalid argument
```

## See also

- [close](close.md): gives the same error
- [sgcl::compress::lzma::writer](README.md)
