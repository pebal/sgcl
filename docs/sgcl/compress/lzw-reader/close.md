[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [reader](README.md)

# sgcl::compress::lzw::reader::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

Closes `in`, as `io::buffered_reader`'s close does: a reader made over a file it opened is closed with it. Whatever
was not read is dropped with the stream. The reader lets go of its decoder and its buffers at once: every later read
answers `io::errc::closed`, and a [reset](reset.md) gives it a new stream.

1. Blocks the calling thread for the close of `in`.
2. Returns the task of `in`'s close.

## Parameters

None.

## Return value

Nothing, or the error of `in`'s close.

## Complexity

What the close of `in` costs.

## Exceptions

- (1–2) `std::logic_error` when the reader is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `close` of `in` throws.
- (2) Nothing else at the call. What the close of `in` throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer data(compress::lzw::compress(string("hello").as_span(), compress::lzw::order::lsb, 8));
    compress::lzw::reader r(data, compress::lzw::order::lsb, 8);
    println("{}", r.read_all_text().value_or(string()));
    println("{}", r.close().has_value());
}
```

Output:

```text
hello
true
```

## See also

- [sgcl::compress::lzw::reader](README.md)
