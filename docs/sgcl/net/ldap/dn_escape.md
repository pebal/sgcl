[sgcl](../../README.md) › [net](../README.md) › [ldap](README.md)

# sgcl::net::ldap::dn_escape

```cpp
string dn_escape(const string& value);
```

A value escaped for an attribute value of a DN (RFC 4514 §2.4): `"`, `+`, `,`, `;`, `<`, `=`, `>` and `\` with a
`\` before them, a `#` or a space at the start and a space at the end the same way, NUL as `\00`; so that the text
of a user stays one value of one RDN and never adds an RDN of its own ("x,ou=admins" is `x\,ou\=admins`). A DN made
by joining strings, `"uid=" + user + ",ou=people,…"`, escapes the user's part with it; the DN's own commas and
equals signs are written as they are.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the text, as the user gave it |

## Return value

The escaped text: `value` itself, the same object, when nothing in it is escaped (none of the characters above,
NUL among them, no `#` or space at the start, no space at the end), with no string made; otherwise a new string.

## Complexity

Linear in the value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    println("{}", net::ldap::dn_escape("x,ou=admins"));
    println("{}", net::ldap::dn_escape("#1 \"best\" <team>"));
    println("{}", net::ldap::dn_escape("Łódź"));
}
```

Output:

```text
x\,ou\=admins
\#1 \"best\" \<team\>
Łódź
```

A bind whose DN is made of a user's name: the name with a comma in it names no entry, instead of another one.

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

void log_in(const net::ldap::client& c, const string& user) {
    string dn = string::concat("uid=", net::ldap::dn_escape(user), ",ou=people,dc=example,dc=com");
    auto bound = c.bind(dn, "secret");
    println("{}: {}", dn, bound ? string("bound") : bound.error().message());
}

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    log_in(c, "alice");
    log_in(c, "alice,ou=people");
}
```

Output:

```text
uid=alice,ou=people,dc=example,dc=com: bound
uid=alice\,ou\=people,ou=people,dc=example,dc=com: ldap bind: invalid credentials
```

## See also

- [filter_escape](filter_escape.md)
- [bind](client/bind.md)
