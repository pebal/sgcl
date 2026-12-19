[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::read

```cpp
expected<string, io::error> read(string_view user, string_view name, uint32_t uid) const;
```

Returns the bytes of a message, read from its file; LF line ends of a file from outside read as CRLF.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `uid` | the message |

## Return value

The message; or the error, `errc::expunged` for no message of the UID, `errc::nonexistent` for no such mailbox (or a
mailbox name that is not one of a folder), `errc::cannot` for a user's name that is not one of a directory, the lock's
error when `sgcl-uidlist.lock` cannot be taken and the folder's list must change; a folder read with no list yet (a new
one) or with one that does not read can also fail for its new UIDVALIDITY: `errc::limit` past 32 bits, `errc::cannot`
for a `sgcl-uidvalidity` that does not read as a number, the error of that file or of its lock
([rules](README.md#rules)). A `sgcl-uidlist` that is there but cannot be read gives the error of that read, never a new
UIDVALIDITY.

## Complexity

Linear in the message's size.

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
    mail.append("alice", "INBOX", "Subject: x\r\n\r\nthe body\r\n");
    print("{}", *mail.read("alice", "INBOX", 1));
    println("{}", mail.read("alice", "INBOX", 2).error().code() == net::imap::errc::expunged);
}
```

Output:

```text
Subject: x

the body
true
```

## See also

- [append](append.md)
- [maildir_backend](README.md)
