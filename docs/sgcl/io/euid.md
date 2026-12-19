[sgcl](../README.md) › [io](README.md)

# sgcl::io::euid

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    uint32_t euid() noexcept;
}
```

Returns the effective user id of the process, the one the system checks permissions against: `geteuid`, Go's `os.Geteuid`. On Windows, which has no such ids, `uint32_t(-1)` (Go's -1).

In a [simulated run](../sim/README.md), on its thread, the id of the machine's first account on every platform, the
account its tasks run as ([machine_options](../sim/machine_options.md)`::users`), never the process's.

## Parameters

None.

## Return value

The id.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::euid() == io::current_user().value().uid);
}
```

Output:

```text
true
```

## See also

- [uid](uid.md), [euid](euid.md), [gid](gid.md), [egid](egid.md)
- [current_user](current_user.md): the account of the process
- [pid](pid.md): the id of the process
