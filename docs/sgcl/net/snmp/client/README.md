[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md)

# sgcl::net::snmp::client

```cpp
#include <sgcl/net/snmp/client.h>   // or <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::client` is a manager's client of one agent, net-snmp's session and gosnmp's `GoSNMP`: GET of
names, GETNEXT and GETBULK, a whole subtree by [walk](walk.md), SET. SNMPv3 under a USM [user](../user.md) —
noAuthNoPriv, authNoPriv or authPriv by its protocols — or SNMPv2c's community, for reading.

## Rules

- A handle of one word: copies share the agent's engine id, boots and time, and the localized keys, and `==`
  compares which client two handles hold. A client takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md), [atomic_ref](../../../core/atomic_ref-handle/README.md)),
  `atomic<net::snmp::client>`, compared by identity.
- A client made by the default constructor holds none (`!c`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at the
  call, an async form before its task is made.
- Requests in flight at once, from several tasks, never see each other's answers: each has its own socket and a
  random request id (and msgID), and only the answer of that id from the agent is taken.
- An agent's error-status is an error of the category `"snmp"` with the binding it names in the path; noSuchObject,
  noSuchInstance and endOfMibView are values.
- SET goes over SNMPv3 only: over v2c it is `errc::v2c_read_only`, never sent.

## How it works

[connect](connect.md) of v3 discovers the agent's engine (RFC 3414 §4): a request without a user, answered by a
report with the engine id, then the boots and the time; the user's keys are made of its passwords once (a megabyte
of the hash each, RFC 3414 §2.6) and localized to the engine (one hash more). A request seals its PDU under the
privacy key — AES-CFB-128, the IV the engine's boots and time and a 64-bit salt counted up — and signs the message
with the authentication key, an HMAC truncated to 12–48 bytes; an answer is checked the other way round. The agent's
time is estimated from the last authenticated message, and a notInTimeWindow report brings one resynchronisation.

Each request in flight has a UDP socket of the client's, connected to the agent from a random port, with a receive
buffer of 64 KB; up to four are kept for the next requests, so a client used by one task at a time sends from one
socket and one buffer for its life. An answer of another id, an unauthenticated answer at an authenticated level and
an unauthenticated notInTimeWindow report are passed over while the wait goes on (`options::timeout`, then the
request is sent again, `options::retries` times). Without `options::stop` a call on a thread waits on its socket
itself, with no task. A GET authPriv of SHA-1 and AES-128 from net-snmp's `snmpd` on the loopback takes 46–56 µs,
gosnmp 52–66 µs.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | none, or a copy that shares one |
| `operator=` | the handle of another client |
| [connect, async_connect](connect.md) | a client of an agent, its engine discovered (static) |
| [get, async_get](get.md) | GET of one name or several |
| [get_next, async_get_next](get_next.md) | GETNEXT: the names after those given |
| [get_bulk, async_get_bulk](get_bulk.md) | GETBULK: many names after those given in one request |
| [walk, async_walk](walk.md) | every variable under a root, in order |
| [set, async_set](set.md) | SET of bindings, all or none |
| [close](close.md) | the requests in flight ended |
| [agent](agent.md) | the agent's address |
| [engine_id](engine_id.md) | the agent's engine id |
| [operator bool](operator_bool.md) | whether it is a client |
| [operator==](operator_cmp.md) | whether two handles are the same client |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::snmp::user ops = {.name = "ops",
                           .auth = net::snmp::auth::sha256,
                           .auth_password = "authpass123",
                           .privacy = net::snmp::privacy::aes128,
                           .privacy_password = "privpass123"};
    net::snmp::agent a;
    a.users = {ops};
    a.set(net::snmp::oid("1.3.6.1.2.1.1.5.0"), net::snmp::value::text("router-7"));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(a.async_serve(u));
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    vector<net::snmp::variable> got =
        c.get({net::snmp::oid("1.3.6.1.2.1.1.1.0"), net::snmp::oid("1.3.6.1.2.1.1.5.0")}).value();
    for (auto& v : got) {
        println("{} = {}", v.name, v.value.to_string());
    }
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
1.3.6.1.2.1.1.1.0 = STRING: "SGCL"
1.3.6.1.2.1.1.5.0 = STRING: "router-7"
```

## See also

- [agent](../agent/README.md): the other side
- [options](../options.md), [user](../user.md)
- [snmp](../README.md)
