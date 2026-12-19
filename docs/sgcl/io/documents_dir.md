[sgcl](../README.md) › [io](README.md)

# sgcl::io::documents_dir

```cpp
#include <sgcl/io/os.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> documents_dir() noexcept;
}
```

Returns the user's documents, Qt's `DocumentsLocation`: on macOS the system's name of it (sysdir(3), `~/Documents`); elsewhere its line in `user-dirs.dirs` of the configuration directory (xdg-user-dirs: `XDG_DOCUMENTS_DIR="$HOME/Dokumenty"`), else `~/Documents`. A `user-dirs.dirs` that cannot be read, one whose read waits on the reactor (a FIFO, a device) where the reactor's thread cannot be made among them, counts as none. The directory is named, not made: it may not exist yet.

In a [simulated run](../sim/README.md), on its thread, the home is the machine's, as
[home_dir](home_dir.md) answers it there, on every platform (DESIGN 1585), and the environment the machine's.

## Parameters

None.

## Return value

The path, or the [error](error/README.md) of [home_dir](home_dir.md) when the home is needed and has none; the
operation is `documents_dir`.

## Complexity

Linear in the size of the environment and the length of the path, and of `user-dirs.dirs` on Linux.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    if (auto dir = io::documents_dir()) {
        println("{}", io::path::join(*dir, "report.pdf"));
    }
}
```

## See also

- [cache_dir](cache_dir.md), [config_dir](config_dir.md), [data_dir](data_dir.md), [state_dir](state_dir.md), [runtime_dir](runtime_dir.md): the directories of a program
- [documents_dir](documents_dir.md), [downloads_dir](downloads_dir.md), [desktop_dir](desktop_dir.md), [pictures_dir](pictures_dir.md): the user's
- [home_dir](home_dir.md): the home directory
- [mkdir_all](mkdir_all.md): makes the directory and its parents
