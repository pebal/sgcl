[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::authorization

```cpp
#include <sgcl/net/ssh/authorized_keys.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    class authorization;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::authorization` is what a check of a key answers: whether it lets the user in, and the authorized_keys line
whose options hold the login. A [server](../server/README.md)'s `check_public_key` and `check_key_login` return one,
and [authorized_keys::allows](../authorized_keys/allows.md) answers one carrying the line it decided by, so the pages'
one line, `return keys.allows(user, key);`, lets a key in held to its line: the server applies the line's options as
sshd(8) applies them (a forced command, no terminal, no forwarding, the places a forwarding may go, an environment;
the table on [authorized_keys](../authorized_keys/README.md)). A check that answered `bool` still compiles: `true`
lets in with no line, `false` refuses. A program keeping its keys elsewhere makes the line itself
([(constructor)](authorization.md)). OpenSSH keeps the same decision inside sshd; Go's `ssh.Permissions`, which a
callback returns with its `CriticalOptions` and `Extensions`, is the nearest form.

## Rules

- Its test is explicit (`if (a)`, `!a`, `bool(a)`), and `&&` and `||` with an authorization on either side do not
  compile: each would make a `bool` of it and drop the line, so that `user == "git" && keys.allows(user, key)`, a
  check answering a `bool`, would let the key in with none of its line's options. The forms that keep the line: in a
  check returning `net::ssh::authorization`, `if (user != "git") { return false; } return keys.allows(user, key);`;
  of two sets, `auto a = keys.allows(user, key); return a ? a : admins.allows(user, key);`. A check spelled
  `-> bool` cannot return `allows`'s answer; it returns `net::ssh::authorization`.
- It is made from exactly `bool` (a pointer, an integer or a string is no answer and does not compile), from a line,
  or by copy. Made from a line, it holds the login to the options that narrow a session; the server checks neither
  `cert-authority`, `principals=`, `expiry-time=` nor `from=` on it, which [allows](../authorized_keys/allows.md)
  checks: a program passes a line of its own store once it has decided the key may log in, never the line
  [find](../authorized_keys/find.md) gives ([(constructor)](authorization.md)).
- A line sshd's parser refuses (a name it does not know, a flag given a value: the list on
  [allows](../authorized_keys/allows.md)) lets no one in: the server answers the client's attempt as a failed one and
  tells the program once, through its `on_error`, that the line of the check's answer is one sshd(8) refuses.
- A plain value: a copy decides as the original and holds the same line, a moved-from one refuses, as a
  default-constructed one. No text form: a program prints `bool(a)`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](authorization.md) | refused, the answer of a `bool`, or let in held to a line |
| [operator=](operator_assign.md) | assigns another answer |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether it lets the user in |
| [line](line.md) | the line the login is held to |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    net::ssh::authorized_keys keys = net::ssh::authorized_keys::parse("no-pty " + key.public_key().to_string());

    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    // only "git" logs in, held to its key's line
    srv.check_public_key = [keys](const string& user, const net::ssh::public_key& k) -> net::ssh::authorization {
        if (user != "git") {
            return false;
        }
        return keys.allows(user, k);
    };
    srv.handle([](net::ssh::server_session s) { s.output().write(s.pty() ? "a terminal" : "no terminal"); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "git";
    o.keys = {key};
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    net::ssh::session s = c.open_session();
    println("{}", s.request_pty().has_value());
    s.exec("status");
    println("{}", s.output().read_all_text().value());
    o.user = "root";
    println("{}", net::ssh::client::connect(l.local_endpoint().to_string(), o).has_value());
    srv.close();
}
```

Output:

```text
false
no terminal
false
```

## See also

- [authorized_keys::allows](../authorized_keys/allows.md), [authorized_keys](../authorized_keys/README.md)
- [server](../server/README.md): `check_public_key`, `check_key_login`
- [server_session](../server_session/README.md): what a session is given
- [net::ssh](../README.md)
