[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::entries

```cpp
slice<const entry> entries() const noexcept;
```

Returns every [entry](../sevenzip-entry/README.md) of the archive, in the archive's order: what its header says of each.
The slice keeps the entries alive, shared with the archive and its copies: it holds the buffer the open read the
entries into, taken over from its vector, so nothing destroys the entries one by one, and they die with the buffer
once neither the archive nor a slice of them is held. With the header encrypted, the entries are there only when the
archive was opened with the password.

## Parameters

None.

## Return value

The entries.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::sevenzip::writer w(archive);
    w.add_directory("docs");
    w.add("docs/a.txt", string("a").repeat(1000).as_span());
    w.add("docs/b.txt", string("b").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    for (auto& e : compress::sevenzip::archive::from(archive.data())->entries()) {
        println("{:10} {:5} {}", e.name, e.size, e.is_directory ? "directory" : "file");
    }
}
```

Output:

```text
docs           0 directory
docs/a.txt  1000 file
docs/b.txt     1 file
```

## See also

- [find](find.md), [walk](walk.md)
- [sgcl::compress::sevenzip::archive](README.md)
