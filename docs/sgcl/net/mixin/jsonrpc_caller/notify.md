[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [jsonrpc_caller](README.md)

# sgcl::net::mixin::jsonrpc_caller\<D\>::notify, async_notify

```cpp
template<class S = D>
auto notify(const string& method, const json& params = json()) const                                   // (1)
    -> std::remove_cvref_t<decltype(std::declval<const S&>().async_notify(method, params).wait())>;
async::task<expected<void, io::error>> async_notify(string method, json params = json()) const;        // (2), D's own
```

A notification: sent to the service, nothing answered. `json` is [encoding::json](../../../encoding/json/README.md).

1. On the calling thread, the provider's: the member's own `async_notify(method, params)` waited for, the writing on
   the scheduler and the thread waiting for it; a member template whose result, `async_notify`'s, is worked out at the
   call (`S` is `D`, never written). It is for a thread of the program's, never for a worker, which would wait
   for itself.
2. For a task, each member's own: [jsonrpc::client](../../jsonrpc/client/README.md)'s posts it, the service's 204 (or
   200) taken; [jsonrpc::peer](../../jsonrpc/peer/README.md)'s writes it on the stream.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the notification |
| `params` | an array or an object; null: none sent |

## Return value

Nothing, or the error: of a client, `net::errc::http_status` and the HTTP client's errors; of a peer, the
connection's end.

## Complexity

A client's, a round trip; a peer's, constant.

## Exceptions

- (1–2) `std::logic_error` when the member is an empty handle (default-constructed); (2) throws it at the call,
  before a task is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

A notification over HTTP:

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
    println("{}", bool(rpc.notify("anything")));
    srv.close();
    serving.wait();
}
```

Output:

```text
true
```

A notification over a stream, read by the other side before the call that follows it:

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

#include <atomic>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m;
    m.add("add", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
        return encoding::json(p[0].as_int(0) + p[1].as_int(0));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto accepted = async::spawn(l.async_accept());
    net::connection near = net::tcp::connect(l.local_endpoint().to_string()).value();
    net::jsonrpc::peer::options o;
    o.methods = m;
    net::jsonrpc::peer server = net::jsonrpc::peer::connect(accepted.wait().value(), o);
    net::jsonrpc::peer client = net::jsonrpc::peer::connect(near);
    std::atomic<int> seen = 0;
    m.add_notification("tick", [&seen](const encoding::json&) { ++seen; });
    client.notify("tick").value();
    // answered after the notification was read
    client.call("add", encoding::json::array({0, 0})).value();
    println("{}", seen.load());
}
```

Output:

```text
1
```

## See also

- [jsonrpc::client::call](../../jsonrpc/client/call.md), [jsonrpc::peer::call](../../jsonrpc/peer/call.md): a call and its result
- [add_notification](../../jsonrpc/methods/add_notification.md): the service's side
- [sgcl::net::mixin::jsonrpc_caller\<D\>](README.md)
