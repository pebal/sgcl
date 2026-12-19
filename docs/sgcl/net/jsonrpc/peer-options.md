[sgcl](../../README.md) › [net](../README.md) › [jsonrpc](README.md) › [peer](peer/README.md) › options

# sgcl::net::jsonrpc::peer::options

```cpp
#include <sgcl/net/jsonrpc/peer.h>   // or <sgcl/net/jsonrpc.h>

namespace sgcl::net::jsonrpc {
    class peer {
    public:
        struct options {
            jsonrpc::framing framing = jsonrpc::framing::content_length;
            jsonrpc::methods methods;
            string cancel_method = string("$/cancelRequest");
            size_t max_message = size_t(64) << 20;
            size_t max_in_flight = 64;
            function<void(const string&)> on_error;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::jsonrpc::peer::options` is how a [peer](peer/README.md) speaks, the argument of [connect](peer/connect.md).

## Member objects

| Member | Description |
|---|---|
| `framing` | over a stream, how messages are cut ([framing](framing.md)); `content_length` by default, LSP's |
| `methods` | what the other side may call; an empty table by default |
| `cancel_method` | the notification sent with `{"id": ...}` when a call is cancelled, and the one taken to cancel a request; `$/cancelRequest` by default (LSP's); empty: none |
| `max_message` | a message past it ends the connection; 64 MB by default |
| `max_in_flight` | the other side's requests to methods that wait ([add_task](methods/add_task.md)) and its batches served at once, a batch counting as one; past it a request is answered at once with the error -32000 "Server busy" (each call of a batch so, a notification dropped) and not served; a batch past the methods' `max_batch` is answered at once and takes no place; the reader never waits for a place, so a method that calls the other side back cannot deadlock. It counts messages, not bytes: what it bounds is up to `max_in_flight` messages of up to `max_message` each, and of batches up to `max_in_flight` times the methods' `batch_concurrency` tasks at once; 64 by default; zero: no limit |
| `on_error` | a method's exception, told with the method's name (the other side's text, its controls escaped) and the exception's `what()` (a constant text for an exception that is no `std::exception`); that request is answered -32603 "Internal error", nothing of the exception sent, and the peer goes on; empty by default: a line on stderr |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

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
    println("{}", client.call("add", encoding::json::array({4, 5})).value().to_string());
}
```

Output:

```text
9
```

A method that throws: the call is answered -32603, `on_error` hears of it, and the peer serves the next call.

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m;
    m.add("boom", [](const encoding::json&) -> expected<encoding::json, net::jsonrpc::error> {
        throw std::runtime_error("out of order");
    });
    m.add("echo", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> { return p; });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto accepted = async::spawn(l.async_accept());
    net::connection near = net::tcp::connect(l.local_endpoint().to_string()).value();
    net::jsonrpc::peer::options o;
    o.methods = m;
    o.on_error = [](const string& what) { println("on_error: {}", what); };
    net::jsonrpc::peer server = net::jsonrpc::peer::connect(accepted.wait().value(), o);
    net::jsonrpc::peer client = net::jsonrpc::peer::connect(near);
    auto r = client.call("boom", encoding::json::array({}));
    if (auto e = net::jsonrpc::error_of(r.error())) {
        println("{} {}", e->code, e->message);
    }
    println("{}", client.call("echo", encoding::json::array({7})).value().to_string());
}
```

Output:

```text
on_error: the method "boom" threw: out of order
-32603 Internal error
[7]
```

## See also

- [connect](peer/connect.md)
