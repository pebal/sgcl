[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::follower::rotations

```cpp
uint64_t rotations() const noexcept;
```

Returns the number of files followed after the first: each new file at the path (its device or inode differing) and
each truncation below the offset counts one. A file that comes at a path waited for is the first, not a rotation.

## Parameters

None.

## Return value

The count.

## Complexity

Constant: read under the follower's lock.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "a long first line\n").value();
    io::follower log = io::follow("app.log", {.from_start = true}).value();
    io::buffered_reader in(log);
    println("{}", **in.read_line());
    io::write_file("app.log", "cut\n").value();  // copytruncate: shorter than what was read
    println("{}", **in.read_line());
    println("{}", log.rotations());
    log.close();
}
```

Output:

```text
a long first line
cut
1
```

## See also

- [offset](offset.md)
- [sgcl::io::follower](README.md)
