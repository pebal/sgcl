[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [writer](README.md)

# sgcl::compress::sevenzip::writer::create

```cpp
expected<io::writer, error> create(string_view name) noexcept;                            // (1)
expected<io::writer, error> create(string_view name, const entry_info& info) noexcept;    // (2)
```

Ends the entry before and starts a new one: gives an [io writer](../../io/writer/README.md) of its data, which goes into the
current folder through its coders as it is written (a new folder when the entry calls for another filter or the
folder is full). The next `create`, `add` or `add_directory` ends it; the entry writer's own `close()` does too, and
may be left out. A name ending in `/` is a directory, which takes no data. A write to an entry that was ended is
`io::errc::closed`, an error of that write alone, which the writer does not keep. The entry writer's `write` and
`async_write` encode in portions of 64 KB; `async_write` lets the worker go between them.

1. A file, modified now, mode 0644.
2. With the times, the mode, the link and the attributes of `info`.

- (1–2) The error of this entry — a name refused, a create after the close — is kept as the writer's first error and
  returned. Once an error was kept before, `create` gives an entry writer whose writes give it, so a program that
  writes freely and checks at the close never fails at `*w.create(name)` and finds the error there
  ([the error discipline](../family/archive_writer.md#contract) of the writers of an archive).
- (1–2) There is no `async_create`: a 7z entry's start writes nothing to the output, the entry before it ending into
  the folder's records and its coders, so it does not wait; zip's `create`, which writes the entry's local header,
  has its task form.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, UTF-8, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`, not through a symbolic link of the archive: [the rule](README.md#rules)) |
| `info` | its times, mode, link, attributes ([entry_info](../sevenzip-entry_info.md)) |

## Return value

The writer of the entry's data, or the [error](../error/README.md), kept as the writer's first: a name refused (an
empty one, one with a NUL or not UTF-8, one [extract](../sevenzip-extract.md) would refuse:
`errc::invalid_argument`), a create after the close (`errc::io` with the io error `io::errc::closed`).

## Complexity

Constant, and the end of the entry before.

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
    io::writer log = *w.create("app.log");
    for (string line : {"started\n", "stopped\n"}) {
        log.write(line);
    }
    w.create("other.log");  // ends app.log
    println("{}", log.write("too late\n").error().message());
    println("{}", w.close().has_value());
}
```

Output:

```text
write 7z: stream closed
true
```

## See also

- [add](add.md): a whole entry
- [sgcl::compress::sevenzip::writer](README.md)
