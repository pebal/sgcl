[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::has_revision

```cpp
bool has_revision() const;
```

Checks whether the store gives revisions: whether its class has `uint64_t revision(string_view, string_view)`. A server
asks it to find the changes made around it, on NOOP and while a session idles. The answer is a constant of the store's
type, made with its table.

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
    println("{}", b.has_revision());
}
```

Output:

```text
true
```

## See also

- [revision](revision.md)
- [sgcl::net::imap::backend](README.md)
