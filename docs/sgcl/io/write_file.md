[sgcl](../README.md) › [io](README.md)

# sgcl::io::write_file, async_write_file

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> write_file(string_view path, string_view text,                       // (1)
                                     permissions p = permissions(0666));
    expected<void, error> write_file(string_view path, span<const byte> data,                  // (2)
                                     permissions p = permissions(0666));
    async::task<expected<void, error>> async_write_file(const string& path,                    // (3)
                                                        const string& text,
                                                        permissions p = permissions(0666))
        noexcept;
    async::task<expected<void, error>> async_write_file(const string& path,                    // (4)
                                                        const slice<const byte>& data,
                                                        permissions p = permissions(0666))
        noexcept;
    template<class T>
    async::task<expected<void, error>> async_write_file(const string& path, const T& text,     // (5)
                                                        permissions p = permissions(0666));
    expected<void, error> write_file(string_view path, string_view text,                       // (6)
                                     const write_options& o);
    expected<void, error> write_file(string_view path, span<const byte> data,                  // (7)
                                     const write_options& o);
    async::task<expected<void, error>> async_write_file(const string& path,                    // (8)
                                                        const string& text,
                                                        write_options o) noexcept;
    async::task<expected<void, error>> async_write_file(const string& path,                    // (9)
                                                        const slice<const byte>& data,
                                                        write_options o) noexcept;
    template<class T>
    async::task<expected<void, error>> async_write_file(const string& path, const T& text,     // (10)
                                                        write_options o);
}
```

The whole file at `path` written in one call: created or truncated ([create](create.md)), the bytes stored, closed,
the close's error reported too. A file it creates gets the permissions `p`, masked by the umask. Go's
`os.WriteFile`.

- (1–2), (6–7) On the calling thread. The path and the text are only read, so they are taken as a
  [string_view](../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
  literal, a `char*` or a `const char*`, each up to its NUL. A text built per call, a document's node, gives its
  `.as_string()` at the call.
- (3–5), (8–10) The same for a task, on the [blocking pool](../async/spawn_blocking.md): a disk has no readiness to
  wait for. The task holds the path, a [string](../core/string/README.md).

1. The characters of the text, read where they lie and kept by nothing once the call returns.
2. Bytes, the caller's memory, written from where they lie and kept by nothing once the call returns: a
   `vector<byte>`, an [array](../core/array/README.md), a [buffer](buffer/README.md)'s data, any slice of them, an
   array on the stack, a `std::vector`. A [crypto::secret_bytes](../crypto/secret_bytes/README.md) among them is
   written with no copy of the secret into a buffer nobody zeroes.
3. The characters of a [string](../core/string/README.md), which the task holds.
4. As (2), with what converts to a slice (a `vector`, a [buffer](buffer/README.md)'s data), which the task holds,
   and its owner with it, for its life: written as it is, however long the pool's thread runs. A `secret_bytes`
   converts only to a span and is not taken: a secret is written by (2) or (7), on a thread.
5. A literal or a character array (to its first NUL or its end), a `std::string_view`, a text slice or a
   `std::string`: the overload takes part only for these, an exact match where the conversions to a `string` and
   to bytes would tie. A text slice is held by the task as it is, with no copy (a piece of a string keeps the
   string); any other text is copied at the call into a managed object the task then holds: a string, or past a
   string's 4 GiB a block of the text's bytes.

- (6–10) As (1–5) with [write_options](write_options.md): the permissions in `o.mode`, and with `o.atomic` the file
  replaced atomically — the bytes written into a temporary file in the same directory, synced to the disk, renamed
  over the path, the directory synced — so that a reader, and the file after a crash, is the old file or the new
  one, never a part of either, Go's `renameio`.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |
| `text` | the characters to write |
| `data` | the bytes to write: (2, 7) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice, a `crypto::secret_bytes`), nothing of it kept once the call returns; (4, 9) a slice, which the task holds, and its owner with it, until it ends |
| `p` | the permissions of a file it creates, before the umask |
| `o` | the permissions and whether the file is replaced atomically |

## Return value

Nothing, or the [error](error/README.md) of the step that failed: of [create](create.md) (its operation `open`:
`is_not_found()` for a directory on the way that is not there, `is_permission()`, `EISDIR` for a directory), of the
write (`ENOSPC` for a full disk) or of the close. An atomic write fails at its own steps too: `open` of the
directory or of the temporary file (its path the file's), `sync`, `rename` (its path the temporary's and the file's)
and the directory's `sync`; the temporary file is removed and the old file is as it was.

## Complexity

Linear in the size of what is written: the bytes go out as [file::write](file/write.md) writes them, one system call
for each `INT_MAX` bytes (0x7ffff000 on Linux), the most one call is given.

## Exceptions

- (1–2) `std::system_error` when the path names a device, or a FIFO on a system other than macOS, which the file writes
  on the [reactor](../async/readable.md), the write has to wait, and the thread of the reactor, which its first use
  starts, cannot be made.
- (3–5) None: the task's own exceptions are the task's.
- (6–7) As (1–2).
- (8–10) None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("state.json", "{\"count\": 3}");
    println("{}", *io::read_text("state.json"));

    string text = "shorter";
    io::write_file("state.json", text);  // truncated first
    println("{}", *io::read_text("state.json"));

    vector<byte> bytes = {byte{0xff}, byte{0x00}};
    io::write_file("data.bin", bytes, io::permissions(0600));
    println("{}", *io::read_file("data.bin"));

    println("{}", io::write_file("no/such/dir/x.txt", "x").error().message());
}
```

Output:

```text
{"count": 3}
shorter
[255, 0]
open no/such/dir/x.txt: No such file or directory
```

A key written from where it lies, the `secret_bytes` itself, with no copy of it in a buffer nobody zeroes:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes key = crypto::random::secret(32);
    auto saved = io::write_file("key.bin", key, io::permissions(0600));
    println("{}", static_cast<bool>(saved));
    crypto::secret_bytes back = crypto::read_secret("key.bin").value();
    println("{} bytes, {}", back.size(), back == key);
}
```

Output:

```text
true
32 bytes, true
```

A task writes a file without holding a worker:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> save(string path, string text) {
    auto saved = co_await io::async_write_file(path, text);
    println("{} {}", path, static_cast<bool>(saved));
}

int main() {
    async::run(save("saved.txt", "saved by a task"));
    println("{}", *io::read_text("saved.txt"));
}
```

Output:

```text
saved.txt true
saved by a task
```

A file a crash must never leave cut off, replaced atomically:

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("config.toml", "level = 1\n", {.atomic = true});
    io::write_file("config.toml", "level = 2\n", {.mode = io::permissions(0600), .atomic = true});
    print("{}", *io::read_text("config.toml"));
    int temporary = 0;
    vector<io::directory_entry> entries = io::read_dir(".").value();
    for (const io::directory_entry& e : entries) {
        temporary += e.name.as_string_view().starts_with(".config.toml.tmp");
    }
    println("{}", temporary);
}
```

Output:

```text
level = 2
0
```

## See also

- [append_file](append_file.md): the bytes added at the end
- [write_options](write_options.md): the mode, the atomic replacement
- [read_file](read_file.md), [read_text](read_text.md): the other direction
- [create](create.md): a file to write piece by piece
- [sgcl::io::file](file/README.md)
