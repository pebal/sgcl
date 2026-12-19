[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [authorized_keys](README.md)

# sgcl::net::ssh::authorized_keys::allows

```cpp
authorization allows(string_view user, const ssh::public_key& key) const noexcept;    // (1)
authorization allows(const key_login& login) const noexcept;                          // (2)
```

1. Whether `key` lets `user` in, as sshd decides it: a plain key's line, or a certificate signed by the key of a
   `cert-authority` line, whose signature verifies, of the user type, valid now, with no critical option but
   `force-command` and `source-address` (each once), whose principals hold the user — or one of the line's
   `principals="…"` names when it has them. A line past its `expiry-time="YYYYMMDD[HHMM[SS]]"` (in the system's zone;
   in UTC with a `Z` after it) lets no one in. What a [server](../server/README.md)'s `check_public_key` is in one
   line: the server has checked a certificate's `source-address` against the client's address before it asks, leaves
   its principals to this call, and holds the login to the line the answer carries.
2. The same for `login.user` and `login.key`, and the client's address `login.remote` held to the line's `from="…"`:
   patterns between commas, each an address with `*` and `?` or a CIDR block, a `!` in front refusing; a negated
   match refuses, else any match lets in, and a list that cannot be read lets no one in. No host name is looked up
   (sshd matches one only with UseDNS). What a server's `check_key_login` is in one line.

- (1–2) Option names are read without case, as sshd reads them (`FROM="…"` is `from="…"`), and a refused line lets
  no one in: one whose options sshd(8)'s parser refuses ("bad key options" in its log), so that a damaged line never
  widens what the key may do. sshd refuses a name it does not know (a misspelt restriction, `fron="…"`), a flag given
  a value (`no-pty="x"`), an option without its value (`command` alone; `command=""` reads) or with an empty one, a
  second `from=`, `command=` or `principals=`, `principals=` on a line without `cert-authority`, and a value it does
  not read: `tunnel` other than a number up to 2 147 483 645 or `any`, `permitopen` other than `host:port`,
  `permitlisten` other than `[host:]port` (a port 1 to 65 535 or `*`), `environment` other than `NAME=value` with a
  name of letters, digits and `_`, `expiry-time` that is no time, more than 4097 entries of `permitopen` or of
  `permitlisten`, more than 1025 names of `environment` (a name given again is not counted). Of two `expiry-time`s the
  earliest holds. Each of
  these answers is sshd's, run as the test's oracle. The options and what decides each: [authorized_keys](README.md),
  "Rules".
- (1–2) Only the key's first line is read ([find](find.md)): where that line is refused, or its `from="…"` does not
  hold the address, sshd goes on to a later line of the same key and may let it in by that one; this call does not.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user authenticating |
| `key` | the key or certificate offered |
| `login` | the user, the key and the client's address ([key_login](../key_login.md)) |

## Return value

An [authorization](../authorization/README.md): whether it lets the user in, and the line it lets the user in by (the
key's line, or the `cert-authority` line of a certificate's signer), whose options a server holds the login to; no
line when it refuses.

## Complexity

Linear in the lines, and a certificate's signature checked. An answer that lets the user in copies the line's options
into its authorization: one block, linear in the options, their strings shared.

## Exceptions

None.

## Notes

(1) knows no address: a line with `from="…"` lets no one in by it (it cannot be checked), so a server whose file has
such lines uses (2) through `check_key_login`. A certificate's `source-address` is checked by the server.

The answer is returned as it is, never made a `bool` on the way. This compiles and drops the line: a check written
`if (keys.allows(u, k)) { return true; } return false;` returns the `bool`s it was given, so the key gets in with
none of its line's options. The form that keeps the line returns the answer itself, `return keys.allows(u, k);`,
and a condition of the program's own goes before it: `if (u != "git") { return false; } return keys.allows(u, k);`
in a check returning `net::ssh::authorization` ([authorization](../authorization/README.md), "Rules").

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::public_key ca =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ca.pub"));
    net::ssh::public_key cert =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519-cert.pub"));
    net::ssh::authorized_keys keys =
        net::ssh::authorized_keys::parse("cert-authority " + ca.to_string());
    println("{} {}", bool(keys.allows("alice", cert)), bool(keys.allows("mallory", cert)));
}
```

Output:

```text
true false
```

The address of a login held to the line's `from="…"` (2):

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    string key = io::read_text("tests/net/ssh/testdata/ed25519.pub");
    net::ssh::authorized_keys keys =
        net::ssh::authorized_keys::parse("from=\"10.0.0.0/8,!10.0.0.13\" " + key);
    net::ssh::public_key k = net::ssh::public_key::parse(key);
    for (const char* address : {"10.1.2.3:50000", "10.0.0.13:50000", "192.0.2.1:50000"}) {
        net::endpoint from = net::endpoint::parse(address).value();
        net::ssh::key_login login{.user = "ann", .key = k, .remote = from};
        println("{} {}", address, bool(keys.allows(login)));
    }
}
```

Output:

```text
10.1.2.3:50000 true
10.0.0.13:50000 false
192.0.2.1:50000 false
```


## See also

- [find](find.md), [authorization](../authorization/README.md)
- [server](../server/README.md), [key_login](../key_login.md)
- [sgcl::net::ssh::authorized_keys](README.md)
