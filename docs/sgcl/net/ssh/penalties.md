[sgcl](../../README.md) › [net](../README.md) › [ssh](README.md)

# sgcl::net::ssh::penalties

```cpp
#include <sgcl/net/ssh/server.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    struct penalties {
        duration auth_failure = 5 * second;
        duration grace_exceeded = 10 * second;
        duration no_auth = duration::zero();
        duration threshold = 15 * second;
        duration max = 600 * second;
        uint32_t max_addresses = 65536;
        uint8_t ipv4_prefix = 32;
        uint8_t ipv6_prefix = 128;
        net::ip_set exempt;
    };
}
```

`net::ssh::penalties` is how a [server](server/README.md) holds back a client address that keeps failing to log in:
OpenSSH's PerSourcePenalties, with its figures. A connection that ends after failed authentications, or when
`login_grace_time` passed, adds a time to its address's penalty; the penalty runs down as time passes; an address
whose penalty reaches `threshold` is refused new connections until it has run down, each closed as it is accepted,
with nothing read from it or sent to it. With the defaults a guesser of passwords from one address gets four
connections that fail in quick succession (each up to the server's `max_auth_tries`), then waits. The server's `penalties` field holds one, on by default; `nullopt` turns it off. Go's `ssh.ServerConfig` has
nothing of the kind: a Go server counts failures in its own callbacks. A plain struct, its fields sshd_config(5)'s in
an order of their own: the times of `PerSourcePenalties` (authfail, grace-exceeded, noauth, then min as `threshold`
and max), one bound for its max-sources4 and max-sources6, the bits of `PerSourceNetBlockSize`, and
`PerSourcePenaltyExemptList` as `exempt`; sshd's crash and refuseconnection have no field, this server having neither.

## Rules

- What adds to a penalty, at the connection's end: failed authentications with none succeeding (`auth_failure`), the
  grace passing first (`grace_exceeded`), or, after the key exchange, no authentication request but `none`
  (`no_auth`, zero by default: not counted). One connection adds once, the first of the three that applies.
- What adds nothing: a login that succeeded, after any failures before it; a connection a login callback of the
  program's ended by throwing, which is the server's fault, not the peer's; a connection a bound or the penalty
  refused at the accept; one without an IP address (a Unix socket's); an address in `exempt`; the connections the
  server's own `close` or `shutdown` ends, and every one that ends after its `serve` has ended.
- A penalty grows from what is left of it, `max` at most; once it reached `threshold` the address stays refused
  until the whole penalty has run down, as sshd holds it. Connections already in progress go on.
- An address is held by its first `ipv4_prefix` or `ipv6_prefix` bits (an IPv4-mapped one as its IPv4 one): with the
  defaults each address alone. A client changes its address within its prefix and leaves its penalty behind: a server
  open to the IPv6 internet, where a host takes any address of its /64, sets `ipv6_prefix` to 64, which puts every
  host behind that /64 under one penalty. `exempt` is asked of the address itself, before its prefix.
- Clients behind one NAT or one proxy share an address and its penalty: such a server lists the address in `exempt`,
  or sets `nullopt`.
- The fields are read when `serve` is called, and the penalties are of that call: a server serving two listeners holds
  two tables; a new `serve` starts with none.
- A negative duration, a prefix outside 1 to 32 or 1 to 128, or `max_addresses` zero is the program's mistake:
  `serve` throws `std::invalid_argument` at the call.

## How it works

The penalties of one `serve` are a table of rows, one per address held (masked to its prefix), each the time its
penalty ends and whether it is enforced, kept under the lock of the call's other per-address bounds, in a tree ordered
by the address and one ordered by the end, never hashed (the addresses are the peers'). An accept that finds its
address refused costs one lookup, O(log rows) comparisons, and closes the connection; a connection's end that adds a
penalty costs one lookup and one update, and first removes the rows whose penalty has passed, each once. Past
`max_addresses` rows the row whose penalty ends first is dropped to make room, as sshd's permissive overflow does,
never the server's memory grown. The row dropped is that of whichever address's penalty ends first, not the filler's
own, and one table serves IPv4 and IPv6 where sshd keeps one for each: a peer with a routed /64, under the default
`ipv6_prefix` of 128, can fill the table and push IPv4 rows out. What an address so dropped escapes is the rest of its
own penalty, the shortest of all the rows held. A row asks for 152 bytes of memory the collector counts, as
its test measures, which the system allocator gives as 160, so the default 65 536 rows take at most about 10.5 MB of
the heap; the table is emptied when `serve` ends, and a connection still running then adds no row. Time is read from
the library's clock, once at the accept and once at the connection's end.

## Member objects

| Member | Description |
|---|---|
| `auth_failure` | added when a connection ends after failed authentications and no success; 5 s by default |
| `grace_exceeded` | added when `login_grace_time` passed before the authentication ended; 10 s by default |
| `no_auth` | added when a connection ends after the key exchange with no authentication request but `none`; zero by default: not counted (sshd's 1 s would hold back a scanner that only reads host keys) |
| `threshold` | the penalty from which an address is refused; 15 s by default |
| `max` | the most penalty an address holds; 600 s by default |
| `max_addresses` | the rows held; when full, the row whose penalty ends first is dropped; 65 536 by default |
| `ipv4_prefix` | the bits of an IPv4 address a penalty is held by, 1 to 32; 32 by default |
| `ipv6_prefix` | the bits of an IPv6 address a penalty is held by, 1 to 128; 128 by default, 64 for a server open to the IPv6 internet |
| `exempt` | the addresses never penalised ([ip_set](../ip_set/README.md)): a proxy, a monitor, a bastion; empty by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return user == "ann" && password == "secret";
    };
    srv.handle([](net::ssh::server_session s) { s.output().write("in"); });
    srv.penalties = net::ssh::penalties{.auth_failure = 30 * second, .threshold = 45 * second};
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "guess";
    o.agent = false;
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    for (int i : range(3)) {
        auto c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
        println("{}: {}", i, c ? string("in") : c.error().message());
    }
    srv.close();
}
```

Sample output:

```text
0: ssh 127.0.0.1:65264: no method succeeded (tried: password; the server takes: password): SSH authentication failed
1: ssh 127.0.0.1:65264: no method succeeded (tried: password; the server takes: password): SSH authentication failed
2: ssh 127.0.0.1:65264: the connection ended: SSH connection closed by the peer
```

## See also

- [server](server/README.md): the `penalties` field and the other per-address bound, `max_startups_per_address`
- [ip_set](../ip_set/README.md): `exempt`
- [net::ssh](README.md)
