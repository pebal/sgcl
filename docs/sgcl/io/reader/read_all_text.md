[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::read_all_text, async_read_all_text

```cpp
expected<string, error> read_all_text() const;                       // (1)
async::task<expected<string, error>> async_read_all_text() const;    // (2)
```

Reads the stream to its end and returns its bytes as a [string](../../core/string/README.md), taken as they are:
[io::read_all_text](../read_all_text.md), whose body this is, over this stream; the class's own `read_all_text`
where it declares one itself. Both are `const`, as a call through a pointer is.

1. Reads on the calling thread: the bytes gathered, then one string of their size. Over a class with `async_read`
   alone, or a wrapper of the library over one, (2) runs once and is waited for here
   ([io::read_all_text](../read_all_text.md)).
2. The same for a task, which holds a copy of this value.

## Parameters

None.

## Return value

The text from the position to the end, the empty string for a stream at its end, or the error of a read, as the
stream gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when the reader is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `length_error` when the text passes 4 294 967 295 bytes, the most a string holds; what the stream's `read`
  throws; over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What is thrown while it runs is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_reader in(io::buffer("Subject: hello\n\nThe body,\nto the end.\n"));
    while (auto line = in.read_line()) {
        if (!*line || (*line)->empty()) {
            break;  // the end of the header
        }
        println("header: {}", **line);
    }
    io::reader rest = in;
    print("body:\n{}", *rest.read_all_text());
}
```

Output:

```text
header: Subject: hello
body:
The body,
to the end.
```

## See also

- [io::read_all_text](../read_all_text.md): the same over any reader
- [read_all](read_all.md): the same as bytes
- [sgcl::io::reader](README.md)
