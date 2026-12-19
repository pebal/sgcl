[sgcl](../../../README.md) › [net](../../README.md) › [jsonrpc](../README.md)

# sgcl::net::jsonrpc::client

```cpp
#include <sgcl/net/jsonrpc/client.h>   // or <sgcl/net/jsonrpc.h>

namespace sgcl::net::jsonrpc {
    class client
    : public mixin::jsonrpc_caller<client> {
    public:
        using families = sgcl::families<net::family::jsonrpc_caller>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::jsonrpc::client` calls a JSON-RPC service over HTTP: each call a POST of `application/json` to the URL,
its response the reply; a batch one POST of all of them. Through an [http::client](../../http/client/README.md):
its pool, TLS and timeouts.

## Rules

- A handle of one word: copies share the HTTP client.
- [close](close.md) ends the work for every copy: an HTTP client the handle made is closed with it; one the program
  gave stays the program's to close, its idle connections closed and its calls in flight left to end with their
  requests.
- A client made by the default constructor holds none (`!rpc`), nor does a copy of one, nor one moved from it (a
  move copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at
  the call, an async form before its task is made.
- An HTTP status other than 200 (204 for notifications) is `net::errc::http_status`, its path the status. An error
  quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the password
  and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
  `https://joe:s3cret@example.com/` reads `https://example.com/`; an `@` of its path, query or fragment stays. A
  text that does not parse, or parses without a host, loses everything from after the scheme's `://` (from its start
  without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error drops what
  the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as a path,
  `http://u://x:pw@host/`, is shown whole, the password in it.
- A client takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::jsonrpc::client>`, compared by identity.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | a client of a URL |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another client |
| [call, async_call](call.md) | a call and its result |
| [batch, async_batch](batch.md) | several in one POST |
| [close](close.md) | ends the client's work for every copy |
| [operator bool](operator_bool.md) | whether the handle holds a client |
| [operator==](operator_cmp.md) | whether two handles are the same client |

#### From net::mixin::jsonrpc_caller

[mixin::jsonrpc_caller](../../mixin/jsonrpc_caller/README.md): the form of notify for a thread, over the client's own
`async_notify`; the client declares the family of the callers ([family::jsonrpc_caller](../../family/jsonrpc_caller.md))
in its own line.

| Function | Description |
|---|---|
| [notify, async_notify](../../mixin/jsonrpc_caller/notify.md) | a notification, posted, the 204 (or 200) taken: `notify` the provider's, `async_notify` the client's own |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m;
    m.add("add", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
        return encoding::json(p[0].as_int(0) + p[1].as_int(0));
    });
    net::http::server srv;
    srv.route("POST /rpc", [m](net::http::request r, net::http::response_writer w) {
        return m.async_serve(r, w);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::jsonrpc::client rpc(string::concat("http://", l.local_endpoint().to_string(), "/rpc"));
    println("{}", rpc.call("add", encoding::json::array({1, 2})).value().to_string());
    srv.close();
    serving.wait();
}
```

Output:

```text
3
```

## See also

- [async_serve](../methods/async_serve.md)
- [peer](../peer/README.md)
- [mixin::jsonrpc_caller](../../mixin/jsonrpc_caller/README.md): the family of the callers
