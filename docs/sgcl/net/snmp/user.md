[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::user

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    struct user {
        string name;
        snmp::auth auth = auth::none;
        crypto::secret_text auth_password;
        snmp::privacy privacy = privacy::none;
        crypto::secret_text privacy_password;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::user` is a USM user (RFC 3414): its name, and its protocols and passwords, which make its keys at
first use — a megabyte of the hash per password, once per user (RFC 3414 §2.6, A.2) — localized to each engine (one
hash more). A client talks as one, an agent and a trap receiver take a list of them. The protocols say the security
level: noAuthNoPriv, authNoPriv, authPriv.

The passwords are [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets them, in an assignment or
a designated initializer (`{.name = "…", .auth_password = "…"}`), a `string` only by name, `crypto::secret_text(s)`.
The struct copies them with itself, each copy in storage of its own zeroed when it goes. The client, the agent and the
trap receiver read them once, where they lie (`as_string_view()`), to make the keys: the password goes to the hash 64
bytes at a time through one chunk, with no megabyte buffer, and the chunk and the hasher are zeroed after it, so no
copy of the password or of a key stays behind. They keep only the keys, zeroed when their state goes.

## Member objects

| Member | Description |
|---|---|
| `name` | the user's name, at most 32 bytes |
| `auth` | the authentication protocol ([auth](auth.md)); none by default |
| `auth_password` | the authentication password, a `crypto::secret_text`: at least 8 characters (RFC 3414 §11.2) |
| `privacy` | the privacy protocol ([privacy](privacy.md)), which needs `auth`; none by default |
| `privacy_password` | the privacy password, a `crypto::secret_text`: at least 8 characters |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    net::snmp::user monitor = {.name = "monitor", .auth = net::snmp::auth::sha1,
                               .auth_password = "monitor-pw"};  // authNoPriv
    println("{} {}", monitor.name, monitor.privacy == net::snmp::privacy::none);
}
```

Output:

```text
monitor true
```

## See also

- [options](options.md)
- [agent](agent/README.md)
- [snmp](README.md)
