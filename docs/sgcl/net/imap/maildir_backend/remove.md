[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::remove

```cpp
expected<void, io::error> remove(string_view user, string_view name) const;
```

Removes a folder: its directory renamed out of sight first, then deleted with its files as
[io::remove_all](../../../io/remove_all.md) deletes a tree, whatever its depth; the folders under it stay.
INBOX is `errc::cannot`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

Nothing; or the error, `errc::nonexistent` (also for a mailbox name that is not one of a folder), `errc::cannot` for
a user's name that is not one of a directory. What could not be deleted (a file in a directory that may not be
written) stays on the disk under the name the folder was renamed to: the folder is removed from the store all the
same, and the error is the first one the deletion met, its operation `delete` and its path that directory. A
[server](../server/README.md) answers such a DELETE `OK`, the mailbox gone, and gives the error to its `on_error`, the
administrator's, never to the client.

## Complexity

Linear in the folder's files.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::maildir_backend mail("mail");  // a directory of the program's
    mail.add_user("alice", "secret");
    mail.create("alice", "Old", "");
    mail.remove("alice", "Old");
    println("{}", mail.open("alice", "Old").error().code() == net::imap::errc::nonexistent);
}
```

Output:

```text
true
```

## See also

- [create](create.md)
- [maildir_backend](README.md)
