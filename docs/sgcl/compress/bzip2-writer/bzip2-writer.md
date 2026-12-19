[sgcl](../../README.md) › [compress](../README.md) › [bzip2](../bzip2/README.md) › [writer](README.md)

# sgcl::compress::bzip2::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`. Nothing is written yet.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. The default level: 9, blocks of 900 KB.
3. The options given.
4. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md) |
| `o` | the level ([options](../bzip2-options.md)) |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made, with the encoder.

## Exceptions

- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::bzip2::writer w(sink);
    w.write("hello");
    println("{} bytes before the close", sink.size());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{} bytes after it", sink.size());
}
```

Output:

```text
0 bytes before the close
39 bytes after it
```

## See also

- [bzip2::options](../bzip2-options.md)
- [sgcl::compress::bzip2::writer](README.md)
