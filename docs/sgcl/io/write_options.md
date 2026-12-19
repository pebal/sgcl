[sgcl](../README.md) › [io](README.md)

# sgcl::io::write_options

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct write_options {
        permissions mode = permissions(0666);
        bool atomic = false;
    };
}
```

How [write_file](write_file.md) writes a whole file: the permissions of a file it makes, and whether it replaces the
file atomically. An atomic write makes a temporary file next to the path (`.<name>.tmp-<random>`, in the same
directory, so on the same file system; a long name cut at a character so that the temporary's fits the 255 bytes of a
name, and made with `O_EXCL`, never a file, a link or a FIFO somebody put there), writes the bytes into it, syncs it
to the disk (`F_FULLFSYNC` on macOS, whose `fsync` leaves the data in the drive's cache; `fsync` elsewhere), renames
it over the path and syncs the directory the same way, so that the rename itself is on the disk, past the drive's
cache too. A reader of the path, and the path after a crash or a power loss, finds the old file or the new one, whole,
never a part: what a configuration or a saved state needs, Go's `renameio`, Qt's `QSaveFile`. A step that fails
removes the temporary file and leaves the old file as it was. A symbolic link at the path is replaced by the file, its
target left as it is, as `rename` does.

## Member objects

| Field | Description |
|---|---|
| `mode` | the permissions of a file the write makes, before the umask; `0666` by default |
| `atomic` | the file replaced atomically, as above; `false` by default: the file truncated and written in place |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("settings.json", "{\"theme\": \"light\"}");
    io::write_file("settings.json", "{\"theme\": \"dark\"}", {.atomic = true});
    println("{}", *io::read_text("settings.json"));
    io::write_file("token", "secret", {.mode = io::permissions(0600), .atomic = true});
    println("{:o}", unsigned(io::stat("token")->mode & io::permissions::all));
}
```

Output:

```text
{"theme": "dark"}
600
```

## See also

- [write_file](write_file.md): the write
- [rename](rename.md): what the replacement ends with
- [file::sync](file/sync.md): a file of the program's own to the disk
