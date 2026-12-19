[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::write_at, async_write_at

```cpp
expected<size_t, error> write_at(span<const byte> data, uint64_t offset) const;       // (1)
async::task<expected<size_t, error>> async_write_at(const slice<const byte>& data,    // (2)
                                                    uint64_t offset) const;
```

Writes the whole of `data` at `offset` bytes from the beginning of the file: the `pwrite(2)` of the descriptor, made
again for the rest after a short write and when a signal interrupts it. One call is given at most `INT_MAX` bytes
(0x7ffff000 on Linux; macOS refuses more with `EINVAL`), so larger `data` is written in as many calls as it takes.
The file's own position is untouched, so that any number of threads and tasks write one file at once without a seek
between them. A write past the end leaves a hole of zeros before it.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md), whatever the descriptor.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to write: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `offset` | where the write starts, from the beginning of the file |

## Return value

The size of `data`: everything was written. Or the [error](../error/README.md), its operation `write_at` and its path the
file's: `errc::closed` for a closed file, otherwise the `errno` of `pwrite(2)` (`EBADF` for a file opened only for
reading, `ESPIPE` for a pipe).

## Complexity

Linear in the size of `data`: one system call for each `INT_MAX` bytes (0x7ffff000 on Linux), more after a short
write.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Notes

The data of (2) stays alive while the task awaits: it is a slice with its owner (a `string`, a `vector`), written as
it is, and the owner keeps it alive however long the pool's thread, which may outlive the frame of a task let go of,
runs.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("data.bin", "HEADER..body..........FOOTER..");
    io::file data = io::open("data.bin", io::open_flags::read | io::open_flags::write);
    vector<byte> header(6);
    data.read_full(header);
    uint64_t size = data.size().value();  // the end, the position kept
    data.write_at(string("footer").as_span(), size - 8);
    println("{}", *data.tell());  // still after the header
    data.sync();
    if (auto done = data.close(); !done) println("{}", done.error().message());
    println("{}", *io::read_text("data.bin"));
}
```

Output:

```text
6
HEADER..body..........footer..
```

## See also

- [read_at, async_read_at](read_at.md): the other direction
- [write, async_write](write.md): a write at the position
- [sgcl::io::file](README.md)
