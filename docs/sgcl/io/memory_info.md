[sgcl](../README.md) › [io](README.md)

# sgcl::io::memory_info

```cpp
#include <sgcl/io/system.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct memory_info {
        uint64_t total = 0;
        uint64_t available = 0;

        friend bool operator==(const memory_info&, const memory_info&) noexcept = default;
    };
}
```

`sgcl::io::memory_info` is the memory of the machine in bytes, as [memory](memory.md) reads it: all of it, and what
programs can take without the system swapping — the free memory and what the system gives back at once (on macOS the
inactive and purgeable pages, on Linux `MemAvailable`). Compared field by field.

## Member objects

| Field | Description |
|---|---|
| `total` | the bytes of the machine's memory |
| `available` | the bytes available to programs now |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::memory_info m = {.total = 16ull << 30, .available = 4ull << 30};
    println("{}% available", m.available * 100 / m.total);
}
```

Output:

```text
25% available
```

## See also

- [memory](memory.md): the memory now
