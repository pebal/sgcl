[sgcl](../README.md) › [io](README.md)

# sgcl::io::lookup_group

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<group, error> lookup_group(string_view name) noexcept;    // (1)
    expected<group, error> lookup_group(uint32_t gid) noexcept;        // (2)
}
```

Returns the [group](group.md) of the system's database, Go's `user.LookupGroup` and `user.LookupGroupId`, through
the reentrant calls of the C library.

1. By the group's name (`getgrnam_r`).
2. By the group's id (`getgrgid_r`).

In a [simulated run](../sim/README.md), on its thread, the machine's accounts on every platform
([machine_options](../sim/machine_options.md)`::users` and `groups`), never the system's database: a group
the machine does not have is `errc::unknown_group`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the group's name |
| `gid` | the group's id |

## Return value

The group; or the [error](error/README.md): [errc::unknown_group](errc.md) when the database has no such group, the
name or the number in the error's path; the same for a name with a NUL byte inside, which names no group and is
answered before the database is asked (the C library would look up the name cut at the NUL); the errno of the database's failure otherwise; `std::errc::not_supported`
on Windows. The operation is `lookup_group`.

## Complexity

One query of the database. A group of many members takes a larger buffer, doubled until the entry fits. In a
simulated run, linear in the machine's groups.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file_info info = io::stat("/").value();
    if (auto g = io::lookup_group(info.gid)) {
        println("the group of /: {}", g->name);
    }
    println("{}", io::lookup_group(3999999999u).error().message());
}
```

Sample output:

```text
the group of /: wheel
lookup_group 3999999999: unknown group
```

## See also

- [lookup_user](lookup_user.md), [group_ids](group_ids.md)
- [group](group.md)
