[sgcl](../README.md) › [io](README.md)

# sgcl::io::text_files_options

```cpp
#include <sgcl/io/text_files.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct text_files_options {
        size_t max_files = 4096;
        uint64_t max_bytes = uint64_t(64) << 20;
    };
}
```

How much [read_text_files](read_text_files.md) and [watch_text_files](watch_text_files.md) may read: a tree from
outside the program — a directory a user may fill — is bounded by its files and their bytes together. A reading past
either is the error [errc::limit_exceeded](errc.md), its path the name of the file past the limit.

## Member objects

| Field | Description |
|---|---|
| `max_files` | the most files the pattern matches; 4096 by default |
| `max_bytes` | the most bytes of them together; 64 MiB by default |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "12345");
    tree.write_file("b.txt", "12345");
    auto r = io::read_text_files(tree, "*.txt", {.max_bytes = 8});
    println("{}", r.error().path());
    return 0;
}
```

Output:

```text
b.txt
```

## See also

- [read_text_files](read_text_files.md)
- [sgcl::io](README.md)
