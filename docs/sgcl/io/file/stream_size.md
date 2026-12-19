[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::stream_size, size

```cpp
expected<uint64_t, error> stream_size() const;    // (1)
expected<uint64_t, error> size() const;           // (2)
```

The size of the file in bytes, by `fstat(2)` of the descriptor, the position kept and nothing moved: the same number
under the two names.

1. `stream_size`, the name the families [seeker](../family/seeker.md) and [reader_at](../family/reader_at.md) ask
   for: what an [io::random_source](../random_source/README.md) made of the file answers, and what hides the three
   seeks of [mixin::seeker](../mixin/seeker/stream_size.md).
2. `size`, the file's own name for it.

## Parameters

None.

## Return value

The size, or the [error](../error/README.md): `errc::closed` for a closed file, otherwise the `errno` of
`fstat(2)`.

## Complexity

Constant: one system call.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("size.txt", "0123456789");
    io::file digits = *io::open("size.txt");
    digits.seek(4);
    println("{} {} {}", *digits.stream_size(), *digits.size(), *digits.tell());
    if (auto done = digits.close(); !done) println("{}", done.error().message());
    println("{}", digits.size().error().message());
}
```

Output:

```text
10 10 4
stat size.txt: stream closed
```

## See also

- [stat](stat.md): the size and the rest of what the system knows of a file
- [tell](../mixin/seeker/tell.md): the position
- [sgcl::io::file](README.md)
