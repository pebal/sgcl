[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::follower::offset

```cpp
uint64_t offset() const noexcept;
```

Returns the offset read to in the file followed now: its size at [follow](../follow.md) unless `from_start`, moved by
every read, 0 again after a rotation or a truncation.

## Parameters

None.

## Return value

The offset, in bytes.

## Complexity

Constant: read under the follower's lock.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "12345").value();
    io::follower log = io::follow("app.log", {.from_start = true}).value();
    vector<byte> block(3);
    log.read(block).value();
    println("{}", log.offset());
    log.close();
}
```

Output:

```text
3
```

## See also

- [rotations](rotations.md)
- [sgcl::io::follower](README.md)
