[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::shutdown, async_shutdown

```cpp
void shutdown() const;                            // (1), from net::mixin::server
async::task<> async_shutdown() const noexcept;    // (2)
```

Stops serving gracefully: the listeners of [serve](serve.md) closed, the idle connections closed, the calls in
progress let finish (HTTP/2's GOAWAY: no new call on the connections), and returns when they have. A limit on it is
the program's: `co_await async::with_timeout(srv.async_shutdown(), 10s)`
([with_timeout](../../../async/with_timeout.md)), then [close](close.md). For a server mounted in an HTTP server of
the program's, that server's shutdown.

1. Blocks the calling thread, a thread of the program's, never a worker.
2. The same for a task.

(1) comes from [net::mixin::server](../../mixin/server/shutdown.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the calls in progress, past their end.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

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

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.shutdown();
    println("{}", serving.wait().has_value());
    auto after = ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    println("{}", net::grpc::to_string(after.error().code()));
}
```

Output:

```text
hello, Ann
false
UNAVAILABLE
```

A task that shuts the server down within a limit, then closes it:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> stop(net::grpc::server srv) {
    auto done = co_await async::with_timeout(srv.async_shutdown(), 5s);
    if (!done) {
        srv.close();
    }
    println("{}", done.has_value());
}

int main() {
    net::grpc::server srv;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    async::spawn(stop(srv)).wait();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
true
```

## See also

- [close](close.md): at once
- [sgcl::net::grpc::server](README.md)
