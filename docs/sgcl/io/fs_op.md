[sgcl](../README.md) › [io](README.md)

# sgcl::io::fs_op

```cpp
#include <sgcl/io/fs_file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class fs_op : uint8_t {
        stat, read_dir, read, write, create, mkdir, remove, rename_from, rename_to,
        set_info, symlink, read_link, link
    };
}
```

The operation a name of a tree is taken for, as a hook of the program sees it: the hook of
[mapped_fs](mapped_fs.md), and [net::sftp::access](../net/sftp/access.md) for a server's
[authorize](../net/sftp/server_options.md). A hook decides by it what a name may be used for: an area read but not
written, a directory where files are made but none removed.

| Value | Description |
|---|---|
| `stat` | the name looked at: `stat`, `lstat`, `exists`, `resolve`, `space`, a server's `STAT` and `REALPATH` |
| `read_dir` | a directory listed |
| `read` | a file read: `read_file`, `open`, `open_file` for reading |
| `write` | a file written: `write_file`, `open_file` for writing without `create` |
| `create` | a file opened with `create`: `open_file`, a server's `OPEN` that may make it |
| `mkdir` | a directory made |
| `remove` | a file or a directory removed |
| `rename_from` | the name a rename moves |
| `rename_to` | the name a rename moves to (a rename is asked for both) |
| `set_info` | the attributes of a name changed |
| `symlink` | a symbolic link made at the name |
| `read_link` | a link's target read |
| `link` | a second name of a file made (a hard link): both names asked |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs base = io::memory_fs();
    base.write_file("report.txt", "q3").value();
    io::fs read_only = io::mapped_fs(base, [](io::fs_op op, const string&) {
        return op == io::fs_op::read || op == io::fs_op::stat || op == io::fs_op::read_dir
                   ? decision<string>::allow()
                   : decision<string>::deny("read-only");
    });
    println("{}", read_only.read_text("report.txt").value());
    println("{}", read_only.write_file("report.txt", "q4").error().message());
}
```

Output:

```text
q3
write_file read-only: Permission denied
```

## See also

- [mapped_fs](mapped_fs.md)
- [net::sftp::access](../net/sftp/access.md)
