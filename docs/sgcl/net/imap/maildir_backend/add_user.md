[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::add_user

```cpp
expected<void, io::error> add_user(string_view user, string_view password = {}) const;
```

Makes the user's Maildir (`<root>/<user>/` with `cur/`, `new/` and `tmp/`) and keeps the password
[authenticate](authenticate.md) checks, in the handle (an empty one: none): copied into a
[crypto::secret_text](../../../crypto/secret_text/README.md), a user already there getting it and the one kept before
zeroed, and never written to the disk. The user and the password are each a [string_view](../../../core/aliases.md),
which every text converts to: a literal, a `string` and any other text pass; the user's name is copied into the handle's
own state.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user's name, a directory: no `/`, no leading `.` |
| `password` | the password; none by default |

## Return value

Nothing; or the error: `errc::cannot` for a name that is no directory, the system's for one that cannot be made.

## Complexity

That of the directories made.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::maildir_backend mail("mail");   // a directory of the program's
    mail.add_user("alice", "secret");
    println("{}", mail.authenticate("alice", "secret"));
    println("{}", mail.add_user("../escape").error().code() == net::imap::errc::cannot);
}
```

Output:

```text
true
true
```

## See also

- [authenticate](authenticate.md)
- [maildir_backend](README.md)
