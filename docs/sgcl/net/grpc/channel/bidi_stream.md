[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::bidi_stream

```cpp
template<class Req, class Resp>
client_call<Req, Resp> bidi_stream(const string& method, const call_options& o = {}) const;
```

Starts a call where both sides stream at once: the program sends on [requests](../client_call/requests.md) and
receives on [responses](../client_call/responses.md) in any order the protocol of the method has (a chat, a
request answered by a response at a time), closes its side when it is done, and takes the end from
[finish](../client_call/finish.md). The request's body goes beside the response, on its own task: a response may
come before the client's side ends.

It never waits. Over gRPC-Web the call ends at once `unimplemented`.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path |
| `o` | the call's options |

## Return value

The call.

## Complexity

Constant to start; the call is linear in its messages.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

async::task<expected<void, net::grpc::error>> echo_each(net::grpc::context,
                                                        async::channel<hello> in,
                                                        async::channel<hello> out) {
    while (auto m = co_await in.receive()) {
        co_await out.send(hello{"echo " + m->name});
    }
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.bidi_streaming<hello, hello>("/demo.Echo/Chat", echo_each);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.bidi_stream<hello, hello>("/demo.Echo/Chat");
    string words[] = {"ping", "pong"};
    for (auto& word : words) {
        call.requests().send(hello{word}).wait();
        println("{}", call.responses().receive().wait()->name);  // each answered before the next
    }
    call.requests().close();
    println("{}", call.finish().has_value());
    srv.close();
}
```

Output:

```text
echo ping
echo pong
true
```

## See also

- [client_call](../client_call/README.md)
- [server::bidi_streaming](../server/bidi_streaming.md)
- [sgcl::net::grpc::channel](README.md)
