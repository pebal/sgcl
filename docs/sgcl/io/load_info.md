[sgcl](../README.md) › [io](README.md)

# sgcl::io::load_info

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct load_info {
        double one = 0;
        double five = 0;
        double fifteen = 0;

        friend bool operator==(const load_info&, const load_info&) noexcept = default;
    };
}
```

`sgcl::io::load_info` is the load average of the system, as [load_average](load_average.md) reads it: the processes
running or ready to run, averaged over the last 1, 5 and 15 minutes (on Linux those waiting for the disk too). Compared
field by field.

## Member objects

| Field | Description |
|---|---|
| `one` | over the last minute |
| `five` | over the last 5 minutes |
| `fifteen` | over the last 15 minutes |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::load_info l = {.one = 3.5, .five = 2, .fifteen = 1};
    println("{}", l.one > l.fifteen ? "rising" : "falling");
}
```

Output:

```text
rising
```

## See also

- [load_average](load_average.md)
