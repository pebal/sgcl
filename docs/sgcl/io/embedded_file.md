[sgcl](../README.md) › [io](README.md)

# sgcl::io::embedded_file

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct embedded_file {
        const char* name;
        const unsigned char* data;
        size_t size;
    };
}
```

`sgcl::io::embedded_file` is a file compiled into the program, an element of the array the CMake function
`sgcl_embed_files` writes for [embedded_fs](embedded_fs.md): its name in the tree (its path under the directory given,
`/` between its parts) and its bytes, which live in the program's image as long as it runs. The generated array's bytes
end with a 0 that the size leaves out.

## Member objects

| Field | Description |
|---|---|
| `name` | the name in the tree: `css/site.css` |
| `data` | the bytes |
| `size` | how many |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    const unsigned char bytes[] = {'h', 'i', 0};
    io::embedded_file f = {"greeting.txt", bytes, 2};
    println("{} {}", f.name, f.size);
}
```

Output:

```text
greeting.txt 2
```

## See also

- [embedded_fs](embedded_fs.md)
