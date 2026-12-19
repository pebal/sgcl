[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::path

```cpp
string path() const;
```

Returns the path of a unix socket, the one [unix_domain::connect](../unix_domain/connect.md) dialed or the
listener's of an accepted connection; empty for TCP and for a pair in memory, whose ends have
[endpoints](local_endpoint.md) or nothing.

## Parameters

None.

## Return value

The path, or an empty string.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::listener l = net::unix_domain::listen("app.sock");
    net::connection client = net::unix_domain::connect("app.sock");
    net::connection server = l.accept();
    println("{} {}", client.path(), server.path());
    println("{}", client.local_endpoint().is_valid());
    if (auto done = client.close(); !done) println("{}", done.error().message());
    if (auto done = server.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
app.sock app.sock
false
```

## See also

- [local_endpoint](local_endpoint.md), [remote_endpoint](remote_endpoint.md): the addresses of a TCP connection
- [unix_domain](../unix_domain/README.md): stream sockets in the file system
- [sgcl::net::connection](README.md)
