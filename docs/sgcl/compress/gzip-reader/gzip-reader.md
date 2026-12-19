[sgcl](../../README.md) › [compress](../README.md) › [gzip](../gzip/README.md) › [reader](README.md)

# sgcl::compress::gzip::reader::reader

```cpp
reader() noexcept = default;                            // (1)
explicit reader(const io::reader& in);                  // (2)
reader(const io::reader& in, gzip::single_member_t);    // (3)
reader(const reader& other) noexcept;                   // (4), implicitly declared
reader(reader&& other) noexcept;                        // (5), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader of every member of the stream, one after another.
3. A reader of the first member alone: it stops after the member's trailer.
4. A handle of the same reader as `other`: one position, one decoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `single_member_t` | the tag, `gzip::single_member` |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder (about 14 KB of plain memory) and a window of 1 KB; the input
comes with the first read.

## Exceptions

- (2–3) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto two = compress::gzip::compress("first part\n");
    auto second = compress::gzip::compress("second part\n");
    two.insert(two.end(), second.begin(), second.end());  // as `cat a.gz b.gz`

    compress::gzip::reader all{io::buffer(two)};
    print("{}", all.read_all_text().value_or(string()));
    compress::gzip::reader first{io::buffer(two), compress::gzip::single_member};
    print("{}", first.read_all_text().value_or(string()));
}
```

Output:

```text
first part
second part
first part
```

## See also

- [read](read.md)
- [sgcl::compress::gzip::reader](README.md)
