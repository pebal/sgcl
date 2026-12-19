[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [authorization](README.md)

# sgcl::net::ssh::authorization::operator=

```cpp
authorization& operator=(const authorization& other);        // (1)
authorization& operator=(authorization&& other) noexcept;    // (2)
```

1. The answer and the line of `other`.
2. The answer and the line of `other`, which refuses after it, as a default-constructed one.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the answer assigned |

## Return value

`*this`.

## Complexity

(1): linear in the options of `other`'s line, which it copies into one new block, their strings shared. (2):
constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorization a;
    net::ssh::authorization b(net::ssh::authorized_keys::entry{key.public_key(), {{"no-pty", ""}}});
    a = b;
    println("{} {}", bool(a), a.line()->has("no-pty"));
    a = std::move(b);
    println("{} {}", bool(a), bool(b));
}
```

Output:

```text
true true
true false
```

## See also

- [(constructor)](authorization.md)
- [sgcl::net::ssh::authorization](README.md)
