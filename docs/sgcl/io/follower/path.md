[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::follower::path

```cpp
const string& path() const noexcept;
```

Returns the path the follower follows, as it was given to [follow](../follow.md): the string the follower keeps, no
copy. The rotated files are not named.

## Parameters

None.

## Return value

The path, the string the follower keeps, valid while a copy of the follower lives.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "").value();
    io::follower log = io::follow("app.log").value();
    println("{}", log.path());
    log.close();
}
```

Output:

```text
app.log
```

## See also

- [sgcl::io::follower](README.md)
