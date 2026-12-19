[sgcl](../README.md) › [io](README.md)

# sgcl::io::read_all_text, async_read_all_text

```cpp
#include <sgcl/io/functions.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> read_all_text(const reader& r);                // (1)
    async::task<expected<string, error>> async_read_all_text(reader r);    // (2)
}
```

Reads the stream `r` to its end and returns its bytes as a [string](../core/string/README.md), taken as they are: the text
is UTF-8 by convention and nothing is checked or converted.

1. Reads on the calling thread, with the stream's `read`. The bytes are gathered in unmanaged memory, as
   [read_all](read_all.md) gathers them, and copied once into a string of their size: one managed allocation, the
   result, and no vector between. Over a class with `async_read` alone, or one of the library's wrappers over such
   a stream, it runs (2) once and waits for it on the calling thread, as [read_all](read_all.md) does.
2. The same for a task, with the stream's `async_read`: read as [async_read_all](read_all.md) reads, into managed
   blocks, then made a string. The task holds the value for its life, so its owner keeps the stream.

`r` is the value [reader](reader/README.md), to which a stream of the library, a `tracked_ptr`, a temporary, a
callable and `io::stdin` convert at the call; the body is compiled once in the library, and the value's table calls
the class's own `read_all_text` where the class declares one itself. A class that derives
[mixin::reader](mixin/reader/README.md) has the same by name, [r.read_all_text()](mixin/reader/read_all_text.md).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the stream to read |

## Return value

The text of the stream from its position to its end, the empty string for a stream at its end, or the error of a
read of `r`, as it gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–2) `std::logic_error` when `r` is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1) `length_error` when the text passes 4 294 967 295 bytes, the most a string holds; what the read of `r` throws;
  over a class with `async_read` alone, what its task throws, rethrown by the wait.
- (2) What is thrown while it runs, a read's exception or the string's `length_error`, is the task's: its
  `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer greeting("hello, text");
    auto text = io::read_all_text(greeting);
    println("{} ({} characters)", *text, text->size());
    println("'{}'", *io::read_all_text(greeting));  // at its end: the empty string

    auto later = io::async_read_all_text(io::buffer("from a task")).wait();
    println("{}", *later);
}
```

Output:

```text
hello, text (11 characters)
''
from a task
```

## See also

- [read_all](read_all.md): the same as bytes
- [reader::read_all_text](reader/read_all_text.md): the same as a member of the value;
  [mixin::reader::read_all_text](mixin/reader/read_all_text.md): by name on a class
- [read_text](read_text.md): a whole file by its path
- [string](../core/string/README.md)
