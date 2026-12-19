[sgcl](../README.md) › [io](README.md)

# sgcl::io::lookup_user

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<user, error> lookup_user(string_view name) noexcept;    // (1)
    expected<user, error> lookup_user(uint32_t uid) noexcept;        // (2)
}
```

Returns the [user](user.md) of the system's database, Go's `user.Lookup` and `user.LookupId`, through the reentrant
calls of the C library, so any thread may look up at any time.

1. By the login name (`getpwnam_r`).
2. By the user's id (`getpwuid_r`): the owner of a file is `io::lookup_user(info.uid)`.

The user the process runs as is looked up once, at the first lookup of any user, and kept for the process, as Go's
`os/user` keeps `user.Current` and answers `Lookup` and `LookupId` of that user from it: a change of that account in
the database later is not seen. Every other user is looked up at each call.

In a [simulated run](../sim/README.md), on its thread, the machine's accounts on every platform
([machine_options](../sim/machine_options.md)`::users` and `groups`), never the system's database: an account
the machine does not have is `errc::unknown_user`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the login name |
| `uid` | the user's id |

## Return value

The user; or the [error](error/README.md): [errc::unknown_user](errc.md) when the database has no such account, the
name or the number in the error's path; the same for a name with a NUL byte inside, which names no account and is
answered before the database is asked (the C library would look up the name cut at the NUL); the errno of the database's failure otherwise; `std::errc::not_supported`
on Windows. The operation is `lookup_user`.

## Complexity

One query of the database: a read of the password file, a call to Directory Services or to NSS; for the process's own
user a comparison, after the first lookup. In a simulated run, linear in the machine's accounts.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file_info info = io::stat("/").value();
    if (auto owner = io::lookup_user(info.uid)) {
        println("/ belongs to {}", owner->name);
    }
    println("{}", io::lookup_user("no-such-account").error().message());
}
```

Sample output:

```text
/ belongs to root
lookup_user no-such-account: unknown user
```

## See also

- [current_user](current_user.md): the user of the process
- [lookup_group](lookup_group.md), [group_ids](group_ids.md)
- [user](user.md)
