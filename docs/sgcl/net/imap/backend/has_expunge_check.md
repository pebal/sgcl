[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::has_expunge_check

```cpp
bool has_expunge_check() const;
```

Checks whether the store checks a UIDVALIDITY when it expunges: whether its class's `expunge` takes the `uid_validity`
and refuses another. A copy made by the value takes its copies out of the target again after a failure only then, and
a POP3 session keeps an INBOX made again since. The answer is a constant of the store's type, made with its table.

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
    println("{}", b.has_expunge_check());
}
```

Output:

```text
true
```

## See also

- [expunge](expunge.md)
- [copy](copy.md)
- [sgcl::net::imap::backend](README.md)
