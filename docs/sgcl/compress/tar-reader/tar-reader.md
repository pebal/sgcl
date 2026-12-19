[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::reader::reader

```cpp
reader() noexcept = default;              // (1)
explicit reader(const io::reader& in);    // (2)
reader(const reader& other) noexcept;     // (3), implicitly declared
reader(reader&& other) noexcept;          // (4), implicitly declared
```

Constructs a reader of the archive `in` holds. Nothing is read yet: the first [next](next.md) reads the first
headers. An archive inside gzip, xz or bzip2 is read through that format's reader: `tar::reader(gzip_reader)`.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader of the archive `in` holds.
3. A handle of the same reader as `other`: one archive, one position and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the archive comes from |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made; the input comes with the first [next](next.md).

## Exceptions

- (2) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
  pointer); nothing is made.
- (1, 3–4) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    w.write_header({.name = "a.txt", .size = 1});
    w.write("a");
    if (auto done = w.close(); !done) println("{}", done.error().message());

    io::buffer packed(compress::xz::compress(archive.data()));  // a .tar.xz in memory
    compress::tar::reader r{compress::xz::reader(packed)};  // a temporary, copied
    println("{}", (*r.next())->name);
}
```

Output:

```text
a.txt
```

## See also

- [next](next.md)
- [sgcl::compress::tar::reader](README.md)
