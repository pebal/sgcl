[sgcl](../README.md) › [io](README.md)

# sgcl::io::user

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct user {
        uint32_t uid = 0;
        uint32_t gid = 0;
        string name;
        string full_name;
        string home;
        string shell;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::user` is an account of the system as its database knows it (the password file, Directory Services on
macOS, NSS on Linux): Go's `user.User`, the C library's `struct passwd` by name. The ids are numbers, as
[file_info](file_info/README.md)'s owner and [chown](chown.md)'s are, where Go keeps them as text; the login shell,
which Go leaves out, is there for a server that starts one.

A [simulated machine](../sim/machine_options.md) has accounts of its own, which io's functions answer in a run on
its thread.

## Member objects

| Field | Description |
|---|---|
| `uid` | the user's id |
| `gid` | the id of the primary group |
| `name` | the login name (Go's `Username`) |
| `full_name` | the full name: the GECOS field up to its first comma (Go's `Name`), empty when the database has none |
| `home` | the home directory |
| `shell` | the login shell |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::user root = io::lookup_user(0).value();
    println("{} {} {}", root.uid, root.gid, root.name);
}
```

Sample output:

```text
0 0 root
```

## See also

- [current_user](current_user.md), [lookup_user](lookup_user.md): an account
- [group_ids](group_ids.md): the groups of a user
- [group](group.md): a group
