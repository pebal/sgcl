[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::install

```cpp
void install() noexcept;
```

Makes the disk where io's files and paths go from now on: every path the program opens, stats, makes or
removes, and every file opened on them. The files opened before stay what they were.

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
    io::write_file("/only-here", "x");
    println("{}", io::exists("/only-here"));
    disk.uninstall();
    println("{}", io::exists("/only-here"));
}
```

Output:

```text
true
false
```

## See also

- [sgcl::io::simulated_disk](README.md)
