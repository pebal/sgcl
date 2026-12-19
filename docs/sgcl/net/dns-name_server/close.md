[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::close

```cpp
void close() const;
```

At once: every socket, listener and connection closed, the HTTP servers of [serve_https](serve_https.md)
closed, the transfers and the secondaries' timers stopped, and the questions waiting on an upstream (forwarded or
iterative) cancelled: their sockets closed, each ends now, unanswered, not at its upstream's timeout. A second close does
nothing; a serve after it returns `net::errc::server_closed` at once. [shutdown](shutdown.md) lets those questions
finish instead.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections.

## Exceptions

`std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be started
([async: The rules](../../async/README.md#the-rules), 5): it comes after every socket and listener and the HTTP
servers of [serve_https](serve_https.md) are closed, the upstream questions and the transfers cancelled, the
secondaries stopped and every connection being answered closed, each woken task queued for the workers' next start.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.close();
    ns.close();
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    println("{}", ns.serve(u).error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [shutdown](shutdown.md): gracefully
- [sgcl::net::dns::name_server](README.md)
