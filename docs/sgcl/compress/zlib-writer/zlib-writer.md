[sgcl](../../README.md) › [compress](../README.md) › [zlib](../zlib/README.md) › [writer](README.md)

# sgcl::compress::zlib::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`. Nothing is written to `out` yet.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. The default options: level 6, no dictionary.
3. The options given: the level and a preset dictionary, named by its Adler-32 in the header.
4. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md), a file, a buffer, a socket |
| `o` | the level and a preset dictionary, named by its Adler-32 in the header ([options](../zlib-options.md)) |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made, and an encoder taken: the one the thread keeps when it is of the same level, else
a new one, whose tables are allocated.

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
    io::buffer fast, small;
    compress::zlib::writer a(fast, {.level = compress::level::fastest});
    compress::zlib::writer b(small, {.level = compress::level::smallest});
    string text = string("the same words, the same words again and again. ").repeat(100);
    a.write(text);
    b.write(text);
    if (auto done = a.close(); !done) println("{}", done.error().message());
    if (auto done = b.close(); !done) println("{}", done.error().message());
    println("{} bytes: {} at level 1, {} at level 9", text.size(), fast.size(), small.size());
}
```

Output:

```text
4800 bytes: 111 at level 1, 71 at level 9
```

## See also

- [close](close.md): the end of the stream
- [sgcl::compress::zlib::writer](README.md)
