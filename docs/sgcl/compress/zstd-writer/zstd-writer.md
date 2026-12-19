[sgcl](../../README.md) › [compress](../README.md) › [zstd](../zstd/README.md) › [writer](README.md)

# sgcl::compress::zstd::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`. Nothing is written yet. Options out of range are
not refused here: the first write reports them as `errc::invalid_argument`.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. The default options: level 3, the content checksum, the level's window, no dictionary.
3. The options given.
4. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md) |
| `o` | the level, the checksum, the window, a dictionary ([options](../zstd-options.md)) |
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
    compress::zstd::writer w(sink, {.window_log = 40});
    auto wrote = w.write("hello");
    println("{}", wrote.error().message());
}
```

Output:

```text
write zstd: a window_log of 10..31: invalid argument
```

## See also

- [zstd::options](../zstd-options.md)
- [sgcl::compress::zstd::writer](README.md)
