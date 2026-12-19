[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::read_all, async_read_all

```cpp
expected<vector<byte>, error> read_all() const;                       // (1)
async::task<expected<vector<byte>, error>> async_read_all() const;    // (2)
```

Reads the stream to its end and returns its bytes: [io::read_all](../read_all.md), whose body this is, over this
stream; the class's own `read_all` where it declares one itself (a [net::connection](../../net/connection/README.md)
serves its line buffer first). Both are `const`, as a call through a pointer is.

1. Reads on the calling thread: the bytes gathered in unmanaged memory, grown by doubling from
   `config::io_buffer_size` (8 KB), and copied once into a vector of exactly their size. Over a class with
   `async_read` alone, or a wrapper of the library over one, (2) runs once and is waited for here
   ([io::read_all](../read_all.md)).
2. The same for a task: read into managed blocks that a read on the blocking pool holds, copied once at the end;
   the task holds a copy of this value.

## Parameters

None.

## Return value

The bytes from the position to the end, an empty vector for a stream at its end, or the error of a read, as the
stream gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when the reader is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the stream's `read` throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What a read throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::reader any = io::buffer("bytes through a value");
    auto bytes = any.read_all();
    println("{} bytes", bytes->size());

    io::reader two = io::buffer("ab");
    auto later = two.async_read_all().wait();
    println("{} {}", later->size(), char(later->front()));
}
```

Output:

```text
21 bytes
2 a
```

## See also

- [io::read_all](../read_all.md): the same over any reader, and how the bytes are gathered
- [read_all_text](read_all_text.md): the same as a string
- [sgcl::io::reader](README.md)
