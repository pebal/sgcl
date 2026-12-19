[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [writer](README.md)

# sgcl::compress::zip::writer::is_closed

```cpp
bool is_closed() const;
```

Checks whether the archive was closed: whether [close](close.md) ran, whatever it gave. After it every `create`,
`add`, `add_file` and `set_comment` answers `errc::io` with the io error `io::errc::closed`, and a write to an entry
`io::errc::closed`.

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
    compress::zip::writer w(archive);
    w.add("a.txt", string("a").as_span());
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
- [sgcl::compress::zip::writer](README.md)
