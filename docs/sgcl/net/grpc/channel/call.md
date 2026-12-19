[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::call, async_call

```cpp
template<class Req, class Resp>
expected<Resp, error> call(const string& method, const Req& request,                       // (1)
                           const call_options& o = {}) const;
template<class Req, class Resp>
async::task<expected<Resp, error>> async_call(const string& method, const Req& request,    // (2)
                                              const call_options& o = {}) const;
```

Makes a unary call: the request sent to the method, its one response or the call's [error](../error/README.md), as
Go's `ClientConn.Invoke` under a stub's method. `Req` and `Resp` are named: types with `describe` for
[protobuf](../../../encoding/protobuf/README.md), or `vector<byte>` for a message as it is.

1. Blocks the calling thread until the end: for a thread of the program, never a worker.
2. The same for a task.

The response's metadata are not given: a unary method's head and trailer are read through
[server_stream](server_stream.md), which makes the same exchange.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path, `/package.Service/Method` |
| `request` | the request |
| `o` | the call's timeout, stop, metadata, compression |

## Return value

The response; or the error: the server's status, `deadline_exceeded`, `cancelled` (the stop, the channel's close),
`unavailable` (the server not reached, the connection lost), `resource_exhausted` (a message over a limit),
`internal` (a response that does not decode, none, or more than one).

## Complexity

Linear in the messages; one exchange on a connection of the channel's, dialed when there is none.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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

async::task<> ask(net::grpc::channel ch) {
    auto r = co_await ch.async_call<hello, hello>("/demo.Greeter/Hello", {"Bob"});
    println("{}", r->name);
}

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    async::spawn(ask(ch)).wait();
    println("{}", ch.call<hello, hello>("/demo.Greeter/Nope", {"Ann"}).error().message());
    srv.close();
}
```

Output:

```text
hello, Ann
hello, Bob
UNIMPLEMENTED: unknown method /demo.Greeter/Nope
```

## See also

- [server_stream](server_stream.md), [client_stream](client_stream.md), [bidi_stream](bidi_stream.md): the streaming calls
- [call_options](../call_options.md)
- [sgcl::net::grpc::channel](README.md)
