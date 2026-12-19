[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether a store is held: `false` for a backend made of a null `tracked_ptr` or `root_ptr`, on which only this
and [==](operator_cmp.md) may be called. A default-constructed backend holds a memory_backend of its own.

## Parameters

None.

## Return value

`true` when a store is held.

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
    net::imap::backend b;
    net::imap::backend none = sgcl::tracked_ptr<net::imap::memory_backend>();
    println("{} {}", bool(b), bool(none));
}
```

Output:

```text
true false
```

## See also

- [(constructor)](backend.md)
- [operator==](operator_cmp.md)
- [sgcl::net::imap::backend](README.md)
