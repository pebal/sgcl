[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md)

# sgcl::net::snmp::trap_receiver

```cpp
#include <sgcl/net/snmp/notification.h>   // or <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    class trap_receiver;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::snmp::trap_receiver` is what `snmptrapd` does: the traps and informs of SNMPv2c and SNMPv3 received on a
UDP port, given one by one as [notifications](../notification.md), an inform acknowledged before it is given.
Notifications that do not authenticate or decrypt, of an unknown community or user, out of the time window, or that
do not read, are dropped and counted.

## Rules

- A handle of one word: copies are the same receiver, and `==` compares which receiver they hold. A receiver takes
  part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md),
  [atomic_ref](../../../core/atomic_ref-handle/README.md)), `atomic<net::snmp::trap_receiver>`, compared by
  identity.
- A receiver made by the default constructor holds none (`!rx`), nor does a copy of one, nor one moved from it (a
  move copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at
  the call, an async form before its task is made.
- [close](close.md) lets go of the socket at once. A receiver dropped without it lets go of the socket after the
  collection that finds it unreachable, and up to a second after that; the notifications still queued in it are lost
  with it.
- A v3 trap comes from its sender's engine, which the receiver need not know: the users' keys are localized to each
  engine when a trap of it first authenticates. An inform is sent to the receiver's own engine
  ([engine_id](engine_id.md)), which the sender discovers first.

## How it works

One task reads the socket. For a sender's engine it does not know, only the authentication key is localized (one
hash) before the MAC is checked; the privacy key — for `aes192_cisco` and `aes256_cisco` a megabyte of hashing — only
for a trap that authenticated and passed the time window's check, so that forged traps cost one hash each. The
keys and times of at most 1024 engines are kept, the least recently used out, and only of engines whose traps
authenticated. Notifications wait in a queue of `receiver_options::queue` (1024 by default) for
[receive](receive.md); past it the oldest is dropped and counted.

The reading task holds the receiver weakly, so a receiver the program dropped is collected like any other object. The
task finds it gone at its next datagram, or at its next look: a read deadline it arms once a second and arms again
only when it has passed, so no datagram pays for it. It then closes the socket itself and ends.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](trap_receiver.md) | none, or a copy that is the same receiver |
| `operator=` | the handle of another receiver |
| [listen, async_listen](listen.md) | a receiver on a UDP address (static) |
| [receive, async_receive](receive.md) | the next notification |
| [close](close.md) | the socket closed |
| [local_endpoint](local_endpoint.md) | the address and port it listens on |
| [dropped](dropped.md) | the datagrams dropped |
| [engine_id](engine_id.md) | its engine id, the one informs are sent to |
| [operator bool](operator_bool.md) | whether it is a receiver |
| [operator==](operator_cmp.md) | whether two handles are the same receiver |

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
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {ops}}).value();
    net::snmp::oid link_up("1.3.6.1.6.3.1.1.5.4");
    net::snmp::notify(rx.local_endpoint().to_string(), link_up, {}, {.user = ops});
    net::snmp::notification n = rx.receive().value();
    println("{} from {}", n.trap, n.from.address());
    rx.close();
}
```

Output:

```text
1.3.6.1.6.3.1.1.5.4 from 127.0.0.1
```

## See also

- [notify, async_notify](../notify.md): the sender
- [notification](../notification.md), [receiver_options](../receiver_options.md)
- [snmp](../README.md)
