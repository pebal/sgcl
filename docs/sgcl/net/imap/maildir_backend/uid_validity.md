[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::uid_validity

```cpp
expected<uint32_t, io::error> uid_validity(string_view user, string_view name) const;
```

Returns a folder's UIDVALIDITY, the folder read when its files changed.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |

## Return value

UIDVALIDITY; or the error, `errc::nonexistent` (also for a mailbox name that is not one of a folder), `errc::cannot` for
a user's name that is not one of a directory, the lock's error when `sgcl-uidlist.lock` cannot be taken and the folder's
list must change; a folder read with no list yet (a new one) or with one that does not read can also fail for its new
UIDVALIDITY: `errc::limit` past 32 bits, `errc::cannot` for a `sgcl-uidvalidity` that does not read as a number, the
error of that file or of its lock ([rules](README.md#rules)). A `sgcl-uidlist` that is there but cannot be read gives
the error of that read, never a new UIDVALIDITY.

## Complexity

Constant when the folder did not change.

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
    println("{}", *mail.uid_validity("alice", "INBOX") ==
                      mail.open("alice", "INBOX")->uid_validity);
}
```

Output:

```text
true
```

## See also

- [open](open.md)
- [maildir_backend](README.md)
