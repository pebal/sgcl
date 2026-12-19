[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::operator== (sgcl::net::imap::backend)

```cpp
friend bool operator==(const backend& a, const backend& b) noexcept;
```

Checks whether `a` and `b` hold the same store: the same object. Two backends made of one `tracked_ptr` are equal, and
a copy of a backend equals it. Two made of one store of the library ([memory_backend](../memory_backend/README.md),
[maildir_backend](../maildir_backend/README.md)), or of the store and a copy of it, bind its one state and are equal.
Two made of temporaries of the program's are not: each is copied into an object of its own; nor are two
default-constructed backends, each with a memory_backend of its own. Two empty backends are equal; an empty one never
equals a held one. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the backends to compare |

## Return value

`true` when both hold the same store, or both are empty.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    net::imap::memory_backend same = mail;  // the same state
    net::imap::server srv;
    srv.backend = mail;
    println("{} {}", srv.backend == net::imap::backend(same),
            net::imap::backend() == net::imap::backend());
}
```

Output:

```text
true false
```

## See also

- [operator bool](operator_bool.md)
- [sgcl::net::imap::backend](README.md)
