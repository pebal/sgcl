[sgcl](../README.md) › [io](README.md)

# sgcl::io::set_limit

```cpp
#include <sgcl/io/limits.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> set_limit(resource r, uint64_t soft) noexcept;                  // (1)
    expected<void, error> set_limit(resource r, const resource_limit& limit) noexcept;    // (2)
}
```

Sets the limits of a [resource](resource.md) of the process: `setrlimit`, Go's `syscall.Setrlimit`, Python's
`resource.setrlimit`.

1. Sets the soft limit and keeps the hard one as it is: the common case, `io::set_limit(io::resource::core_file, 0)`.
2. Sets both. A hard limit lowered cannot be raised again by a process without the privilege.

- (1–2) The limit of open files set here is the program's choice from then on, Go's way: the runtime does not raise
  it at its start (see [get_limit](get_limit.md)), and a child started by [command](command/README.md) inherits it
  rather than the limit the program had before the raise.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the resource |
| `soft` | the new soft limit, `resource_limit::unlimited` for none |
| `limit` | the new soft and hard limits |

## Return value

Nothing, or the [error](error/README.md) of the call: `std::errc::invalid_argument` for a soft limit above the hard
one or a value outside the enumeration, `EPERM` for a hard limit raised without the privilege
(`is_permission()`), `std::errc::not_supported` on Windows. The operation is `setrlimit`. On macOS a soft limit of
open files above `kern.maxfilesperproc` is refused.

## Complexity

Constant: one call to the system, two for (1).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::set_limit(io::resource::core_file, 0);  // no core dumps from this process
    println("{}", io::get_limit(io::resource::core_file)->soft);
    if (auto r = io::set_limit(io::resource::open_files, {.soft = 100, .hard = 50}); !r) {
        println("{}", r.error().message());
    }
}
```

Output:

```text
0
setrlimit: Invalid argument
```

## See also

- [get_limit](get_limit.md): the limits now, and the raise of the limit of open files
- [resource](resource.md), [resource_limit](resource_limit.md)
