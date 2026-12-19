[sgcl](../README.md) › [io](README.md)

# sgcl::io::reveal

```cpp
#include <sgcl/io/desktop.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> reveal(string_view path) noexcept;
}
```

Shows a file or a directory in the file manager, selected: Finder on macOS (`open -R`), "Show in Finder" of an
application, "Show in folder" of a browser's download. On Linux the directory that holds it is opened with `xdg-open`:
the freedesktop.org interface that selects a file in it (`org.freedesktop.FileManager1`) is reached over D-Bus, which io
has no client of. A relative path that starts with `-` is given to the command as `./-...`, never as an option of it.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file or the directory |

## Return value

Nothing, or the [error](error/README.md), its operation `reveal`: the `errno` of `lstat` for a path that is not there,
[errc::exit_status](errc.md) when the desktop's command refuses it.

## Complexity

One child process, the desktop's command, waited for.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("export.csv", "a,b\n1,2\n");
    if (auto r = io::reveal("export.csv"); !r) {
        println("{}", r.error().message());
    }
    println("{}", io::reveal("missing.csv").error().is_not_found());
}
```

## See also

- [launch](launch.md): a file opened with its application
- [move_to_trash](move_to_trash.md)
