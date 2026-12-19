[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [context](README.md)

# sgcl::net::grpc::context::stop

```cpp
async::stop_token stop() const;
```

Returns the call's stop token, Go's `ctx.Done()`: stopped when the call's deadline passes (`grpc-timeout`), when the
client cancels it (its HTTP/2 stream reset) or goes, and when the server closes. A handler that waits takes it into its
waits, or looks at it between its steps, and gives up the work nobody will receive. A call stopped after its deadline
passed ends with `deadline_exceeded` whatever the handler returns after the stop; what the handler sends after that is
dropped.

## Parameters

None.

## Return value

The token.

## Complexity

Constant.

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
using namespace std::chrono_literals;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

async::task<expected<hello, net::grpc::error>> patient(net::grpc::context ctx, hello h,
                                                      async::channel<string> said) {
    bool stopped = false;
    co_await async::select(ctx.stop().on_stop([&] { stopped = true; }),
                           async::timeout(10s, [] {}));
    co_await said.send(stopped ? "the handler stopped at the deadline" : "it waited it out");
    co_return hello{h.name};
}

int main() {
    async::channel<string> said(1);
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [said](net::grpc::context ctx, hello h) {
        return patient(ctx, h, said);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto r = ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}, {.timeout = 100ms});
    println("{}", net::grpc::to_string(r.error().code()));
    println("{}", *said.receive().wait());
    srv.close();
}
```

Output:

```text
DEADLINE_EXCEEDED
the handler stopped at the deadline
```

## See also

- [deadline](deadline.md): the point itself
- [async::stop_token](../../../async/stop_token/README.md)
- [sgcl::net::grpc::context](README.md)
