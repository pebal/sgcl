[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server](README.md)

# sgcl::net::ssh::server::close

```cpp
void close() const;
```

At once: every listener and connection closed, the sessions' reads and writes in progress ended, every session's
[stop](../server_session/stop.md) stopped; `serve` returns `net::errc::server_closed`.

A connection accepted but not yet started when `close` begins is closed without a greeting (no version line).

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections.

## Exceptions

`std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be started
([async: The rules](../../../async/README.md#the-rules), 5): it comes after every listener is closed and every
connection ended, each woken task queued for the workers' next start.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) { s.output().write("ran " + s.command()); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    srv.close();
    println("{}", c.wait().has_value());
}
```

Output:

```text
false
```

## See also

- [shutdown](shutdown.md)
- [sgcl::net::ssh::server](README.md)
