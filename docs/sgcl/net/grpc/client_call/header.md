[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::header, async_header

```cpp
expected<grpc::metadata, error> header() const;                       // (1)
async::task<expected<grpc::metadata, error>> async_header() const;    // (2)
```

Waits for the response's head and returns its [metadata](../metadata/README.md): what the handler set with
[context::set_header](../context/set_header.md), the protocol's own fields left out. A head that is the call's end
(Trailers-Only, the server's error before any message) gives the error.

1. Blocks the calling thread: for a thread of the program, never a worker.
2. The same for a task.

## Parameters

None.

## Return value

The metadata; or the call's error when it ended without a head.

## Complexity

Constant, past the wait.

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

async::task<expected<void, net::grpc::error>> tagged(net::grpc::context ctx, hello h,
                                                     async::channel<hello> out) {
    net::grpc::metadata m;
    m.add("server", "eu-1");
    ctx.set_header(m);
    co_await out.send(hello{"hello, " + h.name});
    co_return expected<void, net::grpc::error>();
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<hello, hello>("/demo.Greeter/Hello", tagged);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    println("{}", *call.header()->get("server"));
    call.finish();
    srv.close();
}
```

Output:

```text
eu-1
```

## See also

- [trailer](trailer.md): the metadata of the end
- [sgcl::net::grpc::client_call](README.md)
