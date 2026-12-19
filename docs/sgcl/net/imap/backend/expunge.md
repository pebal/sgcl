[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::expunge

```cpp
expected<change_result, io::error> expunge(string_view user, string_view name,
                                           const vector<uint32_t>& uids,
                                           uint32_t uid_validity = 0) const;
```

Removes messages: the store's own `expunge`, called through the table, the removal given one mod-sequence.
`uid_validity` (0: any) is the UIDVALIDITY the UIDs are of: a store whose `expunge` takes it leaves a mailbox of
another (deleted and made again since) alone, `errc::validity_changed`, as [has_expunge_check](has_expunge_check.md)
says; one whose `expunge` takes three parameters removes those UIDs from whatever mailbox has the name.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `uids` | the messages |
| `uid_validity` | the UIDVALIDITY the UIDs are of; 0 for any |

## Return value

The mod-sequence of the removal and the mailbox's revision around it ([change_result](../change_result.md)), or
the error.

## Complexity

One indirect call, then the store's own `expunge`.

## Exceptions

- What the store's own `expunge` throws.
- `std::logic_error` when the backend is empty (made of a null pointer), with the message
  `sgcl::net::imap::backend: an operation on an empty value (default-constructed)`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::backend b = mail;
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    mail.append("alice", "INBOX", "Subject: z\r\n\r\nw\r\n");
    b.expunge("alice", "INBOX", {1});
    println("{} left, UID {}", b.open("alice", "INBOX")->messages.size(),
            b.open("alice", "INBOX")->messages[0].uid);
}
```

Output:

```text
1 left, UID 2
```

## See also

- [memory_backend::expunge](../memory_backend/expunge.md)
- [has_expunge_check](has_expunge_check.md)
- [sgcl::net::imap::backend](README.md)
