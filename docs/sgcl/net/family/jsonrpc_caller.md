[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::jsonrpc_caller

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct jsonrpc_caller;  // async_call(method, params), async_notify(method, params),
                            // async_batch(entries), every failure an io::error
}
```

The family of the sides that call the methods of a JSON-RPC 2.0 service: whatever makes a call and gives its result,
`async_call(method, params)`, sends a notification, `async_notify(method, params)`, and sends a batch and gives the
outcome of each entry, `async_batch(entries)`, each for a task, and declares the family in one line. Its members are
a [jsonrpc::client](../jsonrpc/client/README.md), which posts each over HTTP, and a
[jsonrpc::peer](../jsonrpc/peer/README.md), both ends of a stream or a WebSocket. The forms for a thread of `call`
and `batch` are the class's own (a peer's take `call_options`, a client's do not); `notify`'s is the provider's. The
family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<net::family::jsonrpc_caller> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `async_call(method, params)` | `async::task<expected<encoding::json, io::error>> async_call(string method, encoding::json params) const`, exactly that task type; further parameters defaulted | a call: the result of the method, or the error (the service's error object among them) | required | one request and its answer |
| `async_notify(method, params)` | `async::task<expected<void, io::error>> async_notify(string method, encoding::json params) const`, exactly that task type | a notification: sent, nothing answered | required | one request |
| `async_batch(entries)` | `async::task<expected<vector<expected<encoding::json, io::error>>, io::error>> async_batch(vector<batch_entry> entries) const`, exactly that task type | a batch: the outcome of each entry in the order given, or the error of the batch | required | one request and its answer |

The contract asks for no `noexcept`.

## Implications

`jsonrpc_caller` implies nothing and is implied by nothing.

## Provider

[mixin::jsonrpc_caller\<D\>](../mixin/jsonrpc_caller/README.md) gives [notify](../mixin/jsonrpc_caller/notify.md),
the class's `async_notify` waited for.

## Value

None. No function of the library keeps "any caller".

## The form of a function

- A function over any caller takes the full class, `const req::declares<net::family::jsonrpc_caller> auto& c`, and
  calls `co_await c.async_call(method, params)` in a task, which takes the caller by value, or the provider's
  `c.notify(method)` on a thread. The class's own members run, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, net::family::jsonrpc_caller>)`, and its negation
  for a type outside the family: [jsonrpc::methods](../jsonrpc/methods/README.md), an
  [http::client](../http/client/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::jsonrpc_caller>;`, and the three members of
the contract's shape; it derives [mixin::jsonrpc_caller](../mixin/jsonrpc_caller/README.md) for `notify`.

## Satisfied by

- [jsonrpc::client](../jsonrpc/client/README.md), [jsonrpc::peer](../jsonrpc/peer/README.md);
- a class with the line and the three members.

Not by [jsonrpc::methods](../jsonrpc/methods/README.md), the methods a service answers, nor by an
[http::client](../http/client/README.md), which a `jsonrpc::client` posts through, nor by a class with the same
methods and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{} {}", req::declares<net::jsonrpc::client, net::family::jsonrpc_caller>,
            req::declares<const net::jsonrpc::peer&, net::family::jsonrpc_caller>);
    println("{} {}", req::declares<net::jsonrpc::methods, net::family::jsonrpc_caller>,
            req::declares<net::http::client, net::family::jsonrpc_caller>);
}
```

Output:

```text
true true
false false
```

## See also

- [The families of net](README.md)
- [mixin::jsonrpc_caller](../mixin/jsonrpc_caller/README.md): `notify` for a thread
- [jsonrpc::client::call](../jsonrpc/client/call.md), [jsonrpc::peer::call](../jsonrpc/peer/call.md)
- [req::declares](../../core/req/declares.md)
