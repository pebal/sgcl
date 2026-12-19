[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::watch_health

```cpp
#include <sgcl/net/grpc/health.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    async::channel<health_status> watch_health(const channel& ch, const string& service = "",
                                               const call_options& o = {});
}
```

Watches the serving status of a service through the server's health service (`grpc.health.v1.Health/Watch`): the
status now at once, then each change, received on the channel returned. The watch ends, and closes the channel, when
the call does: the options' stop, the server gone, an error. Closing the channel from the program's side ends the
watch at the next status. For a service the server does not know, Watch says `service_unknown`, and goes on: the
service may be set later.

It never waits: the call runs on the scheduler, the program waits on the channel.

## Parameters

| Parameter | Description |
|---|---|
| `ch` | the channel to the server |
| `service` | the service's name, `""` for the server |
| `o` | the call's options: its stop ends the watch |

## Return value

The channel of the statuses, closed at the end of the watch.

## Complexity

One call, a message per change.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::grpc::server srv({.health = true});
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    async::stop_source stop;
    auto statuses = net::grpc::watch_health(ch, "db", {.stop = stop.token()});
    println("{}", int(*statuses.receive().wait()));
    srv.set_serving_status("db", net::grpc::health_status::serving);
    println("{}", int(*statuses.receive().wait()));
    stop.request_stop();
    println("{}", statuses.receive().wait().has_value());
    srv.close();
}
```

Output:

```text
3
1
false
```

## See also

- [check_health](check_health.md): the status asked once
- [health_status](health_status.md)
- [sgcl::net::grpc](README.md)
