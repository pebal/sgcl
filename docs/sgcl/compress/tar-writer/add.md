[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::writer::add, async_add

```cpp
expected<void, error> add(const string& name, span<const byte> data) const;                 // (1)
async::task<expected<void, error>> async_add(string name, slice<const byte> data) const;    // (2)
```

Writes a whole entry: its [header](write_header.md), a regular file of the data's size, mode 0644, modified now to
the whole second (the header's `mtime` holds it and no pax record goes before the entry: a 64-byte entry costs
512 + 512 bytes and the archive's end 1024, as Go's archive/tar writes it), and its data, padded to its block, as
zip's and 7z's `add` write theirs ([the writers of an archive](../family/archive_writer.md)). A `vector<byte>` passes
as it is, a string as its bytes, `text.as_span()`. A
name ending in `/` is a directory, mode 0755, which takes no data: data given with it is `errc::invalid_argument`,
kept as the writer's first error.

1. Blocks the calling thread for the writes of `out`; `data` is a view, read before the call returns.
2. Returns a task that does the same and gives the worker back while `out` writes. The name is kept in the task's
   frame, and the bytes are read when the task runs: `data`, a slice with its owner, keeps them alive until the task
   is done.

- (1–2) The name is kept as the entry's, so (1) takes it as a `const string&`: a string passes as it is, a literal
  or a `std::string` as a string made once at the call.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`, not through a symbolic link of the archive: [the rules](README.md#rules)) |
| `data` | the entry's data: (1) the caller's memory, read before the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

Nothing, or the writer's [error](../error/README.md), kept as its first: what [write_header](write_header.md) refuses
(an empty name, a NUL in a name, a name [extract](../tar-extract.md) would refuse, the data of the entry before not
whole: `errc::invalid_argument`), data for a directory (`errc::invalid_argument`), an add after the close
(`errc::io` with the io error `io::errc::closed`), a failure of `out` (`errc::io`), or the error kept from before.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    w.add("logs/", {});
    w.add("logs/app.log", string("started\n").as_span());
    println("{}", w.close().has_value());

    compress::tar::reader r(archive);
    while (auto e = r.next()) {
        if (!*e) {
            break;  // the end
        }
        println("{} {} {:o}", (*e)->name, (*e)->size, int((*e)->mode));
    }

    io::buffer other;
    compress::tar::writer refused(other);
    println("{}", refused.add("empty/", string("data").as_span()).error().message());
}
```

Output:

```text
true
logs/ 0 755
logs/app.log 8 644
tar: data for a directory: empty/
```

## See also

- [write_header](write_header.md), [write](write.md): an entry written by parts
- [add_file](add_file.md): a file as an entry
- [sgcl::compress::tar::writer](README.md)
