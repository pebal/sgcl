[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::seeker

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct seeker;  // seek(int64_t, seek_from) -> expected<uint64_t, error>, and
                    // stream_size() -> expected<uint64_t, error>
}
```

The family of the streams with a position: whatever has `seek(offset, from)`, which moves the position and returns
where it is, counted from the first byte, and `stream_size()`, the size of the stream with the position kept, and
declares the family in one line. It is Go's `io.Seeker` with the size beside it, which Go keeps apart
(`zip.NewReader(r, size)`): what opens an archive from any source needs both, so the contract carries both
(DESIGN 722, 732). Its members are a [file](../file/README.md), a [buffer](../buffer/README.md), a
[net::sftp::file](../../net/sftp/file/README.md) and every class of the program that declares it.

The family has no value of its own: no function of the library takes "any seeker" as a value. With
[reader_at](reader_at.md) it makes [io::random_source](../random_source/README.md), the value an archive is opened
from, which carries `seek`, `stream_size`, `tell` and `rewind`. The family is dynamic: every operation is called per
buffer, record or message, never per element, and a member may be the program's or kept past the call by code that
does not know its type.

## Contract

What a function over `req::declares<io::family::seeker> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `seek(offset, from)` | `expected<uint64_t, error> seek(int64_t offset, seek_from from)`; anything convertible to that result; `const` on a handle | the position moved to `offset` counted from `from` ([seek_from](../seek_from.md): the first byte, the position, the end); the new position, counted from the first byte; or the error (a position before the first byte, a closed file) | required | the stream's: a system call for a file, a store for a buffer |
| `stream_size()` | `expected<uint64_t, error> stream_size()`; anything convertible | the size of the stream, the position kept | required: the class's own where it has a cheaper way (a file by `fstat`), else the provider's over `seek` | the class's: one system call for a file, three seeks from the provider |

The contract asks for no `noexcept`; a file's and a buffer's `seek` are.

## Implications

`seeker` implies nothing and is implied by nothing: a stream that seeks need not read at positions (a `buffer` does
not), and a file read at positions need not seek (an `io::fs_file`).

## Provider

[mixin::seeker\<D\>](../mixin/seeker/README.md) gives a class with `seek` the questions asked of a position:
[tell](../mixin/seeker/tell.md), one seek; [stream_size](../mixin/seeker/stream_size.md), the end, the position and
back, three seeks, which a class's own `stream_size` hides where it knows a cheaper way;
[rewind](../mixin/seeker/rewind.md), one seek. Each member comes in two forms, in the constness of `D`'s `seek`: the
`const` form where `seek` is `const` (a handle's is), the other on a mutable object. A class without the provider
meets the contract with a `stream_size` of its own.

## Value

None alone; [io::random_source](../random_source/README.md) for a class that declares `seeker` and `reader_at` both.

## The form of a function

- A function over any seeker by name takes the full class, `req::declares<io::family::seeker> auto& s`, and
  calls `s.seek(0, io::seek_from::end)`, `s.stream_size()`, and the provider's `s.tell()`, `s.rewind()` where
  the class derives it.
- A function that needs a seeker that is read at positions takes the value, `const io::random_source&`.
- A test checks membership with `static_assert(req::declares<T, io::family::seeker>)`, and its negation for a
  type outside the family: a class with `seek` and no `stream_size`, `io::reader`, `io::fs_file`.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::seeker>;`, and
`seek(int64_t, io::seek_from)` of the contract's shape; it derives [mixin::seeker](../mixin/seeker/README.md) for
`stream_size`, `tell` and `rewind`, or writes `stream_size` itself.

## Satisfied by

- [file](../file/README.md): `seek` by `lseek`, its own `stream_size` by `fstat`;
- [buffer](../buffer/README.md): `seek` of the write position, the provider's `stream_size` (the bytes held);
- [net::sftp::file](../../net/sftp/file/README.md): `seek` of the client's position, its own `stream_size` by the server's
  stat;
- [random_source](../random_source/README.md);
- a class with the line, `seek` and `stream_size`.

Not by a class with `seek` alone, nor by `io::reader`, `io::stream`, `io::fs_file`.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A seeker of the program's: a position over a device of 1000 bytes, seek alone,
// stream_size and the rest from the provider, in the constness of its seek
// (const here, so a const device has them too)
class device : public io::mixin::seeker<device> {
public:
    using families = sgcl::families<io::family::seeker>;

    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) const {
        int64_t base = 0;
        if (from == io::seek_from::current) {
            base = _at;
        } else if (from == io::seek_from::end) {
            base = 1000;
        }
        _at = base + offset;
        return uint64_t(_at);
    }

private:
    mutable int64_t _at = 0;
};

// The last n bytes of any seeker that is read
template<class S>
requires req::declares<S, io::family::seeker> && req::declares<S, io::family::reader>
string tail(S& s, int64_t n) {
    s.seek(-n, io::seek_from::end);
    return s.read_all_text().value();
}

int main() {
    device d;
    d.seek(300, io::seek_from::begin);
    println("{} {}", *d.tell(), *d.stream_size());
    d.rewind();
    println("{}", *d.tell());

    io::write_file("digits.txt", "0123456789");
    io::file digits = *io::open("digits.txt");
    println("{} {}", tail(digits, 3), *digits.stream_size());
    println("{} {}", req::declares<device, io::family::seeker>,
            req::declares<io::fs_file, io::family::seeker>);
}
```

Output:

```text
300 1000
0
789 10
true false
```

## See also

- [The families of io](README.md)
- [mixin::seeker](../mixin/seeker/README.md): `tell`, `stream_size`, `rewind` over `seek`
- [reader_at](reader_at.md): the other half of a random source; [io::random_source](../random_source/README.md)
- [seek_from](../seek_from.md): where an offset counts from
- [file::seek](../file/seek.md), [buffer::seek](../buffer/seek.md): the members' own seeks
- [req::declares](../../core/req/declares.md)
