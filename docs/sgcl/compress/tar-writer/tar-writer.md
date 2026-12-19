[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::writer::writer

```cpp
writer() noexcept = default;               // (1)
explicit writer(const io::writer& out);    // (2)
writer(const writer& other) noexcept;      // (3), implicitly declared
writer(writer&& other) noexcept;           // (4), implicitly declared
```

Constructs a writer of an archive into `out`. Nothing is written yet. An archive inside gzip or xz is written
through that format's writer: `tar::writer(gzip_writer)`, the gzip writer closed after the tar writer.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. A writer of an archive into `out`.
3. A handle of the same writer as `other`: one archive, its current entry and one error, shared.
4. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the archive goes to |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made.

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
    io::buffer archive;
    compress::tar::writer w(archive);
    w.write_header({.name = "empty/", .type = compress::tar::kind::directory});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{} bytes", archive.size());  // a header and two blocks of zeros, 512 bytes each
}
```

Output:

```text
1536 bytes
```

## See also

- [write_header](write_header.md)
- [sgcl::compress::tar::writer](README.md)
