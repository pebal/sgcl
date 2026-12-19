[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::fs_file

```cpp
#include <sgcl/io/fs_file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class fs_file {
    public:
        using families = sgcl::families<family::closer, family::reader_at, family::writer_at>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::fs_file` is a file of an [io::fs](../fs/README.md) opened by handle ([fs::open_file](../fs/open_file.md)):
read and written at positions, its attributes read and set, synced and closed — what a file server (SFTP, WebDAV) does
with the files of the tree it serves, and what Go's `os.File` from `os.Root.OpenFile` gives. Where
[fs::open](../fs/open.md) gives a reader of a whole file from its start, an `fs_file` reads and writes any range of it,
as [io::file](../file/README.md)'s [read_at](../file/read_at.md) and [write_at](../file/write_at.md) do, whatever tree
it is in: a file of the disk under a [dir_fs](../dir_fs.md), a node of a [memory_fs](../memory_fs.md), or the bytes of
a file of a read-only tree.

## Rules

- A handle of one word: the copies are the same open file; it is closed by [close](close.md) or when the last copy
  goes. An `fs_file` made by the default constructor holds none (`!f`), nor does a copy of one: `operator bool` and
  `==` work on it, and every other operation throws `std::logic_error` at the call, an async form before its task is
  made; a closed one answers `EBADF`. It is a [req::handle](../../core/req/handle.md), so an
  [atomic](../../core/atomic-handle/README.md) of it compares and swaps by identity; one made with nothing holds a
  handle that is none.
- Calls from many threads at once are taken as they come; each read or write is at its own offset, with no offset
  shared among them.
- A write writes all its bytes or fails; a file opened to append writes each at its end, the offset aside.

## How it works

Every operation reaches the open file through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a file never makes.

On a [dir_fs](../dir_fs.md) the handle holds the descriptor the tree opened from its root without following a link on
the way, and each call is one system call on it (`pread`, `pwrite`, `write` for an append, `fstat`, `fsync`), but a
write past `INT_MAX` bytes (0x7ffff000 on Linux), the most one call is given, which takes one for each that many,
while a read returns at most that many; the task forms run the call on the
[blocking pool](../../async/spawn_blocking.md), as [io::file](../file/README.md)'s do. On a
[memory_fs](../memory_fs.md) the handle holds the file's node, and each call is a copy under the tree's lock, answered
at once (no thread switch for the task forms); a write within the tree's [limits](../memory_fs_options.md), the node's
bytes copied once first when a reader of [fs::open](../fs/open.md) still holds them, so that the reader keeps what it
opened. A file of a tree without [open_file](../fs/open_file.md) of its own (an [embedded_fs](../embedded_fs.md), a
file system of the program's) is its [read_file](../fs/read_file.md)'s bytes behind the handle, read-only.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](fs_file.md) | no file; an open one is made by fs::open_file |

#### Input/output

| Function | Description |
|---|---|
| [read_at, async_read_at](read_at.md) | reads bytes at an offset |
| [write_at, async_write_at](write_at.md) | writes bytes at an offset |
| [sync](sync.md) | what was written, on the medium |
| [close](close.md) | closes the file |

#### Attributes

| Function | Description |
|---|---|
| [stat](stat.md) | the open file's attributes |
| [stream_size](stream_size.md) | the size of the file, from the tree's stat |
| [set_info](set_info.md) | changes the attributes given |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether the handle holds a file |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same open file |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    io::fs_file f = tree.open_file("notes.txt", {.write = true, .create = true}).value();
    f.write_at(string("hello world").as_span(), 0).value();
    f.write_at(string("W").as_span(), 6).value();
    vector<byte> buffer(11);
    size_t n = f.read_at(buffer, 0).value();
    println("{}", string(buffer.as_slice(0, n)));
    println("{}", f.stat().value().size);
    f.close().value();
}
```

Output:

```text
hello World
11
```

## See also

- [fs::open_file](../fs/open_file.md): what opens one
- [open_mode](../open_mode.md), [info_change](../info_change.md)
- [io::file](../file/README.md): a file of the disk by its path
- [net::sftp::serve](../../net/sftp/serve.md), [net::webdav::server](../../net/webdav/server/README.md): the servers
  over it
