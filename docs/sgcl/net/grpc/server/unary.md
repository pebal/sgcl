[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::unary

```cpp
template<class Req, class Resp, class F>
void unary(const string& method, F f) const;
```

Serves a unary method: each call's one request decoded and given to `f(context, Req)`, whose response goes back
with the status OK, or whose [error](../error/README.md) ends the call. `f` returns `expected<Resp, error>` (or
`Resp`), or a task of it when it waits; it runs on the scheduler, a call per task. A method served before is
replaced. A call whose request does not decode ends `internal` before `f` is called; one with no request, or two,
the same.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the method's path, `/package.Service/Method` |
| `f` | the handler: `(context, Req)` |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `invalid_argument` for a path that does not begin with `/`.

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

async::task<expected<hello, net::grpc::error>> greet_later(net::grpc::context, hello h) {
    co_await async::yield();  // a handler that waits is a task
    co_return hello{"later, " + h.name};
}

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    srv.unary<hello, hello>("/demo.Greeter/Later", greet_later);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    println("{}", ch.call<hello, hello>("/demo.Greeter/Later", {"Bob"})->name);
    srv.close();
}
```

Output:

```text
hello, Ann
later, Bob
```

## See also

- [server_streaming](server_streaming.md), [client_streaming](client_streaming.md), [bidi_streaming](bidi_streaming.md)
- [channel::call](../channel/call.md): the client's side
- [sgcl::net::grpc::server](README.md)
