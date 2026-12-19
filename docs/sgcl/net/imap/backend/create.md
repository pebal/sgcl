[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::create

```cpp
expected<void, io::error> create(string_view user, const string& name,
                                 const string& special_use) const;
```

Makes a mailbox: the store's own `create(user, name, special_use)`, called through the table. A name that is a mailbox
already is `errc::already_exists`; one the store refuses, `errc::cannot`.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user |
| `name` | the new mailbox, `/` the delimiter |
| `special_use` | its special use ([special_use](../README.md)), `""` none |

## Return value

Nothing, or the error.

## Complexity

One indirect call, then the store's own `create`.

## Exceptions

- What the store's own `create` throws.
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
    auto made = b.create("alice", "Archive/2026", "");
    auto again = b.create("alice", "Archive/2026", "");
    println("{} {}", bool(made), again.error().code() == net::imap::errc::already_exists);
}
```

Output:

```text
true true
```

## See also

- [memory_backend::create](../memory_backend/create.md)
- [remove](remove.md), [rename](rename.md)
- [sgcl::net::imap::backend](README.md)
