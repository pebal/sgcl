[sgcl](../README.md) › [io](README.md)

# sgcl::io::data_dir

```cpp
#include <sgcl/io/os.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> data_dir() noexcept;
}
```

Returns the directory the platform names for the data a program keeps for its user, what Qt calls `AppDataLocation` and Python's platformdirs `user_data_dir`: `~/Library/Application Support` on macOS (the system's name of it, through sysdir(3)), the same as [config_dir](config_dir.md) there; elsewhere `$XDG_DATA_HOME` when it holds an absolute path (the XDG base directory specification ignores a relative one), else `~/.local/share`. The directory is named, not made: it may not exist yet.

In a [simulated run](../sim/README.md), on its thread, the home is the machine's, as
[home_dir](home_dir.md) answers it there, on every platform (DESIGN 1585), and the environment the machine's.

## Parameters

None.

## Return value

The path, or the [error](error/README.md) of [home_dir](home_dir.md) when the home is needed and has none; the
operation is `data_dir`.

## Complexity

Linear in the size of the environment and the length of the path.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    if (auto dir = io::data_dir()) {
        println("{}", io::path::join(*dir, "myapp"));
    }
}
```

## See also

- [cache_dir](cache_dir.md), [config_dir](config_dir.md), [data_dir](data_dir.md), [state_dir](state_dir.md), [runtime_dir](runtime_dir.md): the directories of a program
- [documents_dir](documents_dir.md), [downloads_dir](downloads_dir.md), [desktop_dir](desktop_dir.md), [pictures_dir](pictures_dir.md): the user's
- [home_dir](home_dir.md): the home directory
- [mkdir_all](mkdir_all.md): makes the directory and its parents
