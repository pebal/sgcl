[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md) › [client](README.md)

# sgcl::net::ldap::client::close

```cpp
expected<void, io::error> close() const;
```

The connection closed without UnbindRequest; the operations waiting fail with `io::errc::closed`, and so do the
calls held back behind a [bind](bind.md) or an [unbind](unbind.md), nothing of them sent. It ends a session during
[start_tls](start_tls.md) too, which refuses every other operation.

## Parameters

None.

## Return value

Nothing, or the close's error.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
  started ([async: The rules](../../../async/README.md#the-rules), 5): it comes after the connection is closed and
  every operation waiting or held back has failed with `io::errc::closed`, each woken task queued for the workers'
  next start, and in place of the result.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    c.bind("cn=admin,dc=example,dc=com", "secret").value();
    println("{}", bool(c.close()));
    println("{}", c.who_am_i().error().code() == io::errc::closed);
}
```

Output:

```text
true
true
```

## See also

- [unbind](unbind.md)
- [client](README.md)
