[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md) › [client](README.md)

# sgcl::net::webdav::client::close

```cpp
void close() const;
```

Ends the client's work, for this handle and every copy:

- the Basic credential the client made of its [options](../client_options.md) is zeroed, at once or by the request
  using it on another thread as that request ends;
- its copy of the HTTP client's [credentials](../../http/credentials.md) is zeroed, and the protection spaces the
  client's pool kept for them after a 401 are dropped;
- an HTTP client the handle made, by the constructor that takes no client, is closed whole by
  [http::client::close](../../http/client/close.md), and a call in flight ends with `io::errc::closed`;
- an HTTP client the program gave stays the program's: its idle connections are closed and it stays usable. A call in
  flight through it ends with its request, and the program closes that client itself.

A call after it answers an `io::error` of `io::errc::closed` before a request goes. A second call does nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections of the HTTP client's pool and in its protection spaces.

## Exceptions

`std::logic_error` when the handle holds no client (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/webdav.h>

using namespace sgcl;

int main() {
    net::webdav::client dav("http://127.0.0.1:1/dav/", {.user = "alice", .password = "secret"});
    dav.close();  // the Basic credential zeroed, the client's own HTTP client closed
    println("{}", dav.read("/a.txt").error().code() == io::errc::closed);
}
```

Output:

```text
true
```

## See also

- [http::client::close](../../http/client/close.md)
- [sgcl::net::webdav::client](README.md)
