[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::random_source

```cpp
#include <sgcl/io/stream.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class random_source {
    public:
        using families = sgcl::families<family::reader_at, family::seeker>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::random_source` is a source read at positions that knows its size, held as one value: the conjunction of
the two families [reader_at](../family/reader_at.md) and [seeker](../family/seeker.md), made from whatever
declares both and meets their contracts — an [io::file](../file/README.md), a class of the program's with the two
in its line — and kept where an archive is opened from any source: a ZIP, a 7z, a compound file need `read_at`
for their entries and the size for their directory at the end. It is three words, as an [io::reader](../reader/README.md)
is: a `tracked_ptr` of the object that keeps the source, a pointer to the source and a pointer to a table of its
type's operations, made once per type. Go keeps the two apart, `zip.NewReader(r io.ReaderAt, size int64)`; here the
size is the source's own, [stream_size](stream_size.md).

What the value keeps depends on how the source is given, as for a reader: a handle of the library binds its state,
so the handle may go first; a `tracked_ptr` or a `root_ptr` is held (a `tracked_ptr<const T>` binds only a handle or
a class whose primitives are const); a `unique_ptr` from `make_tracked` given as a
temporary is taken over; a temporary of a class of the program's is copied into a managed object of its own. An
lvalue of any other object does not bind, a compile error: a program's source is made with `make_tracked` and
passed as a `tracked_ptr`. A type that lacks one of the two families is refused the same way: an
[io::fs_file](../fs_file/README.md) reads at positions but has no position to seek, a class of the program's with
`read_at` and `stream_size` alone the same, and an [io::buffer](../buffer/README.md) seeks but is read from its
front. A [net::sftp::file](../../net/sftp/file/README.md) binds its state as an `io::file` does: a read at a position
is a request to the server, the size its stat.

[read_at](read_at.md) is the class's own; [async_read_at](read_at.md) the class's own where it has one, else
`read_at` on the [blocking pool](../../async/spawn_blocking.md) ([has_async_read_at](has_async_read_at.md) tells
which); [seek](seek.md) and [stream_size](stream_size.md) the class's own (a file's by `fstat`); [tell](tell.md) and
[rewind](rewind.md) derived over `seek`, compiled once in the library.

## Rules

- Made from a handle of the library (its state bound, never the handle object), a `tracked_ptr` or a `root_ptr`, a
  `unique_ptr` from `make_tracked` given as a temporary, or a temporary (copied into a managed object of its own)
  ([the constructor](random_source.md)). An lvalue of a plain object does not bind, a compile error: a program's
  source is made with `make_tracked` and passed as a `tracked_ptr`.
- A copy is the same source: the three words copied, the source shared; [==](operator_cmp.md) compares the
  sources, not their bytes. A move is a copy. It is not a handle, so no `atomic<io::random_source>` exists: a
  source shared atomically is held in a managed object behind `atomic<tracked_ptr<…>>`.
- An empty value — default-constructed, or made of a null pointer, an empty `unique_ptr` or an empty handle — holds
  no source (`!s`): only [operator bool](operator_bool.md) and [==](operator_cmp.md) may be called on it. Every
  other operation, the observer included, throws `std::logic_error` at the call, an async form before its task is
  made.
- `read_at` from any number of threads or tasks at once, each at a position of its own; one at a time on the
  position `seek` moves.
- The value's destructor zeroes the pointer to the source with a volatile store, so that a dead slot keeps
  nothing alive; the value is not trivially destructible.
- It may be a field, a capture, a coroutine parameter or sent to another thread, because its owner holds the
  object; a cycle through it is collected.
- Errors are values, `expected<T, error>` ([error](../error/README.md)); a read at the end of the source is 0, not
  an error.

## How it works

Every operation is an indirect call through the table, to the class's own method: about 2 ns, noise per buffer. A
binding of a handle copies its `tracked_ptr`, one barrier store, no allocation; a binding of a temporary makes one
managed object, the owner. `async_read_at` of a class without one runs the class's `read_at` on the blocking pool,
the value copied into the job so the source lives while it runs, and the buffer is read into as it lies, its owner
held by the slice.

The test for an empty value is one comparison of the table's word with null, on the word the indirect call loads
anyway, as a [reader](../reader/README.md)'s is; the throw is a call out of line, which a value that holds a source
never makes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](random_source.md) | constructs the value, empty or holding a source |
| `(destructor)` | zeroes the pointer to the object; the source is not closed |
| `operator=` | copies or moves the three words of another value |

#### Reading at positions

| Function | Description |
|---|---|
| [read_at, async_read_at](read_at.md) | reads at a position the call gives, the source's own position untouched |
| [stream_size](stream_size.md) | the size of the source, the position kept |

#### Position

| Function | Description |
|---|---|
| [seek](seek.md) | moves the position |
| [tell](tell.md) | the position |
| [rewind](rewind.md) | back to the first byte |

#### Observers

| Function | Description |
|---|---|
| [has_async_read_at](has_async_read_at.md) | checks whether `async_read_at` is the class's own |
| [operator bool](operator_bool.md) | checks whether the value holds a source |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two values hold the same source |

## Complexity

A copy: three words. A call: one indirect call through the table, to the class's own method.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

// What an archive opener takes: a source read at positions that knows its size
expected<string, io::error> last_bytes(const io::random_source& src, size_t n) {
    auto size = src.stream_size();
    if (!size) {
        return unexpected(size.error());
    }
    vector<byte> tail(n);
    auto got = src.read_at(tail, *size - n);
    if (!got) {
        return unexpected(got.error());
    }
    return string(tail.as_slice(0, *got));
}

// A source of the program's: the two families in its line, read_at, seek and stream_size
struct memory_source {
    using families = sgcl::families<io::family::reader_at, io::family::seeker>;

    string text = "0123456789";
    uint64_t at = 0;

    expected<size_t, io::error> read_at(span<byte> b, uint64_t offset) {
        if (offset >= text.size()) {
            return 0;
        }
        size_t n = std::min<size_t>(b.size(), text.size() - offset);
        slice<const byte> piece(text.as_slice(offset, n));
        for (size_t i : range(piece.size())) {
            b[i] = piece[i];
        }
        return piece.size();
    }
    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) {
        uint64_t base = from == io::seek_from::current ? at : 0;
        if (from == io::seek_from::end) {
            base = text.size();
        }
        at = base + offset;
        return at;
    }
    expected<uint64_t, io::error> stream_size() { return text.size(); }
};

int main() {
    io::file f = io::open("source.bin", rw).value();
    f.write("a file knows its size");
    println("{}", last_bytes(f, 4).value());  // a file is a reader_at and a seeker: its state bound
    if (auto done = f.close(); !done) println("{}", done.error().message());

    tracked_ptr mem = make_tracked<memory_source>();
    println("{} {}", last_bytes(mem, 3).value(), *io::random_source(mem).tell());
    println("{} {}", std::is_constructible_v<io::random_source, io::fs_file>,
            std::is_constructible_v<io::random_source, io::buffer>);
}
```

Output:

```text
size
789 0
false false
```

## See also

- [stream](../stream/README.md): the other conjunction, a stream read, written and closed
- [family::reader_at](../family/reader_at.md), [family::seeker](../family/seeker.md): the two families
- [file::read_at](../file/read_at.md), [file::seek](../file/seek.md), [file::stream_size](../file/stream_size.md):
  a file's own
- [the families of io](../family/README.md)
