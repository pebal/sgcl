[sgcl](../README.md) › [io](README.md)

# sgcl::io::group

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct group {
        uint32_t gid = 0;
        string name;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::group` is a group of the system as its database knows it: Go's `user.Group`, the C library's
`struct group` without its list of members, which leaves out every user whose primary group it is, as Go leaves it
out; the groups of a user are [group_ids](group_ids.md).

A [simulated machine](../sim/machine_options.md) has groups of its own, which io's functions answer in a run on
its thread.

## Member objects

| Field | Description |
|---|---|
| `gid` | the group's id |
| `name` | the group's name |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::group g = io::lookup_group(0).value();
    println("{} {}", g.gid, g.name);
}
```

Sample output:

```text
0 wheel
```

## See also

- [lookup_group](lookup_group.md): a group by name or id
- [user](user.md): an account
