[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::has_authenticate

```cpp
bool has_authenticate() const;
```

Checks whether the store checks passwords itself: whether its class has `bool authenticate(string_view, string_view)`. A
server without a `check_password` asks it at every login; one over a store without it refuses every login. The answer is
a constant of the store's type, made with its table.

## Parameters

None.

## Return value

`true` when the store has it.

## Complexity

Constant: one indirect load.

## Exceptions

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
    println("{}", b.has_authenticate());
}
```

Output:

```text
true
```

## See also

- [authenticate](authenticate.md)
- [sgcl::net::imap::backend](README.md)
