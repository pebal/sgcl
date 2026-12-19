[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [reverse_proxy](README.md)

# sgcl::net::http::reverse_proxy::close

```cpp
void close() const;
```

Stops the active health checks and closes the idle connections of the client to the backends. Requests still go
through the proxy (a new connection made as needed); a backend's health stays as the last check left it. A second
close does nothing more. A proxy dropped without `close()` stops its checks too, once the collector has freed it:
they hold it by a weak pointer, and their first wake after that collection finds it gone
([How it works](README.md#how-it-works)); after `close()` no check starts, without waiting for a collection.

It also ends the proxy's work with the [credentials](../credentials.md) of its client: their bytes are zeroed and
freed at once, or by an exchange copying them on another thread as that copy ends, and the protection spaces the
client's pool kept for them after a backend's 401 (each with a copy of the password) are dropped and zeroed. A request
through the proxy after it goes without them, so a backend that asks for them answers 401. A client of the program
that shares the pool and holds the same credentials answers its next 401 again: one more round trip.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the idle connections and in the protection spaces of the client's pool (256 at most).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

using namespace std::chrono_literals;

int main() {
    net::http::test_server backend([](net::http::request r, net::http::response_writer w) {
        w.write(r.url().path() == "/health" ? "fine" : "page\n");
    });
    net::http::reverse_proxy::options o;
    o.health_path = "/health";
    o.health_interval = 50ms;
    net::http::reverse_proxy proxy(backend.url(), o);
    proxy.close();
    net::http::response_recorder rec;
    proxy(net::http::test_request("GET", "/"), rec.writer()).wait();
    print("{}", rec.body());
}
```

Output:

```text
page
```

## See also

- [options](../reverse_proxy-options.md): the health checks
- [sgcl::net::http::reverse_proxy](README.md)
