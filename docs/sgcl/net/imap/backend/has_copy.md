[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::has_copy

```cpp
bool has_copy() const;
```

Checks whether the store copies by itself: whether its class has a `copy`, with the `uid_validity` or without. Without
one, [copy](copy.md) reads and appends message by message. The answer is a constant of the store's type, made with its
table.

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
    println("{}", b.has_copy());
}
```

Output:

```text
true
```

## See also

- [copy](copy.md)
- [sgcl::net::imap::backend](README.md)
