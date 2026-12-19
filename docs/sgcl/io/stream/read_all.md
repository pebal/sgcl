[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::read_all, async_read_all

```cpp
expected<vector<byte>, error> read_all() const;                       // (1)
async::task<expected<vector<byte>, error>> async_read_all() const;    // (2)
```

Reads the stream to its end and returns its bytes: [io::read_all](../read_all.md) over the reader half, the
class's own `read_all` where it declares one itself.

1. Reads on the calling thread: the bytes gathered in unmanaged memory and copied once into a vector of exactly
   their size. Over a class with `async_read` alone, (2) runs once and is waited for here
   ([io::read_all](../read_all.md)).
2. The same for a task: read into managed blocks that a read on the blocking pool holds, copied once at the end.

## Parameters

None.

## Return value

The bytes from the position to the end, an empty vector for a stream at its end, or the error of a read, as the
class gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) What the class's `read` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("all.bin", rw).value();
    f.write("bytes of a stream");
    f.rewind();
    io::stream s = f;
    auto bytes = s.read_all();
    println("{} bytes", bytes->size());
    f.rewind();
    auto later = s.async_read_all().wait();
    println("{} {}", later->size(), char(later->front()));
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
17 bytes
17 b
```

## See also

- [io::read_all](../read_all.md): the same over any reader, and how the bytes are gathered
- [read_all_text](read_all_text.md): the same as a string
- [sgcl::io::stream](README.md)
