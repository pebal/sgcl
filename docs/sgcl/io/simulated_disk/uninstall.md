[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::uninstall

```cpp
void uninstall() noexcept;
```

Gives io's paths back to the system's file system. The disk's files opened meanwhile stay the disk's. A disk
not installed: nothing.

## Parameters

None.

## Return value

None.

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
    io::simulated_disk disk;
    disk.install();
    disk.uninstall();
    println("{}", disk.installed());
}
```

Output:

```text
false
```

## See also

- [sgcl::io::simulated_disk](README.md)
