[sgcl](../README.md) › [io](README.md)

# sgcl::io::embedded_fs

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    template<size_t N>
    fs embedded_fs(const embedded_file (&files)[N]) noexcept;             // (1)
    fs embedded_fs(const embedded_file* files, size_t count) noexcept;    // (2)
}
```

Returns the files compiled into the program as a read-only [file system](fs/README.md): one executable of a server with
its pages, its templates and its assets inside it, Go's `embed.FS`. The files are [embedded_file](embedded_file.md)s,
the array the CMake function `sgcl_embed_files` writes into a header (C++26's `#embed` will make it a line of the
program):

```cmake
sgcl_embed_files(server NAME site_files DIRECTORY ${CMAKE_SOURCE_DIR}/public)
```

and then `#include <site_files.h>` and `io::fs site = io::embedded_fs(site_files);`. The directories are those the names
imply. A file is read from the program's image: [open](fs/open.md) reads it without a copy, [read_file](fs/read_file.md)
copies its bytes. A name of the array that is no valid one is left out. It holds nothing of the system: its
[close](fs/close.md) does nothing, and the tree goes on working.

1. The array.
2. A pointer and a count.

## Parameters

| Parameter | Description |
|---|---|
| `files` | the files |
| `count` | how many |

## Return value

The file system.

## Complexity

Linear in the files, with a sort of their names, at the call; a lookup logarithmic after it.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// what sgcl_embed_files writes, in short
const unsigned char index_html[] = "<h1>Built in</h1>";
const io::embedded_file site_files[] = {
    {"index.html", index_html, sizeof index_html - 1},
};

int main() {
    io::fs site = io::embedded_fs(site_files);
    println("{}", site.read_text("index.html").value());
    println("{}", site.write_file("x", "y").error().message());
}
```

Output:

```text
<h1>Built in</h1>
write_file x: Read-only file system
```

## See also

- [fs](fs/README.md): the file system as a value
- [dir_fs](dir_fs.md), [memory_fs](memory_fs.md), [embedded_fs](embedded_fs.md), [overlay](overlay.md)
- [embedded_file](embedded_file.md)
