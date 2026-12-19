[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::transport

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct transport;  // a type: static connect(address) -> expected<connection, io::error>,
                       // listen(address) -> expected<listener, io::error>, and their async_ forms
}
```

The family of the kinds of stream socket: a type whose static `connect(address)` gives a
[connection](../connection/README.md) and whose static `listen(address)` gives a [listener](../listener/README.md),
each with its form for a task, and that declares the family in one line. It is a family of types, not of objects: a
kind of socket has no state of its own, so there is nothing to take as an object and no value. Its members are
[tcp](../tcp/README.md) and [unix_domain](../unix_domain/README.md); what Go writes as the network argument of
`net.Dial("tcp", …)` is here the type. The family is static: nothing keeps a kind of socket whose type it does not
know, since a kind has no object.

## Contract

What a function over `req::declares<T, net::family::transport>` may call, on the type.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `T::connect(address)` | `static expected<connection, io::error> connect(const string& address)`; anything convertible to that result | a connection to the address, made on the calling thread; or the error of the connect | required | the kind's: a socket, a connect, the waits of the network |
| `T::async_connect(address)` | `static async::task<expected<connection, io::error>> async_connect(const string& address)`, exactly that task type | the same, as a task that gives its worker back while it waits | required | the kind's |
| `T::listen(address)` | `static expected<listener, io::error> listen(const string& address)`; anything convertible | a listener on the address; or the error of the bind or the listen | required | a socket, a bind and a listen |
| `T::async_listen(address)` | `static async::task<expected<listener, io::error>> async_listen(const string& address)`, exactly that task type | the same, as a task | required | the same |

The contract asks for no `noexcept`.

## Implications

`transport` implies nothing and is implied by nothing.

## Provider

None. What a kind of socket does is the kind's own, and its members share the shape of a call and not a body.

## Value

None. A transport is a type.

## The form of a function

- A function over any transport takes it as a template parameter,
  `template<class T> requires req::declares<T, net::family::transport>`, and calls `T::connect(address)`,
  `T::listen(address)`: the type's own statics run, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, net::family::transport>)`, and its negation for a
  type outside the family: [udp](../udp/README.md), whose `connect` gives a socket of datagrams and which has no
  `listen`, a type with the statics and no line.

## A class of the program

A type joins by the line, `using families = sgcl::families<net::family::transport>;`, and the four statics of the
contract's shape; every function of the form above takes it then.

## Satisfied by

- [tcp](../tcp/README.md), [unix_domain](../unix_domain/README.md);
- a type with the line and the four statics.

Not by [udp](../udp/README.md), whose sockets carry datagrams and listen for no connections, nor by an
[ssh::client](../ssh/client/README.md), whose `connect` and `listen` are a session's, nor by a type with the same
statics and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

// A listener of a transport the caller chooses: a type, so a template parameter
template<class T>
requires req::declares<T, net::family::transport>
net::listener open_listener(const string& address) {
    return T::listen(address).value();
}

int main() {
    net::listener l = open_listener<net::tcp>("127.0.0.1:0");
    println("{}", l.local_endpoint().address());
    if (auto done = l.close(); !done) println("{}", done.error().message());

    println("{} {}", req::declares<net::tcp, net::family::transport>,
            req::declares<net::unix_domain, net::family::transport>);
    println("{} {}", req::declares<net::udp, net::family::transport>,
            req::declares<net::ssh::client, net::family::transport>);
}
```

Output:

```text
127.0.0.1
true true
false false
```

## See also

- [The families of net](README.md)
- [tcp](../tcp/README.md), [unix_domain](../unix_domain/README.md): the members
- [listener](listener.md): what `listen` gives
- [req::declares](../../core/req/declares.md)
