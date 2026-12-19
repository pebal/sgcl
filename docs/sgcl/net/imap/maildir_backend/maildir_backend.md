[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [maildir_backend](README.md)

# sgcl::net::imap::maildir_backend::maildir_backend

```cpp
explicit maildir_backend(string_view root);                 // (1)
maildir_backend(const maildir_backend& other) = default;    // (2)
maildir_backend(std::nullptr_t) = delete;                   // (3)
```

1. The users' Maildirs under `root`, made when it is missing; nothing else is read until a user's mail is asked
   for. The root is given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a
   piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL. It is read and copied into the handle's
   own state.
2. The same state as `other`, equal to it. A move is the copy.
3. Deleted: `net::imap::maildir_backend(nullptr)` does not compile, nor does `net::imap::maildir_backend(0)`, which
   would otherwise reach the root's view.

## Parameters

| Parameter | Description |
|---|---|
| `root` | the directory of the users' Maildirs |
| `other` | another handle |

## Complexity

- (1) Linear in the length of the root.
- (2) Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::maildir_backend mail("mail");
    mail.add_user("alice", "secret");
    println("{}", mail.path("alice", "INBOX"));
}
```

Output:

```text
mail/alice
```

## See also

- [add_user](add_user.md)
- [maildir_backend](README.md)
