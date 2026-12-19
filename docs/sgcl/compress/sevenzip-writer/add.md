[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [writer](README.md)

# sgcl::compress::sevenzip::writer::add, async_add

```cpp
expected<void, error> add(string_view name, span<const byte> data);                            // (1)
expected<void, error> add(string_view name, span<const byte> data, const entry_info& info);    // (2)
async::task<expected<void, error>> async_add(string name, slice<const byte> data) noexcept;    // (3)
async::task<expected<void, error>> async_add(string name, slice<const byte> data,              // (4)
                                             entry_info info) noexcept;
```

Writes a whole entry: a [create](create.md) of the name and its data, coded into the current folder. A
`vector<byte>` passes as it is, a string as its bytes, `text.as_span()`. A name ending in `/` is a directory, as
[add_directory](add_directory.md) writes it, which takes no data: data given with it is `errc::invalid_argument`,
kept as the writer's first error, as the other writers of an archive answer it.

1. A file, modified now, mode 0644; `data` is a view, read before the call returns.
2. With the times, the mode, the link and the attributes of `info`; with `symlink`, `data` is the link's target.
3. Returns a task that does (1). The bytes are read when the task runs: `data`, a slice with its owner, keeps them
   alive until the task is done.
4. Returns a task that does (2), the same way.

- (1–4) The result is the writer's kept error, of this call or of one before it
  ([the error discipline](../family/archive_writer.md#contract) of the writers of an archive). A success says the
  entry was taken and coded, not that its bytes reached the output: they go out a quarter of a megabyte at a time as
  the folder fills, and the last of them, the header and the signature header at [close](close.md), whose result
  says whether they did.

## How it works

The data goes through the folder's coders in portions of 64 KB; what they make waits in plain memory of the writer,
which the collector's trigger counts, until a quarter of a megabyte is gathered, which this call then writes to the
output, so an `add` meets a failure of the output only when its data took the gathered bytes past that. A task of
(3–4) lets the worker go between the portions and writes the output through a managed block the file's write holds;
it holds the writer's state, never the writer, which may be moved or let go of before the task runs.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, UTF-8, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`, not through a symbolic link of the archive: [the rule](README.md#rules)) |
| `data` | the entry's data: (1–2) the caller's memory, read before the call returns; (3–4) a slice, which the task holds, and its owner with it, until it ends |
| `info` | its times, mode, link, attributes ([entry_info](../sevenzip-entry_info.md)) |

## Return value

Nothing, or the writer's [error](../error/README.md), kept as its first: a name refused (an empty one, one with a NUL
or not UTF-8, one [extract](../sevenzip-extract.md) would refuse: `errc::invalid_argument`), data for a directory
(`errc::invalid_argument`), an add after the close (`errc::io` with the io error `io::errc::closed`), a failure of
the output when this call wrote it (`errc::io`), or the error kept from before.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) What the writes of the output throw.
- (3–4) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::sevenzip::writer w(archive);
    w.add("notes.txt", string("remember the milk\n").as_span());
    w.add("latest", string("notes.txt").as_span(), {.symlink = true});
    auto unnamed = w.add("", string("no name").as_span());
    println("{}", unnamed.error().message());
    println("{}", w.add("more.txt", string("more").as_span()).has_value());  // the kept error
}
```

Output:

```text
7z: an entry name that is empty, has a NUL or is not UTF-8
false
```

In a task:

```cpp
#include <sgcl/async.h>
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> pack(io::buffer archive) {
    compress::sevenzip::writer w(archive);
    auto file = co_await w.async_add("a.txt", string("first\n"));
    auto dir = co_await w.async_add("logs/", {});
    auto done = co_await w.async_close();
    println("{} {} {}", file.has_value(), dir.has_value(), done.has_value());
}

int main() {
    io::buffer archive;
    async::spawn(pack(archive)).wait();
    for (auto& e : compress::sevenzip::archive::from(archive.data())->entries()) {
        println("{}: directory {}", e.name, e.is_directory);
    }
}
```

Output:

```text
true true true
a.txt: directory false
logs: directory true
```

## See also

- [create](create.md), [add_directory](add_directory.md)
- [add_file](add_file.md): a file as an entry
- [sgcl::compress::sevenzip::writer](README.md)
