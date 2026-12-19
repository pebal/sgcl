[sgcl](../README.md) › [io](README.md)

# sgcl::io::resource_limit

```cpp
#include <sgcl/io/limits.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct resource_limit {
        static constexpr uint64_t unlimited = UINT64_MAX;

        uint64_t soft = unlimited;
        uint64_t hard = unlimited;

        friend bool operator==(const resource_limit&, const resource_limit&) = default;
    };
}
```

`sgcl::io::resource_limit` is the two limits of a [resource](resource.md), the system's `struct rlimit`, Go's
`syscall.Rlimit`: the soft limit, which the system enforces, and the hard limit, the ceiling the soft one may be
raised to by the process itself; only a privileged process raises the hard one. `unlimited` stands for the
system's `RLIM_INFINITY`, whatever its value on the platform. Compared field by field.

## Member objects

| Field | Description |
|---|---|
| `soft` | the limit the system enforces; `unlimited` by default |
| `hard` | the ceiling of the soft limit; `unlimited` by default |
| `unlimited` | `UINT64_MAX`: no limit |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::resource_limit none;
    io::resource_limit small = {.soft = 64, .hard = 1024};
    println("{} {}", none.soft == io::resource_limit::unlimited, none == small);
}
```

Output:

```text
true false
```

## See also

- [get_limit](get_limit.md), [set_limit](set_limit.md): the limits of a resource
- [resource](resource.md): the resources
