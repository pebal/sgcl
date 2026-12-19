[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::context

```cpp
#include <sgcl/net/grpc/server.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class context;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::context` is what a handler of a [server](../server/README.md) gets with its call, the first
argument of every handler: the [method](method.md), the request's [metadata](metadata.md), a [stop](stop.md) token
stopped at the call's [deadline](deadline.md), when the client cancels it and when the server closes, the
[peer](peer.md) and the HTTP [request](request.md) under the call; and what the handler sends back beside its
messages: the metadata of the response's head and of its trailer, and its compression. Go's `context.Context` of a
handler, with the parts of the `grpc` package that read and write a call's metadata.

## Rules

- A handle of one word: a copy is the same call, and a task the handler starts may take one. Past the call's end
  what it sets is dropped.
- A context made by the default constructor holds none (`!ctx`), nor does a copy of one, nor one moved from it (a
  move copies the word): `operator bool` works on it, and every other operation throws `std::logic_error` at the
  call.
- The stop token is the one to wait on: a call stopped after its deadline passed ends with `deadline_exceeded`
  whatever its handler returns after the stop (a call whose status went out before the deadline keeps it), and what
  the handler sends after that is dropped, but the handler itself runs on until it returns.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](context.md) | a handle that holds no call; a copy |

#### Observers

| Function | Description |
|---|---|
| [method](method.md) | the path of the method |
| [metadata](metadata.md) | the metadata of the request |
| [stop](stop.md) | stopped at the deadline, a cancel, the server's close |
| [deadline](deadline.md) | the call's deadline |
| [peer](peer.md) | the client's address and port |
| [request](request.md) | the HTTP request under the call |
| [operator bool](operator_bool.md) | checks whether the handle holds a call |

#### Modifiers

| Function | Description |
|---|---|
| [set_header](set_header.md) | the metadata sent with the response's head |
| [set_trailer](set_trailer.md) | the metadata sent with the status |
| [set_compress](set_compress.md) | the responses gzip'd |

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

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        string who = ctx.metadata().get("user").value_or("someone");
        bool timed = ctx.deadline() != time_point();
        return hello{who + " asked " + ctx.method() + (timed ? " with a deadline" : "")};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    net::grpc::call_options o;
    o.timeout = 5s;
    o.metadata.add("user", "ann");
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}, o)->name);
    srv.close();
}
```

Output:

```text
ann asked /demo.Greeter/Hello with a deadline
```

## See also

- [server](../server/README.md): the handlers
- [call_options](../call_options.md): what the client sets
- [sgcl::net::grpc](../README.md)
