[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [authorization](README.md)

# sgcl::net::ssh::authorization::line

```cpp
const optional<authorized_keys::entry>& line() const noexcept;
```

The authorized_keys line the login is held to: the one [allows](../authorized_keys/allows.md) decided by (the key's
line, or the `cert-authority` line of a certificate's signer), or the one given to the
[(constructor)](authorization.md). `nullopt` when it refuses, and when it lets in with no line (made from `true`).

## Parameters

None.

## Return value

The line, or `nullopt`; valid as long as the authorization.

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
    net::ssh::authorized_keys keys = net::ssh::authorized_keys::parse(
        "permitopen=\"db:5432\",command=\"psql\" " + key.public_key().to_string());
    net::ssh::authorization a = keys.allows("ann", key.public_key());
    for (auto& [name, value] : a.line()->options) {
        println("{}={}", name, value);
    }
    println("{}", keys.allows("ann", net::ssh::private_key::generate().public_key()).line().has_value());
}
```

Output:

```text
permitopen=db:5432
command=psql
false
```

## See also

- [operator bool](operator_bool.md), [authorized_keys::find](../authorized_keys/find.md)
- [sgcl::net::ssh::authorization](README.md)
