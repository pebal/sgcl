[sgcl](../../README.md) › [io](../README.md) › [buffered_writer](README.md)

# sgcl::io::buffered_writer::buffered_writer

```cpp
buffered_writer() noexcept = default;             // (1)
explicit buffered_writer(const io::writer& w);    // (2)
```

Makes a buffered writer handle.

1. An empty handle, which holds no writer: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error`.
2. A writer over the stream `w`: its state is made at once, with a block of `config::io_buffer_size` (8 KB) of
   counted plain memory it owns, empty. `w` is an [io::writer](../writer/README.md), which any stream converts to — a
   [file](../file/README.md), a [buffer](../buffer/README.md), a connection, `io::stdout`, a `tracked_ptr` to a writer of the
   program's — so `io::buffered_writer out(io::stdout);` is written with the stream itself. The constructor is
   explicit: a stream is not taken for a buffered writer where one is expected. An empty `w` is refused at the call,
   before anything is made.

## Parameters

| Parameter | Description |
|---|---|
| `w` | the stream to write through the block |

## Complexity

Constant: (2) makes the state and its block.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `w` is an empty writer (default-constructed, or made of an empty stream
  or a null pointer); nothing is made.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_writer none;
    println("{}", bool(none));

    io::buffered_writer out(io::stdout);
    out.write("through the block\n");
    out.flush();
    println("{}", out.available());
}
```

Output:

```text
false
through the block
8192
```

## See also

- [operator bool](operator_bool.md): checks whether the handle holds a writer
- [io::writer](../writer/README.md): what any stream converts to
- [sgcl::io::buffered_writer](README.md)
