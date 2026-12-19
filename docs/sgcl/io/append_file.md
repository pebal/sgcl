[sgcl](../README.md) › [io](README.md)

# sgcl::io::append_file, async_append_file

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> append_file(string_view path, string_view text,                       // (1)
                                      permissions p = permissions(0666));
    expected<void, error> append_file(string_view path, span<const byte> data,                  // (2)
                                      permissions p = permissions(0666));
    async::task<expected<void, error>> async_append_file(const string& path,                    // (3)
                                                         const string& text,
                                                         permissions p = permissions(0666))
        noexcept;
    async::task<expected<void, error>> async_append_file(const string& path,                    // (4)
                                                         const slice<const byte>& data,
                                                         permissions p = permissions(0666))
        noexcept;
    template<class T>
    async::task<expected<void, error>> async_append_file(const string& path, const T& text,     // (5)
                                                         permissions p = permissions(0666));
}
```

The bytes added at the end of the file at `path` in one call: opened with `write | create | append`
([open_flags](open_flags.md)), created when it is not there, the bytes stored, closed, the close's error reported
too. A file it creates gets the permissions `p`, masked by the umask. What a log is written with, one line a call.

- (1–2) On the calling thread. The path and the text are only read, so they are taken as a
  [string_view](../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
  literal, a `char*` or a `const char*`, each up to its NUL. A text built per call, a document's node, gives its
  `.as_string()` at the call.
- (3–5) The same for a task, on the [blocking pool](../async/spawn_blocking.md): a disk has no readiness to wait for.
  The task holds the path, a [string](../core/string/README.md).

1. The characters of the text, read where they lie and kept by nothing once the call returns.
2. Bytes, the caller's memory, written from where they lie and kept by nothing once the call returns: a
   `vector<byte>`, an [array](../core/array/README.md), a [buffer](buffer/README.md)'s data, any slice of them, an
   array on the stack, a `std::vector`, a [crypto::secret_bytes](../crypto/secret_bytes/README.md) with no copy of the
   secret.
3. The characters of a [string](../core/string/README.md), which the task holds.
4. As (2), with what converts to a slice (a `vector`, a [buffer](buffer/README.md)'s data), which the task holds,
   and its owner with it, for its life: written as it is, however long the pool's thread runs. A `secret_bytes`
   converts only to a span and is not taken: a secret is added by (2), on a thread.
5. A literal or a character array (to its first NUL or its end), a `std::string_view`, a text slice or a
   `std::string`: the overload takes part only for these, an exact match where the conversions to a `string` and
   to bytes would tie. A text slice is held by the task as it is, with no copy (a piece of a string keeps the
   string); any other text is copied at the call into a managed object the task then holds: a string, or past a
   string's 4 GiB a block of the text's bytes.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |
| `text` | the characters to add |
| `data` | the bytes to add: (2) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice, a `crypto::secret_bytes`), nothing of it kept once the call returns; (4) a slice, which the task holds, and its owner with it, until it ends |
| `p` | the permissions of a file it creates, before the umask |

## Return value

Nothing, or the [error](error/README.md) of the step that failed: of [open](open.md) (`is_not_found()` for a directory on
the way that is not there, `is_permission()`, `EISDIR` for a directory), of the write (`ENOSPC` for a full disk) or
of the close.

## Complexity

Linear in the size of what is written: the bytes go out as [file::write](file/write.md) writes them, one system call
for each `INT_MAX` bytes (0x7ffff000 on Linux), the most one call is given.

## Exceptions

- (1–2) `std::system_error` when the path names a device, or a FIFO on a system other than macOS, which the file writes
  on the [reactor](../async/readable.md), the write has to wait, and the thread of the reactor, which its first use
  starts, cannot be made.
- (3–5) None: the task's own exceptions are the task's.

## Notes

With `append`, the system puts every write at the end of the file at the moment it is made: processes appending to
one log at once do not write over each other's bytes. Bytes past `INT_MAX` (0x7ffff000 on Linux) go in more than
one write, and another process's write may come between them.

## Example

```cpp
#include <sgcl/io.h>
#include <string_view>

using namespace sgcl;

int main() {
    io::append_file("app.log", "started\n");  // created
    string line = "working\n";
    io::append_file("app.log", line);
    io::append_file("app.log", std::string_view("stopped\n"));
    print("{}", *io::read_text("app.log"));
}
```

Output:

```text
started
working
stopped
```

Records of fixed size, each made on the stack and added from there:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (int i : range(3)) {
        byte record[4] = {byte('r'), byte('0' + i), byte(':'), byte('\n')};
        io::append_file("records.bin", record);  // from the stack: nothing of it kept
    }
    print("{}", *io::read_text("records.bin"));
}
```

Output:

```text
r0:
r1:
r2:
```

A task adds to a file without holding a worker:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> note(string line) {
    co_await io::async_append_file("task.log", line);
}

int main() {
    async::run(note("first\n"));
    async::run(note("second\n"));
    print("{}", *io::read_text("task.log"));
}
```

Output:

```text
first
second
```

## See also

- [write_file](write_file.md): the whole file written over
- [open_flags](open_flags.md): `append`
- [sgcl::io::file](file/README.md)
