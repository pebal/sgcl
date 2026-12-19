[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md) › [writer](README.md)

# sgcl::compress::lz4::writer::writer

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
2. The default options: level 1, blocks of 4 MB, independent, the content checksum.
3. The options given.
4. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md) |
| `o` | the level, the block size and kind, the checksums, a dictionary ([options](../lz4-options.md)) |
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
    compress::lz4::writer w(sink, {.block_size = compress::lz4::block_size(9)});
    auto wrote = w.write("hello");
    println("{}", wrote.error().message());
}
```

Output:

```text
write lz4: a block size of kb64, kb256, mb1 or mb4: invalid argument
```

## See also

- [lz4::options](../lz4-options.md)
- [sgcl::compress::lz4::writer](README.md)
