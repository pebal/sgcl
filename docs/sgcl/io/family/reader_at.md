[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::reader_at

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct reader_at;  // read_at(span<byte>, uint64_t) -> expected<size_t, error>, and
                       // stream_size(); async_read_at(slice<byte>, uint64_t) optional
}
```

The family of the files read at a position the call gives: whatever has `read_at(buffer, offset)`, which reads at
most the buffer from the offset, 0 at the end, with the file's own position untouched, as `pread` reads, and
`stream_size()`, the size of the file, and declares the family in one line. It is Go's `io.ReaderAt` with the
size beside it (DESIGN 732): what opens a ZIP, a 7z or a compound file from any source needs the size as much as
the reads, and a file that is read at positions knows it. Its members are a [file](../file/README.md) (`pread` of
the descriptor, the size by `fstat`), an [fs_file](../fs_file/README.md) (a read of the tree, the tree's stat), a
[net::sftp::file](../../net/sftp/file/README.md) (a request to the server) and every class of the program that
declares it. Two tasks may read at positions of their own at once, where one position would serialize them.

The family has no value of its own. With [seeker](seeker.md) it makes
[io::random_source](../random_source/README.md), the value an archive is opened from, which carries `read_at`,
`async_read_at` (the class's own, else `read_at` on the blocking pool), `seek` and `stream_size`. The family is
dynamic: every operation is called per buffer, record or message, never per element, and a member may be the
program's or kept past the call by code that does not know its type.

## Contract

What a function over `req::declares<io::family::reader_at> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `read_at(b, offset)` | `expected<size_t, error> read_at(span<byte> b, uint64_t offset)`; anything convertible to that result; `const` on a handle | the bytes put at the front of `b` from `offset`, at most `b.size()`, 0 at the end of the file; the file's own position untouched; or the error; nothing of `b`, the caller's memory, kept once it returns | required | the file's: a `pread`, a read of the tree, a round trip to the server |
| `stream_size()` | `expected<uint64_t, error> stream_size()`; anything convertible | the size of the file, nothing moved | required | the file's: `fstat`, the tree's stat, the server's |
| `async_read_at(b, offset)` | `async::task<expected<size_t, error>> async_read_at(slice<byte> b, uint64_t offset)`, exactly that task type | the same read, as a task; `b`, and its owner with it, held until the task ends | optional: `io::random_source` runs `read_at` on the blocking pool where the class has none | the file's |

The contract asks for no `noexcept`; a file's `read_at` is.

## Implications

`reader_at` implies nothing and is implied by nothing: a file read at positions need not seek (an `io::fs_file` has
no position), nor be a `reader`.

## Provider

None. Each `read_at` is a call of its own, and nothing is built over them. Membership is the line alone.

## Value

None alone; [io::random_source](../random_source/README.md) for a class that declares `reader_at` and `seeker` both:
`io::file`, `net::sftp::file`, a class of the program's; `io::fs_file`, which does not seek, is refused.

## The form of a function

- A function over any file read at positions by name takes the full class,
  `req::declares<io::family::reader_at> auto& f`, and calls `f.read_at(b, offset)`, `f.stream_size()`.
- A function that opens an archive from any source takes the value, `const io::random_source&`.
- A test checks membership with `static_assert(req::declares<T, io::family::reader_at>)`, and its negation for a
  type outside the family: `io::buffer`, `io::reader`, a class with `read_at` and no `stream_size`.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::reader_at>;`,
`read_at(span<byte>, uint64_t)` and `stream_size()` of the contract's shape, `async_read_at` beside them
where it can wait without a thread.

## Satisfied by

- [file](../file/README.md), [fs_file](../fs_file/README.md), [net::sftp::file](../../net/sftp/file/README.md),
  [random_source](../random_source/README.md);
- a class with the line, `read_at` and `stream_size`.

Not by [buffer](../buffer/README.md), [reader](../reader/README.md) or any other stream read from its
position, nor by a class with `read_at` alone.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// The record of a fixed size at an index, from any file read at positions
string record(const req::declares<io::family::reader_at> auto& f, uint64_t index) {
    vector<byte> room(4);
    size_t n = f.read_at(room, index * 4).value();
    return string(room.as_slice(0, n));
}

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("records.txt", "aaaabbbbcc").value();
    io::fs_file f = tree.open_file("records.txt").value();
    println("{} {} [{}] {}", record(f, 1), record(f, 2), record(f, 3), *f.stream_size());

    println("{} {}", req::declares<io::fs_file, io::family::reader_at>,
            req::declares<io::file, io::family::reader_at>);
    println("{} {}", req::declares<io::buffer, io::family::reader_at>,
            req::declares<io::fs_file, io::family::seeker>);
}
```

Output:

```text
bbbb cc [] 10
true true
false false
```

## See also

- [The families of io](README.md)
- [writer_at](writer_at.md): the other direction; [seeker](seeker.md): the other half of a random source
- [io::random_source](../random_source/README.md): a file read at positions that knows its size, as a value
- [file::read_at](../file/read_at.md), [fs_file::read_at](../fs_file/read_at.md),
  [net::sftp::file::read_at](../../net/sftp/file/read_at.md): the members' own reads
- [req::declares](../../core/req/declares.md)
