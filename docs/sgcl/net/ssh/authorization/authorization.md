[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [authorization](README.md)

# sgcl::net::ssh::authorization::authorization

```cpp
authorization() noexcept;                                               // (1)
template<std::same_as<bool> B>
authorization(B allowed) noexcept;                                      // (2)
explicit authorization(const authorized_keys::entry& line) noexcept;    // (3)
authorization(const authorization& other);                              // (4)
authorization(authorization&& other) noexcept;                          // (5)
```

1. Refused: `false`, no line.
2. The answer a check gave as a `bool`, implicitly: `true` lets the user in with no line (the server holds the login
   to nothing but a certificate's own limits), `false` refuses. Of exactly `bool`: a pointer, an integer, a string or
   `nullptr` does not compile, so a check returning one is refused at compile time.
3. Let in, held to the options of `line` ([entry](../authorized_keys-entry/README.md)) that narrow a session: `no-pty`,
   `no-port-forwarding`, `no-agent-forwarding`, `restrict` and its widening flags, `permitopen`, `permitlisten`,
   `command` and `environment` (the table on [authorized_keys](../authorized_keys/README.md)). For a line a program
   makes from a key store of its own, once the program has decided that the key may log in. The server checks nothing
   else of the line: not `cert-authority`, `principals=`, `expiry-time=` or `from=`, which decide whether the key may
   log in at all and which [allows](../authorized_keys/allows.md) checks. So the line
   [authorized_keys::find](../authorized_keys/find.md) gives is no input for this constructor: a `cert-authority` line,
   which find gives for any certificate its authority signed, would let that certificate in as any user, past its
   `expiry-time` and from any address. `allows` checks these options and carries the same line. The line is kept as
   given; a line whose options sshd(8)'s parser refuses lets no one in when a server gets it, and the server's
   `on_error` is told (the list on [allows](../authorized_keys/allows.md)).
4. The same answer and the same line.
5. The same answer and the same line; `other` refuses after it, as a default-constructed one.

## Parameters

| Parameter | Description |
|---|---|
| `allowed` | whether the user is let in |
| `line` | the authorized_keys line the login is held to |
| `other` | the answer copied or moved |

## Complexity

(1), (2) and (5): constant. (3) and (4): linear in the line's options, which they copy into one new block, their
strings shared.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorization none;
    net::ssh::authorization yes = true;
    // a key the program's own store lets in, held to one command
    net::ssh::authorization held(net::ssh::authorized_keys::entry{key.public_key(), {{"command", "backup"}}});
    println("{} {} {}", bool(none), bool(yes), bool(held));
    println("{} {}", yes.line().has_value(), held.line()->option("command"));
}
```

Output:

```text
false true true
false backup
```

## See also

- [operator bool](operator_bool.md), [line](line.md)
- [sgcl::net::ssh::authorization](README.md)
