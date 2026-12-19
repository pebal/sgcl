[sgcl](../README.md) › [io](README.md)

# sgcl::io::info_change

```cpp
#include <sgcl/io/fs_file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct info_change {
        optional<uint64_t> size;
        optional<permissions> mode;
        optional<uint32_t> uid;
        optional<uint32_t> gid;
        optional<file_time> accessed;
        optional<file_time> modified;
    };
}
```

What [fs::set_info](fs/set_info.md) and [fs_file::set_info](fs_file/set_info.md) change: only the fields given, the
others left as they are — SFTP's `SETSTAT` attributes, POSIX's `truncate`, `chmod`, `chown` and `utimensat` in one
call. A plain struct, filled by designated initializers in the order of its fields: `{.size = 0}`,
`{.mode = io::permissions(0644), .modified = t}`.

## Member objects

| Member | Description |
|---|---|
| `size` | the file truncated or extended with zeros to this size |
| `mode` | the [permissions](permissions.md) |
| `uid` | the owner; with `gid` given too, both in one change |
| `gid` | the group |
| `accessed` | the time of the last access |
| `modified` | the time of the last modification |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "abcdef").value();
    io::file_time noon = io::file_time(std::chrono::hours(24 * 20000 + 12));
    tree.set_info("a.txt", {.size = 2, .modified = noon}).value();
    io::file_info info = tree.stat("a.txt").value();
    println("{} {}", info.size, info.modified == noon);
}
```

Output:

```text
2 true
```

## See also

- [fs::set_info](fs/set_info.md), [fs_file::set_info](fs_file/set_info.md)
- [file_info](file_info/README.md): what is read back
