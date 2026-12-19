[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::writer::add_file, async_add_file

```cpp
expected<void, error> add_file(string_view path) const;                               // (1)
expected<void, error> add_file(string_view path, const string& name) const;           // (2)
async::task<expected<void, error>> async_add_file(string path) const;                 // (3)
async::task<expected<void, error>> async_add_file(string path, string name) const;    // (4)
```

Writes the file at `path` as a whole entry, its [header](write_header.md) and its data, with the file's mode,
modification time and size, as [tar::create](../tar-create.md) writes each file of a tree: the file is read a block
at a time and never held whole. A symbolic link is followed: the entry is a regular file with the bytes of the file
it names.

1. The entry is named by the file's own name, [io::path::base](../../io/path/base.md)`(path)`: `"logs/today.txt"`
   gives `today.txt`.
2. The entry is named `name`, `/` between the parts (`"logs/today.txt"`).
3. Returns a task that does (1).
4. Returns a task that does (2).

- (1–4) What is checked before anything is written is the error of this call alone, and the archive goes on: a path
  that does not open, one that is not a regular file (a directory, a device), a name that ends in `/` (a
  directory's). A writer that failed, is closed or is inside an entry's data gives its error. Once the header is
  written, a read of the file that fails, or a file that changed size while it was read, leaves the entry short of
  the size its header says: kept as the writer's error, as a failure of `out` is.
- (1–2) The path is only read, the file opened, read and closed by the call, so it is taken as a
  [string_view](../../core/aliases.md): a string or a piece of one, a `std::string`, a literal. The name of (2) is
  kept as the entry's, so it is taken as a `const string&`: a string passes as it is, a literal or a `std::string`
  as a string made once at the call.
- (3–4) The task keeps the path and the name past the call, so it takes them as `string` by value, and it holds the
  writer's state, never the handle. The file's stat, open and close run on the
  [blocking pool](../../async/spawn_blocking.md), its data is read by the file's `async_read`, so the worker is let
  go while the file or `out` waits.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file to add |
| `name` | the entry's name, `/` between the parts |

## Return value

Nothing, or the [error](../error/README.md): `errc::io` with the file's error in `io_error()` when the path does not open
(`is_not_found()`), `errc::invalid_argument` for a path that is not a regular file or a name that ends in `/`; or the
writer's error, kept as its first: what [write_header](write_header.md) refuses, a failure of `out` or of the file's
read, a file that changed size, a call after the close (`errc::io` with the io error `io::errc::closed`), the error
kept from before.

## Complexity

Linear in the size of the file.

## Exceptions

- (1–4) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (3–4) before
  their task is made.
- (1–2) What the `write` of `out` throws; what the file's read throws (`std::system_error` for a file read through
  the reactor whose thread cannot be started).
- (3–4) Nothing else: the task carries what it throws.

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
    compress::tar::writer w(archive);
    w.add_file("logs/today.txt");
    w.add_file("notes.txt", "docs/notes.txt");
    println("{}", w.add_file("logs").error().message());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    compress::tar::reader r(archive);
    while (auto e = r.next()) {
        if (!*e) {
            break;  // the end
        }
        println("{} {}: {}", (*e)->name, (*e)->size, r.read_all()->size());
    }
}
```

Output:

```text
tar: not a regular file: logs
today.txt 16: 16
docs/notes.txt 5: 5
```

## See also

- [write_header](write_header.md), [write](write.md): an entry written by parts
- [tar::create](../tar-create.md): a whole directory
- [sgcl::compress::tar::writer](README.md)
