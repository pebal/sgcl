[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md)

# sgcl::net::snmp::agent

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    class agent
    : public net::mixin::server<agent> {
    public:
        using families = sgcl::families<net::family::server>;

        vector<snmp::user> users;
        function<bool(const string& user, const oid& name, access a)> authorize;
        vector<byte> engine_id;
        uint32_t engine_boots = 1;
        size_t max_message_size = 1472;
        function<void(const string&)> on_error;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::agent` is an SNMPv3 agent (RFC 3411–3418): a MIB of the program's — fixed values, values worked
out when asked, subtrees a [handler](../handler.md) serves — answered to the users it lists, with USM's discovery,
time window and reports, as the authoritative engine. What net-snmp's `snmpd` is with its extension agents, in the
program. Go's standard library has none.

## Rules

- A handle with fields, as [ntp::server](../../ntp/server/README.md) is: the fields are read when [serve](serve.md) is
  called; the MIB is shared by the copies and may change while it serves.
- Only SNMPv3 is answered, to the users of `users`; SNMPv1 and SNMPv2c requests are dropped (and counted). A request
  below the user's own security level is answered with the report unsupportedSecLevel.
- `authorize` says who reads and writes what, in place of VACM's tables; without it every user reads everything and
  writes nothing (`noAccess`).
- It answers its own SNMPv2-MIB system group — sysDescr `"SGCL"`, sysObjectID zeroDotZero, sysUpTime from the serve's
  start, sysContact, sysName (this host's) and sysLocation, each [set](set.md) like any other name to change it —
  the snmpEngine group and the usmStats counters.
- A fixed value or a getter is read-only: a SET of it is `notWritable`; a writable variable is a handler's with `set`.
- A hook of the program's that throws while a request is answered (a getter, a [handler](../handler.md)'s `get`,
  `next`, `check` or `set`, `authorize`) drops that request alone: it goes unanswered, as a lost datagram does (a SET
  may have committed bindings before the throw, as a failed commit leaves them), `on_error` is told once, with the
  requester's address and the exception's `what()` (a constant text for an exception that is no `std::exception`),
  and the serve goes on with the next datagram; nothing reaches `async::on_unhandled`.

## How it works

The MIB is a sorted map of names — fixed values and getters — beside the subtrees of the handlers, under one shared
lock; a getter or a handler is called outside it and must not wait. GET looks each name up; GETNEXT and GETBULK walk
the map and the handlers in name order. SET checks every binding first (access, the handler's `check`), then
commits each (its `set`): a commit that fails is commitFailed, and nothing is undone. An answer is cut to the
smaller of the requester's and the agent's `max_message_size`, tooBig past it; a GETBULK's repetitions are halved
until it fits. A request costs at most 65 536 calls of handlers, getters and `authorize` — past them genErr — and at
most 4096 bindings are read of a PDU. One task per [serve](serve.md) reads its socket and answers each datagram, the
users' keys localized to the agent's engine once, when it serves.

## Member objects

| Member | Description |
|---|---|
| `users` | who is answered ([user](../user.md)); nobody else |
| `authorize` | `bool(const string& user, const oid& name, access a)`: whether the user may read or write the name ([access](../access.md)); empty by default: every user reads all, writes nothing |
| `engine_id` | the engine id it serves under; empty by default: one made at construction (enterprise 67295, `80 01 06 DF`, format 5, 8 random bytes) |
| `engine_boots` | snmpEngineBoots: the program keeps it and adds one at each start (RFC 3414 §2.2); 1 by default |
| `max_message_size` | snmpEngineMaxMessageSize: larger answers are tooBig (a GETBULK cut); 1472 by default |
| `on_error` | a hook's exception, its request then unanswered; empty by default: a line on stderr |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](agent.md) | an agent with its system group, or a copy that shares one |
| `operator=` | the handle and the fields of another agent |
| [set](set.md) | a fixed value or a getter at an instance name |
| [handle](handle.md) | a subtree handed to the program |
| [remove](remove.md) | a name or a subtree taken out |
| [serve, async_serve](serve.md) | binds a UDP address and answers |
| [close](close.md) | every socket closed |
| [notify, async_notify](notify.md) | a notification from this agent's engine |
| [answered](answered.md) | the requests answered |
| [serving_engine_id](serving_engine_id.md) | the engine id it serves under |
| [operator==](operator_cmp.md) | whether two handles share one MIB |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md) gives this server no member: its own [serve](serve.md), `":161"` by
default, hides the provider's forms, and a server of datagrams has no `shutdown`: [close](close.md) ends it. The
server declares [family::server](../../family/server.md) in its own line.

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
    a.set(net::snmp::oid("1.3.6.1.4.1.99999.2.0"), [] { return net::snmp::value::gauge32(42); });
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    println("{}", c.get(net::snmp::oid("1.3.6.1.4.1.99999.2.0"))->to_string());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    a.close();
    serving.wait();
}
```

Output:

```text
Gauge32: 42
```

## See also

- [client](../client/README.md): the other side
- [handler](../handler.md): a subtree of the program's
- [snmp](../README.md)
