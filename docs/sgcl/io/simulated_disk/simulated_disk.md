[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::simulated_disk

```cpp
simulated_disk();                                  // (1)
explicit simulated_disk(const options& o);         // (2)
simulated_disk(const simulated_disk&) = delete;    // (3)
```

1. Makes a disk with `/` and `/tmp`, seed 1, 1 GiB, no faults, not yet installed.
2. The same with the [options](../simulated_disk-options.md).
3. Not copied, not moved: the disk belongs to its scope.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the seed, the capacity, the sector, the latencies, the fault rates and the crash model |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk({.seed = 7, .capacity = 1 << 20});
    disk.install();
    println("{}", io::disk_usage("/")->total);
}
```

Output:

```text
1048576
```

## See also

- [sgcl::io::simulated_disk](README.md)
