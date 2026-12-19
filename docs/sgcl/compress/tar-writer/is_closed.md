[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::writer::is_closed

```cpp
bool is_closed() const;
```

Checks whether the archive was closed: whether [close](close.md) ran, whatever it gave. After it every
`write_header`, `write`, `add` and `add_file` answers `errc::io` with the io error `io::errc::closed`.

## Parameters

None.

## Return value

`true` after a close, `false` before it.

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
    io::buffer archive;
    compress::tar::writer w(archive);
    w.add("a.txt", string("a").as_span());
    println("{}", w.is_closed());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", w.is_closed());
    println("{}", w.add("b.txt", string("b").as_span()).error().message());
}
```

Output:

```text
false
true
input/output error: write_header tar: stream closed
```

## See also

- [close](close.md)
- [sgcl::compress::tar::writer](README.md)
