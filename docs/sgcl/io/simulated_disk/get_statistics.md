[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::get_statistics

```cpp
statistics get_statistics() const noexcept;
```

Returns the counts of what happened on the disk since it was made, and the files and bytes on it now.

## Parameters

None.

## Return value

The [statistics](../simulated_disk-statistics.md).

## Complexity

Linear in the files.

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
    io::write_file("/a", "12345");
    io::read_text("/a");
    auto s = disk.get_statistics();
    println("{} files, {} bytes, {} writes, {} reads", s.files, s.bytes, s.writes, s.reads);
}
```

Output:

```text
1 files, 5 bytes, 1 writes, 2 reads
```

## See also

- [sgcl::io::simulated_disk](README.md)
