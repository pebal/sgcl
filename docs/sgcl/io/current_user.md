[sgcl](../README.md) › [io](README.md)

# sgcl::io::current_user

```cpp
#include <sgcl/io/user.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<user, error> current_user() noexcept;
}
```

Returns the [user](user.md) the process runs as, by its real id ([uid](uid.md)): Go's `user.Current`. When the
database has no entry of the id (a container started with an arbitrary one), the user is made as Go makes it: the
ids of the process, the name from `$USER` and the home from `$HOME`, the rest empty.

In a [simulated run](../sim/README.md), on its thread, the machine's first account on every platform, the
one its tasks run as ([machine_options](../sim/machine_options.md)`::users`; by default `sim`, 1000:1000,
`/home/sim`), never the user the process runs as.

## Parameters

None.

## Return value

The user; or the [error](error/README.md): [errc::unknown_user](errc.md) when the database has no entry and `$USER`
or `$HOME` is unset, the id in the error's path (operation `current_user`); a failure of the database as
[lookup_user](lookup_user.md) gives it; `std::errc::not_supported` on Windows.

## Complexity

One query of the database at the first call of it or of [lookup_user](lookup_user.md), which keep the entry for the
process; constant after it. Constant in a simulated run.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::user me = io::current_user().value();
    println("{} {}", me.uid == io::uid(), me.home.empty());
}
```

Output:

```text
true false
```

## See also

- [lookup_user](lookup_user.md): an account by name or id
- [uid](uid.md), [home_dir](home_dir.md)
- [user](user.md)
