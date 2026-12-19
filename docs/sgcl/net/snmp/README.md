[sgcl](../../README.md) › [net](../README.md) › snmp

# sgcl::net::snmp

```cpp
#include <sgcl/net/snmp.h>   // namespace sgcl::net::snmp
```

SNMP, the Simple Network Management Protocol (RFC 3411–3418): what routers, switches, printers, UPSes and servers
answer about themselves, and what they send when something happens. SNMPv3 in full — a manager's
[client](client/README.md) that gets, walks and sets, an [agent](agent/README.md) that answers a MIB of the
program's, the User-based Security Model (RFC 3414) with HMAC-SHA-1 and the SHA-2 family (RFC 7860) and AES of 128
(RFC 3826), 192 and 256 bits, engine discovery and the time window, notifications sent ([notify](notify.md)) and
received ([trap_receiver](trap_receiver/README.md)), traps and informs — and SNMPv2c's reading client and its
notifications received. No SNMPv1, no SET over v2c, no HMAC-MD5 or DES. Go's standard library has no SNMP;
gosnmp is Go's, net-snmp C's.

The idea it rests on is the variable binding: a name, an OBJECT IDENTIFIER ([oid](../../encoding/asn1/README.md)),
and a [value](value/README.md) of one of SMIv2's types. A GET asks for names, a walk for every name under a root in
order, a SET changes them; an agent answers each name from a fixed value, a function of the program's, or a
[handler](handler.md) of a subtree.

## The rules

1. The handles — [client](client/README.md), [agent](agent/README.md), [trap_receiver](trap_receiver/README.md) —
   are one word: copies share the engine, the keys and the sockets. An empty [client](client/README.md) or
   [trap_receiver](trap_receiver/README.md) (default-constructed) throws `std::logic_error` from every operation but
   `operator bool` and `==`.
2. Every call that waits has two forms ([the rules of net](../README.md#the-rules), 2): `c.get(n)` on a thread,
   `co_await c.async_get(n)` in a task.
3. An agent's answer of an error-status is an error, its code in the category `"snmp"` ([errc](errc.md)) and the
   binding it names in the path; noSuchObject, noSuchInstance and endOfMibView are values, not errors.
4. A password is at least 8 characters (RFC 3414 §11.2): a shorter one is `errc::weak_password` before anything is
   sent. Keys are made of passwords once per user (a megabyte of the hash, RFC 3414 §2.6) and localized to each
   engine. SNMPv3's passwords are secrets, held in wiping storage; SNMPv2c's community is not: it travels in clear
   text in every datagram, so it is a plain string.
5. What does not authenticate is never taken: an answer of another request id, an unauthenticated answer at an
   authenticated level, a notification that does not verify, are passed over.

## Functions

| Function | Header | Description |
|---|---|---|
| [category](category.md) | `snmp/error.h` | the error category of `errc`, named `"snmp"` |
| [make_error_code](make_error_code.md) | `snmp/error.h` | an `errc` as an `error_code` |
| [notify, async_notify](notify.md) | `snmp/notification.h` | an SNMPv3 trap or inform sent |
| [process_engine_id](process_engine_id.md) | `snmp/notification.h` | the process's engine id, made once |

## Classes

| Class | Header | Description |
|---|---|---|
| [agent](agent/README.md) | `snmp/agent.h` | an SNMPv3 agent: a MIB of the program's answered to the users it lists |
| [client](client/README.md) | `snmp/client.h` | a manager's client of one agent: get, getnext, getbulk, walk, set |
| [handler](handler.md) | `snmp/agent.h` | a subtree an agent's program serves: its get, next, check and set |
| [notification](notification.md) | `snmp/notification.h` | a trap or an inform received |
| [notify_options](notify_options.md) | `snmp/notification.h` | how a notification is sent: its user, inform or trap, its engine |
| [options](options.md) | `snmp/client.h` | how a client talks to an agent: v2c's community or v3's user, the waits |
| [receiver_options](receiver_options.md) | `snmp/notification.h` | what a trap receiver takes: communities, users, its engine id, its queue |
| [trap_receiver](trap_receiver/README.md) | `snmp/notification.h` | traps and informs received on a UDP port |
| [user](user.md) | `snmp/value.h` | a USM user: its name, its protocols and passwords |
| [value](value/README.md) | `snmp/value.h` | a value of a variable binding, of any of SMIv2's types |
| [variable](variable.md) | `snmp/value.h` | a variable binding: a name and its value |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [access](access.md) | `snmp/agent.h` | what an agent's `authorize` is asked: read or write |
| [auth](auth.md) | `snmp/value.h` | USM's authentication protocols: none, HMAC-SHA-1, HMAC-SHA-2 |
| [errc](errc.md) | `snmp/error.h` | the agent's error-status, USM's reports, the module's own codes |
| [privacy](privacy.md) | `snmp/value.h` | USM's privacy protocols: none, AES-128, AES-192, AES-256 and Cisco's forms |
| [type](type.md) | `snmp/value.h` | the types of SMIv2's values and the exceptions |

## Objects and types

| Name | Header | Description |
|---|---|---|
| `oid` | `snmp/value.h` | `using oid = encoding::asn1::oid;`: an OBJECT IDENTIFIER, a 64-byte value, its literals checked at compile time (`net::snmp::oid("1.3.6.1.2.1.1.5.0")`), ordered arc by arc ([encoding::asn1](../../encoding/asn1/README.md)) |

## See also

- [udp](../udp/README.md): the sockets under it
- [crypto](../../crypto/README.md): the HMACs and AES under USM
- RFC 3411–3418, RFC 3826, RFC 7860; `tests/net/snmp/` (net-snmp's `snmpd`, `snmptrapd`, `snmpget`, `snmpwalk`,
  `snmpset`, `snmptrap` and `snmpinform` both ways; gosnmp for the times)
- [net](../README.md)
