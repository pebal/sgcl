[sgcl](../README.md) › [io](README.md)

# sgcl::io::runtime_dir

```cpp
#include <sgcl/io/os.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> runtime_dir() noexcept;
}
```

Returns the directory the platform names for the files of a running program that only its user reads: a Unix
socket, a lock, a pid file. On macOS the user's own temporary directory, `confstr(_CS_DARWIN_USER_TEMP_DIR)` (under
`/var/folders`, readable by the user alone; `TMPDIR` may name another); elsewhere `$XDG_RUNTIME_DIR`, which the
system makes at the login (`/run/user/1000`), and `ENOENT` when it is unset, since the XDG base directory
specification gives no other place. What is in it does not outlive the login or a restart.

In a [simulated run](../sim/README.md), on its thread, the machine's `XDG_RUNTIME_DIR` on every platform, as
on Linux, and `ENOENT` when the machine's environment does not name one: never the per-user directory of the
account that runs the test.

## Parameters

None.

## Return value

The path, or the [error](error/README.md): `ENOENT` with the path `XDG_RUNTIME_DIR` when the variable is unset or
not absolute (Linux, and a simulated run), the error of `confstr` (macOS). The operation is `runtime_dir`.

## Complexity

Constant: one call to the system, or a read of the environment.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    if (auto dir = io::runtime_dir()) {
        println("{}", io::path::join(*dir, "myapp.sock"));
    }
}
```

## See also

- [cache_dir](cache_dir.md), [config_dir](config_dir.md), [data_dir](data_dir.md), [state_dir](state_dir.md), [runtime_dir](runtime_dir.md): the directories of a program
- [documents_dir](documents_dir.md), [downloads_dir](downloads_dir.md), [desktop_dir](desktop_dir.md), [pictures_dir](pictures_dir.md): the user's
- [home_dir](home_dir.md): the home directory
- [mkdir_all](mkdir_all.md): makes the directory and its parents
