[sgcl](../README.md) › [io](README.md)

# sgcl::io::group_ids

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<vector<uint32_t>, error> group_ids(const user& u) noexcept;    // (1)
    expected<vector<uint32_t>, error> group_ids() noexcept;                 // (2)
}
```

Returns the ids of groups, each once.

1. The groups a [user](user.md) is a member of, the primary group (`u.gid`) first: `getgrouplist`, Go's
   `User.GroupIds`. A user the database does not know has its primary group alone, and so has a `name` with a NUL
   byte inside, before the database is asked: it names no account, and the system would take the name cut at the
   NUL.
2. The groups of the process: its effective group ([egid](egid.md)) first, then its supplementary groups
   (`getgroups`, Go's `os.Getgroups`).

In a [simulated run](../sim/README.md), on its thread, a machine's account has no supplementary groups:
(1) is `u.gid` alone and (2) the group of the machine's first account, on every platform.

## Parameters

| Parameter | Description |
|---|---|
| `u` | the user, by its `name` and `gid` |

## Return value

The ids; or the [error](error/README.md) of the call (`std::errc::value_too_large` for a user in more than 65536
groups); `std::errc::not_supported` on Windows. The operation is `group_ids`.

## Complexity

One query of the database (1), one call to the system (2); linear in the number of groups for the repeats. Constant
in a simulated run.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::user me = io::current_user().value();
    vector<uint32_t> ids = io::group_ids(me).value();
    println("{}", ids.front() == me.gid);
    for (uint32_t id : ids) {
        if (auto g = io::lookup_group(id)) {
            print("{} ", g->name);
        }
    }
    println();
}
```

## See also

- [lookup_group](lookup_group.md): the group of an id
- [gid](gid.md), [egid](egid.md)
- [user](user.md)
