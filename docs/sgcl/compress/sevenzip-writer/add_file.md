[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [writer](README.md)

# sgcl::compress::sevenzip::writer::add_file, async_add_file

```cpp
expected<void, error> add_file(string_view path);                                        // (1)
expected<void, error> add_file(string_view path, string_view name);                      // (2)
async::task<expected<void, error>> async_add_file(string path) noexcept;                 // (3)
async::task<expected<void, error>> async_add_file(string path, string name) noexcept;    // (4)
```

Writes the file at `path` as a whole entry, with the file's mode and modification time, as
[sevenzip::create](../sevenzip-create.md) writes each file of a tree: the file is read a block at a time, encoded as
it comes and never held whole. A symbolic link is followed: the entry holds the bytes of the file it names.

1. The entry is named by the file's own name, [io::path::base](../../io/path/base.md)`(path)`: `"logs/today.txt"`
   gives `today.txt`.
2. The entry is named `name`, `/` between the parts (`"logs/today.txt"`).
3. Returns a task that does (1).
4. Returns a task that does (2).

- (1–4) What is checked before anything is begun is the error of this call alone, not kept, and the archive goes on:
  a path that does not open, one that is not a regular file (a directory, a device), a name that ends in `/` (a
  directory's). A writer that failed or is closed gives its error. A read of the file that fails once the entry has
  begun would leave the entry short of the file: it is kept as the writer's error, as a failure of the output is.
- (1–2) The path and the name are only read, the file opened, read and closed by the call and the name copied by
  the writer, so both are taken as a [string_view](../../core/aliases.md): a string or a piece of one, a
  `std::string`, a literal.
- (3–4) The task keeps the path and the name past the call, so it takes them as `string` by value, and it holds the
  writer's state, never the writer. The file's stat, open and close run on the
  [blocking pool](../../async/spawn_blocking.md), its data is read by the file's `async_read` and coded in portions
  of 64 KB, the worker let go between them.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file to add |
| `name` | the entry's name, `/` between the parts |

## Return value

Nothing, or the [error](../error/README.md): `errc::io` with the file's error in `io_error()` when the path does not open
(`is_not_found()`), `errc::invalid_argument` for a path that is not a regular file or a name that ends in `/`; or the
writer's error, kept as its first ([last_error](last_error.md)): a name the archive cannot hold, a failure of the
output or of the file's read, an entry after the close (`errc::io` with the io error `io::errc::closed`), the error
kept from before.

## Complexity

Linear in the size of the file.

## Exceptions

- (1–2) What the file's read and the writes of the output throw (`std::system_error` for a file read through the
  reactor whose thread cannot be started).
- (3–4) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir("logs");
    io::write_file("logs/today.txt", "started\nstopped\n");
    io::write_file("notes.txt", "keep\n");

    io::buffer archive;
    compress::sevenzip::writer w(archive);
    w.add_file("logs/today.txt");
    w.add_file("notes.txt", "docs/notes.txt");
    println("{}", w.add_file("notes.txt", "notes/").error().message());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::sevenzip::archive::from(archive.data());
    for (auto& e : a->entries()) {
        println("{}: {} bytes", e.name, e.size);
    }
}
```

Output:

```text
7z: a file's entry named as a directory: notes/
today.txt: 16 bytes
docs/notes.txt: 5 bytes
```

## See also

- [add](add.md): an entry of bytes in memory
- [create](create.md): an entry written as a stream
- [sevenzip::create](../sevenzip-create.md): a whole directory
- [sgcl::compress::sevenzip::writer](README.md)
