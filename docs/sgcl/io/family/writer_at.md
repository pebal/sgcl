[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::writer_at

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct writer_at;  // write_at(span<const byte>, uint64_t) -> expected<size_t, error>;
                       // async_write_at(slice<const byte>, uint64_t) optional
}
```

The family of the files written at a position the call gives: whatever has `write_at(data, offset)`, which writes
all of the data at the offset or fails, with the file's own position untouched, as `pwrite` writes, and declares
the family in one line. It is Go's `io.WriterAt`. Its members are a [file](../file/README.md) (`pwrite` of the
descriptor), an [fs_file](../fs_file/README.md) (a write into the tree), a
[net::sftp::file](../../net/sftp/file/README.md) (a request to the server) and every class of the program that
declares it.

The family has no value and no provider: no function of the library takes "any file written at positions" as a
value, and each `write_at` is a call of its own. The family is dynamic: every operation is called per buffer, record
or message, never per element, and a member may be the program's or kept past the call by code that does not know
its type.

## Contract

What a function over `req::declares<io::family::writer_at> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `write_at(b, offset)` | `expected<size_t, error> write_at(span<const byte> b, uint64_t offset)`; anything convertible to that result; `const` on a handle | all of `b` written at `offset`, `b.size()`, the file grown where it ends before; the file's own position untouched; or the error; nothing of `b`, the caller's memory, kept once it returns | required | the file's: a `pwrite`, a write into the tree, a round trip |
| `async_write_at(b, offset)` | `async::task<expected<size_t, error>> async_write_at(slice<const byte> b, uint64_t offset)`, exactly that task type | the same, as a task; `b`, and its owner with it, held until the task ends | optional | the file's |

The contract asks for no `noexcept`; a file's `write_at` is.

## Implications

`writer_at` implies nothing and is implied by nothing: a file written at positions need not be read at them, nor
seek.

## Provider

None. Each `write_at` is a call of its own, and nothing is built over it.

## Value

None. No function of the library takes "any file written at positions" as a value or keeps one past the call;
a function over the family takes the full class.

## The form of a function

- A function over any file written at positions takes the full class,
  `req::declares<io::family::writer_at> auto& f`, and calls `f.write_at(b, offset)`.
- A test checks membership with `static_assert(req::declares<T, io::family::writer_at>)`, and its negation for
  a type outside the family: `io::buffer`, `io::writer`, a class with `write_at` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::writer_at>;`, and
`write_at(span<const byte>, uint64_t)` of the contract's shape, `async_write_at` beside it where it can wait
without a thread.

## Satisfied by

[file](../file/README.md), [fs_file](../fs_file/README.md), [net::sftp::file](../../net/sftp/file/README.md); a
class with the line and `write_at`.

Not by [buffer](../buffer/README.md), whose `seek` and `write` do the same in two calls, by
[writer](../writer/README.md), nor by a class with `write_at` and no line.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A record of a fixed size put in place, in any file written at positions
void put_record(const req::declares<io::family::writer_at> auto& f, uint64_t index,
                const string& text) {
    f.write_at(text.as_span(), index * 4).value();
}

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("records.txt", "aaaabbbbcccc").value();
    io::fs_file f = tree.open_file("records.txt", {.write = true}).value();
    put_record(f, 1, "BBBB");
    println("{}", tree.read_text("records.txt").value());

    println("{} {}", req::declares<io::fs_file, io::family::writer_at>,
            req::declares<io::file, io::family::writer_at>);
    println("{}", req::declares<io::buffer, io::family::writer_at>);
}
```

Output:

```text
aaaaBBBBcccc
true true
false
```

## See also

- [The families of io](README.md)
- [reader_at](reader_at.md): the other direction
- [file::write_at](../file/write_at.md), [fs_file::write_at](../fs_file/write_at.md),
  [net::sftp::file::write_at](../../net/sftp/file/write_at.md): the members' own writes
- [req::declares](../../core/req/declares.md)
