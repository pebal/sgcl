[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::copy

```cpp
expected<vector<stored_message>, io::error> copy(string_view user, string_view from,
                                                 const vector<uint32_t>& uids, string_view to,
                                                 uint32_t uid_validity = 0) const;
```

Copies messages into another mailbox, their flags and dates kept: the store's own `copy` where it has one
([has_copy](has_copy.md)); else the value reads each message and appends it, the source's UIDVALIDITY checked against
its [open](open.md). `uid_validity` (0: any) is the UIDVALIDITY of `from` the UIDs are of: a source of another copies
nothing, `errc::validity_changed`; a store whose `copy` takes no `uid_validity` copies whatever mailbox has the name.
A copy made by the value that fails half way takes the copies it made out of the
target again, where the store's expunge checks a UIDVALIDITY ([has_expunge_check](has_expunge_check.md)); UIDs of
no message are passed over.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `from` | the source |
| `uids` | the messages |
| `to` | the target |
| `uid_validity` | the UIDVALIDITY of `from` the UIDs are of; 0 for any |

## Return value

The messages as stored in `to`, each with the target's revision around the copy and its UIDVALIDITY, or the error.

## Complexity

One indirect call, then the store's own `copy`; of a store without one, its `open` of the source, then a `read` and an
`append` per message.

## Exceptions

- What the store's own `copy` throws; of a store without one, what its `open`, `read` or `append` throws, the copies
  made taken out of the target again first where the store's expunge checks a UIDVALIDITY
  ([has_expunge_check](has_expunge_check.md)).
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
    b.create("alice", "Kept", "");
    auto copied = b.copy("alice", "INBOX", {1}, "Kept");
    println("{} {}", copied->size(), b.open("alice", "Kept")->messages.size());
}
```

Output:

```text
1 1
```

## See also

- [memory_backend::copy](../memory_backend/copy.md)
- [has_copy](has_copy.md)
- [sgcl::net::imap::backend](README.md)
