[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::health_status

```cpp
#include <sgcl/net/grpc/health.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    enum class health_status : int32_t {
        unknown = 0, serving = 1, not_serving = 2, service_unknown = 3
    };
}
```

`sgcl::net::grpc::health_status` is the serving status of gRPC's health checking protocol (`grpc.health.v1`,
`HealthCheckResponse.ServingStatus`): what a server with the health service ([server::options](server-options.md)
`health`) says of itself as a whole (the service `""`) and of each service the program names in
[set_serving_status](server/set_serving_status.md), and what [check_health](check_health.md) and
[watch_health](watch_health.md) read. Load balancers and Kubernetes' gRPC probes ask it.

| Value | Description |
|---|---|
| `unknown` | the status is not known |
| `serving` | the service takes calls |
| `not_serving` | the service is up and takes none (draining, its dependencies down) |
| `service_unknown` | the answer of Watch for a service the server does not know (Check answers it `not_found`) |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::grpc::server srv({.health = true});
    srv.set_serving_status("billing", net::grpc::health_status::not_serving);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", *net::grpc::check_health(ch) == net::grpc::health_status::serving);
    println("{}", *net::grpc::check_health(ch, "billing") == net::grpc::health_status::not_serving);
    println("{}", net::grpc::check_health(ch, "audit").error().message());
    srv.close();
}
```

Output:

```text
true
true
NOT_FOUND: unknown service audit
```

## See also

- [check_health](check_health.md), [watch_health](watch_health.md): the client's side
- [server::set_serving_status](server/set_serving_status.md): the server's
- [sgcl::net::grpc](README.md)
