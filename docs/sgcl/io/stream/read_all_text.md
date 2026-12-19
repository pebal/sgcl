[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::read_all_text, async_read_all_text

```cpp
expected<string, error> read_all_text() const;                       // (1)
async::task<expected<string, error>> async_read_all_text() const;    // (2)
```

Reads the stream to its end and returns its bytes as a [string](../../core/string/README.md), taken as they are:
[io::read_all_text](../read_all_text.md) over the reader half, the class's own `read_all_text` where it declares
one itself.

1. Reads on the calling thread: the bytes gathered, then one string of their size. Over a class with `async_read`
   alone, (2) runs once and is waited for here ([io::read_all_text](../read_all_text.md)).
2. The same for a task.

## Parameters

None.

## Return value

The text from the position to the end, the empty string for a stream at its end, or the error of a read, as the
class gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) `length_error` when the text passes 4 294 967 295 bytes, the most a string holds; what the class's `read`
  throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What is thrown while it runs is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("text.bin", rw).value();
    f.write("hello, stream");
    f.rewind();
    io::stream s = f;
    println("{}", s.read_all_text().value());
    println("'{}'", s.read_all_text().value());  // at the end: nothing more
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
hello, stream
''
```

## See also

- [io::read_all_text](../read_all_text.md): the same over any reader
- [read_all](read_all.md): the same as bytes
- [sgcl::io::stream](README.md)
