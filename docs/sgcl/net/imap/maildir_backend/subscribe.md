[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::subscribe

```cpp
expected<void, io::error> subscribe(string_view user, string_view name, bool on) const;
```

Subscribes the user to a name (or unsubscribes, `on` false), in the user's `subscriptions` file, a name a line, as
Courier and Dovecot keep it.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the name |
| `on` | subscribe or unsubscribe |

## Return value

Nothing, or the error: `errc::cannot` for a user's name that is not one of a directory and for a mailbox name that
is not one of a folder (empty, a `/` at an end or two together, a control character, past 1024 bytes, not UTF-8),
the error of writing `subscriptions`.

## Complexity

Linear in the number of subscriptions.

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
    mail.subscribe("alice", "Lists/C++", true);
    auto boxes = mail.mailboxes("alice");
    for (const net::imap::list_entry& e : *boxes) {
        println("{} {}", e.name, e.attributes);
    }
}
```

Output:

```text
INBOX []
Lists/C++ ["\\NonExistent", "\\Subscribed"]
```

## See also

- [mailboxes](mailboxes.md)
- [maildir_backend](README.md)
