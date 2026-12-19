[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::store

```cpp
expected<change_result, io::error> store(string_view user, string_view name,
                                         const vector<flag_update>& changes,
                                         uint32_t uid_validity = 0) const;
```

Keeps new flags of messages: the store's own `store`, called through the table, each change the whole set of a
message's flags, all given one new mod-sequence. `uid_validity` (0: any) is the UIDVALIDITY the UIDs are of: a store
whose `store` takes it refuses another with `errc::validity_changed`; one whose `store` takes three parameters changes
whatever mailbox has the name. A store whose result is a plain mod-sequence gives no revisions (0 and 0).

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `changes` | the messages and their [flags](../flag_update.md) |
| `uid_validity` | the UIDVALIDITY the UIDs are of; 0 for any |

## Return value

The mod-sequence given and the mailbox's revision just before and just after the change
([change_result](../change_result.md)), or the error.

## Complexity

One indirect call, then the store's own `store`.

## Exceptions

- What the store's own `store` throws.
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
    b.store("alice", "INBOX", {{1, {net::imap::flag::seen}}});
    println("{}", b.open("alice", "INBOX")->messages[0].flags);
    uint32_t other = b.uid_validity("alice", "INBOX").value() + 1;
    auto refused = b.store("alice", "INBOX", {{1, {}}}, other);
    println("{}", refused.error().code() == net::imap::errc::validity_changed);
}
```

Output:

```text
["\\Seen"]
true
```

## See also

- [memory_backend::store](../memory_backend/store.md)
- [flag_update](../flag_update.md), [change_result](../change_result.md)
- [sgcl::net::imap::backend](README.md)
