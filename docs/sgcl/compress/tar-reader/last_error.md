[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::reader::last_error

```cpp
const optional<error>& last_error() const;
```

Returns the whole of the last failure: its code, the byte of the archive where it was found, the entry it was in. A
read of the entry's data gives a failure as an `io::error` of the compress category; this keeps the
[compress::error](../error/README.md) behind it.

## Parameters

None.

## Return value

The last failure, or `nullopt` while there was none.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    w.write_header({.name = "big.bin", .size = 5000});
    w.write(vector<byte>(5000));
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto cut = slice<const byte>(archive.data()).first(2048);  // cut short on the way
    compress::tar::reader r{io::buffer(cut)};
    r.next();
    auto data = r.read_all();
    println("{}", data.error().message());
    println("{}", r.last_error()->message());
}
```

Output:

```text
read tar entry big.bin: unexpected end of data
offset 2048: tar: entry big.bin: unexpected end of data
```

## See also

- [compress::error](../error/README.md)
- [sgcl::compress::tar::reader](README.md)
