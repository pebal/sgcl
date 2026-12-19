[sgcl](../../README.md) › [compress](../README.md) › [snappy](../snappy/README.md) › [writer](README.md)

# sgcl::compress::snappy::writer::writer

```cpp
writer() noexcept = default;               // (1)
explicit writer(const io::writer& out);    // (2)
writer(const writer& other) noexcept;      // (3), implicitly declared
writer(writer&& other) noexcept;           // (4), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`. Nothing is written yet: the first write writes
the stream identifier.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. A writer into `out`: Snappy has no levels and no options.
3. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md) |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made, with the encoder.

## Exceptions

- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a null
  pointer); nothing is made.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::snappy::writer w(sink);
    w.write("hello");
    println("{} bytes before the close", sink.size());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{} bytes after it", sink.size());
}
```

Output:

```text
10 bytes before the close
23 bytes after it
```

## See also

- [sgcl::compress::snappy::writer](README.md)
