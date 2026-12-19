[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::installed

```cpp
bool installed() const noexcept;
```

Checks whether this disk is the one installed.

## Parameters

None.

## Return value

`true` while installed.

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
    println("{}", disk.installed());
    disk.install();
    println("{}", disk.installed());
}
```

Output:

```text
false
true
```

## See also

- [sgcl::io::simulated_disk](README.md)
