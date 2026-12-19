[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::subscribe

```cpp
expected<void, io::error> subscribe(string_view user, const string& name, bool on) const;
```

Makes a subscription to a mailbox, or removes it: the store's own `subscribe(user, name, on)`, called through the
table. [mailboxes](mailboxes.md) lists a subscribed mailbox with `\Subscribed`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the mailbox |
| `on` | `true` to subscribe, `false` to unsubscribe |

## Return value

Nothing, or the error.

## Complexity

One indirect call, then the store's own `subscribe`.

## Exceptions

- What the store's own `subscribe` throws.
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
    b.subscribe("alice", "INBOX", true);
    println("{}", b.mailboxes("alice").value()[0].attributes);
}
```

Output:

```text
["\\Subscribed"]
```

## See also

- [memory_backend::subscribe](../memory_backend/subscribe.md)
- [mailboxes](mailboxes.md)
- [sgcl::net::imap::backend](README.md)
