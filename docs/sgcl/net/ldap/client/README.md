[sgcl](../../../README.md) › [net](../../README.md) › [ldap](../README.md)

# sgcl::net::ldap::client

```cpp
#include <sgcl/net/ldap/client.h>   // or <sgcl/net/ldap.h>

namespace sgcl::net::ldap {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::ldap::client` is a session with an LDAP server: [connect](connect.md) dials and takes TLS as the
[options](../client-options.md) say, [bind](bind.md) authenticates, then entries are [searched](search.md),
[added](add.md), [modified](modify.md), [renamed](rename.md), [compared](compare.md) and [removed](remove.md).
`ldap3.Connection` of Python or `ldap.Conn` of go-ldap in one object, the filters read before they are sent.

## Rules

- A handle of one word, as a connection is: a copy is the same session, and `==` compares which session two handles
  hold. A client takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md),
  [atomic_ref](../../../core/atomic_ref-handle/README.md)), `atomic<net::ldap::client>`, compared by identity.
- A client made by the default constructor holds none (`!c`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at the
  call, an async form before its task is made.
- Operations may run at once, from several tasks: each is sent with an id of its own and waits for its own answer.
  The operation that finds no one reading the connection reads it itself and hands the others their messages, so
  that one operation at a time costs no task beside it. A [bind](bind.md) goes alone, as RFC 4511 §4.2.1 asks: it
  waits for the operations in flight, and the calls started from its call to its response wait for that response
  before anything of them is sent ([the rules](../README.md#the-rules), 5).
- A referral (result 10) is the operation's error, its URLs in [result_of](../result_of.md); a search's
  references to other servers are in its [result](../search_result.md). Neither is followed.
- After [unbind](unbind.md), [close](close.md), a Notice of Disconnection or a failure of the connection, every
  call fails with the error that ended the session.

## How it works

The operation that reads the connection takes its bytes in reads of 16 KiB into the session's read buffer and
parses each message once it is whole there; a message is at most 64 MiB. The buffer grows with what has arrived,
never with a length the server writes, and once read out after a message past 64 KiB it is given back, so an idle
session holds at most 64 KiB of it whatever it has read before. The buffer is plain memory the collector's trigger
counts, given back whole when the session ends, whatever ends it ([close](close.md), the server's end, a message that
does not read); a client the program lets go of without closing it leaves its buffer to its sweep, counted.

A call that has to wait for a bind, or for a call held before it, is held in the session's list in the order of the
calls until its turn, which is given under the session's lock when what it waits for ends; nothing of it is sent
before. Behind an [unbind](unbind.md) no turn comes: the session's end answers it. A held call costs two small
managed objects meanwhile, a record and its promise. With no bind about, a call costs one look at that empty list
under the lock its registration takes anyway.

## Member types

| Type | Definition |
|---|---|
| [options](../client-options.md) | how a client talks to its server |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | no session, or a copy of one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another session |
| [connect, async_connect](connect.md) | a session with a server |
| [bind, async_bind](bind.md) | a simple bind: a DN and its password |
| [bind_plain, async_bind_plain](bind_plain.md) | a SASL bind of PLAIN |
| [bind_external, async_bind_external](bind_external.md) | a SASL bind of EXTERNAL |
| [who_am_i, async_who_am_i](who_am_i.md) | the identity the session acts as |
| [start_tls, async_start_tls](start_tls.md) | the session on over TLS |
| [search, async_search](search.md) | the entries a filter matches |
| [add, async_add](add.md) | an entry made |
| [modify, async_modify](modify.md) | an entry's attributes changed |
| [remove, async_remove](remove.md) | an entry removed |
| [rename, async_rename](rename.md) | an entry renamed or moved |
| [compare, async_compare](compare.md) | whether an entry's attribute has a value |
| [extended, async_extended](extended.md) | an extended operation by its OID |
| [unbind, async_unbind](unbind.md) | the session ended |
| [close](close.md) | the connection closed without UnbindRequest |
| [is_tls](is_tls.md) | whether the session runs over TLS |
| [operator bool](operator_bool.md) | whether the handle holds a session |
| [operator==](operator_cmp.md) | whether two handles are the same session |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ldap.h>

using namespace sgcl;

int main() {
    net::ldap::client::options o;
    o.security = net::ldap::security::none;  // slapd on this machine, no TLS
    net::ldap::client c = net::ldap::client::connect("ldap://localhost:3890", o).value();
    c.bind("cn=admin,dc=example,dc=com", "secret").value();
    auto engineers = c.search("ou=people,dc=example,dc=com", "(title=Engineer)", {"cn", "mail"}).value();
    for (auto& e : engineers.entries) {
        println("{} <{}>", e.get("cn"), e.get("mail"));
    }
    c.unbind();
}
```

Output:

```text
Alice Liddell <alice@example.com>
Carol Danvers <carol@example.org>
```

## See also

- [options](../client-options.md)
- [ldap](../README.md)
