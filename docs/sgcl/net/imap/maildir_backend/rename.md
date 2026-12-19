[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::rename

```cpp
expected<void, io::error> rename(string_view user, string_view from, string_view to) const;
```

Renames a folder and those under it by renaming their directories, each with a new UIDVALIDITY. INBOX's messages are
moved into a new folder of the name, INBOX staying, empty (RFC 9051 §6.3.6).

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `from` | the mailbox |
| `to` | its new name |

## Return value

Nothing; or the error: `errc::nonexistent` (also for a mailbox name that is not one of a folder), `errc::already_exists`
(also for a file of the new directory's name), `errc::cannot` (also for a user's name that is not one of a directory,
and for a folder under it whose new directory name would pass 255 bytes: nothing moved); and for each folder renamed,
the lock's error when `sgcl-uidlist.lock` cannot be taken, the error of reading or writing its list, the error of the
move, and those of its new UIDVALIDITY, taken and written into its list before it moves: `errc::limit` past 32 bits,
`errc::cannot` for a `sgcl-uidvalidity` that does not read as a number, the error of that file or of its lock
([rules](README.md#rules)). That folder then stays where it was, with the UIDVALIDITY it had (the new one when the move
failed and writing the old one back failed too), and the folders moved before it stay moved (INBOX's: nothing made,
nothing moved).

## Complexity

Linear in the entries of the user's directory.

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
    mail.append("alice", "INBOX", "Subject: old\r\n\r\nx\r\n");
    mail.rename("alice", "INBOX", "Saved");
    println("{} {}", mail.open("alice", "INBOX")->messages.size(),
            mail.open("alice", "Saved")->messages.size());
}
```

Output:

```text
0 1
```

## See also

- [create](create.md)
- [maildir_backend](README.md)
