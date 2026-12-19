[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::set_serving_status

```cpp
void set_serving_status(const string& service, health_status s) const;
```

Sets what the health service says of a service, `""` for the server as a whole: [check_health](../check_health.md)
reads it, and every [watch_health](../watch_health.md) of the service is sent the change. A server going down sets
its `""` to `not_serving` first, so that a balancer stops sending it calls before it closes.

## Parameters

| Parameter | Description |
|---|---|
| `service` | the service's name, `""` for the server |
| `s` | the [health_status](../health_status.md) |

## Return value

None.

## Complexity

Linear in the services named.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::grpc::server srv({.health = true});
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", int(*net::grpc::check_health(ch)));
    srv.set_serving_status("", net::grpc::health_status::not_serving);
    println("{}", int(*net::grpc::check_health(ch)));
    srv.close();
}
```

Output:

```text
1
2
```

## See also

- [health_status](../health_status.md)
- [sgcl::net::grpc::server](README.md)
