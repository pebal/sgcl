[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::check_health, async_check_health

```cpp
#include <sgcl/net/grpc/health.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    expected<health_status, error> check_health(const channel& ch,                                          // (1)
                                                const string& service = "",
                                                const call_options& o = {});
    async::task<expected<health_status, error>> async_check_health(const channel& ch,                       // (2)
                                                                   const string& service = "",
                                                                   const call_options& o = {}) noexcept;
}
```

Asks the server's health service (`grpc.health.v1.Health/Check`) for the serving status of a service, `""` for the
server as a whole: what a load balancer's probe and Kubernetes' `grpc` probe ask.

1. Blocks the calling thread until the answer: for a thread of the program, never a worker.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `ch` | the channel to the server |
| `service` | the service's name, `""` for the server |
| `o` | the call's options: its timeout, its stop |

## Return value

The [health_status](health_status.md); or the error: `not_found` for a service the server does not know,
`unimplemented` for a server without the health service, and a call's errors.

## Complexity

One call.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> probe(net::grpc::channel ch) {
    auto s = co_await net::grpc::async_check_health(ch);
    println("{}", s && *s == net::grpc::health_status::serving ? "SERVING" : "down");
}

int main() {
    net::grpc::server srv({.health = true});
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    async::spawn(probe(ch)).wait();
    srv.set_serving_status("", net::grpc::health_status::not_serving);
    println("{}", *net::grpc::check_health(ch) == net::grpc::health_status::not_serving);
    srv.close();
}
```

Output:

```text
SERVING
true
```

## See also

- [watch_health](watch_health.md): the status as it changes
- [server::set_serving_status](server/set_serving_status.md): the server's side
- [sgcl::net::grpc](README.md)
