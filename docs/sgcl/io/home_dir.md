[sgcl](../README.md) › [io](README.md)

# sgcl::io::home_dir

```cpp
#include <sgcl/io/os.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<string, error> home_dir() noexcept;
}
```

Returns the home directory of the user: the variable `HOME` when it is set and not empty, else the directory the
password database gives the process's user, read once with the reentrant `getpwuid_r` and kept, as
[current_user](current_user.md) keeps it (never `getpwuid`, whose buffer another thread's lookup overwrites). Go's
`os.UserHomeDir`, which reads `HOME` alone. In a [simulated run](../sim/README.md), on its thread, `HOME` is the
machine's, then the home of the machine's [account](../sim/machine_options.md) its tasks run as (which also sets
`HOME` unless the machine's environment names it); an account without a home gives the error, never the home of the
user the process runs as.

## Parameters

None.

## Return value

The path, or an [error](error/README.md) of `std::errc::no_such_file_or_directory` when neither names one; the operation
is `home_dir`.

## Complexity

Linear in the size of the environment, and a lookup in the password database when `HOME` is not set (in a simulated
run, on its thread, a read of the machine's first account instead).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    if (auto home = io::home_dir()) {
        println("{}", *home);
    }
}
```

## See also

- [cache_dir](cache_dir.md), [config_dir](config_dir.md): the directories of a program under the home
- [temp_dir](temp_dir.md): the directory of temporary files
