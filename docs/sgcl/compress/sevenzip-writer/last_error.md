[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [writer](README.md)

# sgcl::compress::sevenzip::writer::last_error

```cpp
const optional<error>& last_error() const noexcept;
```

Returns the first error the writer gave — a failure of the output, or the caller's: a name it refuses, data for a
directory, an entry after the close — kept: every `add`, `add_file`, `add_directory` and `close` after it returned
it and wrote nothing ([the error discipline](../family/archive_writer.md#contract) of the writers of an archive). A
write to an entry that was ended is not here: it fails by itself, and so does a file `add_file` cannot open. A
program that wants to react before the close looks at the result of each call, or here.

## Parameters

None.

## Return value

The first error, or `nullopt` while there was none.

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
    w.add("a.txt", string("a").as_span());
    println("{}", w.last_error().has_value());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    w.add("b.txt", string("b").as_span());
    println("{}", w.last_error()->io_error()->message());
}
```

Output:

```text
false
create 7z: stream closed
```

## See also

- [close](close.md): gives the same error
- [sgcl::compress::sevenzip::writer](README.md)
