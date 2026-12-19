[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [authorization](README.md)

# sgcl::net::ssh::authorization::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether it lets the user in. Explicit: `if (a)`, `!a`, `a ? a : b` and `bool(a)` read it; `bool x = a;` and a check
spelled `-> bool` returning an authorization do not compile, and `&&` and `||` with an authorization on either side
are deleted: each would make a `bool` of it and drop its line.

## Parameters

None.

## Return value

`true` when the user is let in, with a line or without one.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorized_keys keys = net::ssh::authorized_keys::parse("restrict " + key.public_key().to_string());
    net::ssh::authorized_keys admins;
    net::ssh::authorization a = keys.allows("ann", key.public_key());
    net::ssh::authorization either = a ? a : admins.allows("ann", key.public_key());
    println("{} {}", bool(either), either.line()->has("restrict"));
    println("{}", bool(admins.allows("ann", key.public_key())));
}
```

Output:

```text
true true
false
```

## See also

- [line](line.md)
- [sgcl::net::ssh::authorization](README.md)
