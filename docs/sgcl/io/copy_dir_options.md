[sgcl](../README.md) › [io](README.md)

# sgcl::io::copy_dir_options

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct copy_dir_options {
        bool overwrite = false;
        bool follow_links = false;
    };
}
```

How [copy_dir](copy_dir.md) copies a tree: what it does with a file already at a path of the copy, and with a
symbolic link of the source.

## Member objects

| Field | Description |
|---|---|
| `overwrite` | a file or a link at a path of the copy replaced; `false` by default: the copy stops there with `EEXIST`, nothing replaced. A directory in the way of a file is never replaced |
| `follow_links` | a symbolic link copied as what it points to, a file or a whole directory, one that leads back to a directory being copied `ELOOP`; `false` by default: made again as a link, its target's text as it was, whether it points inside the tree, outside it or nowhere |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("site/css");
    io::write_file("site/index.html", "<h1>v1</h1>");
    io::symlink("index.html", "site/home.html");
    io::copy_dir("site", "copy");
    io::write_file("site/index.html", "<h1>v2</h1>");
    println("{}", io::copy_dir("site", "copy").error().message());
    io::copy_dir("site", "copy", {.overwrite = true});
    println("{}", *io::read_text("copy/index.html"));
    io::copy_dir("site", "plain", {.follow_links = true});
    println("{}", io::lstat("plain/home.html")->is_symlink());
}
```

Output:

```text
copy_dir copy/home.html: File exists
<h1>v2</h1>
false
```

## See also

- [copy_dir](copy_dir.md): the copy
