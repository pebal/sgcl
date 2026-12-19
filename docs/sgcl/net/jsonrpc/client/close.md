[sgcl](../../../README.md) › [net](../../README.md) › [jsonrpc](../README.md) › [client](README.md)

# sgcl::net::jsonrpc::client::close

```cpp
void close() const;
```

Ends the client's work, for this handle and every copy:

- its copy of the HTTP client's [credentials](../../http/credentials.md) is zeroed, and the protection spaces the
  client's pool kept for them after a 401 are dropped;
- an HTTP client the handle made, by the constructor that takes no client, is closed whole by
  [http::client::close](../../http/client/close.md), and a call in flight ends with `io::errc::closed`;
- an HTTP client the program gave stays the program's: its idle connections are closed and it stays usable. A call in
  flight through it ends with its request, and the program closes that client itself.

A call after it (`call`, `notify`, `batch` and their async forms) answers an `io::error` of `io::errc::closed` before a
request goes. A second call does nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections of the HTTP client's pool and in its protection spaces.

## Exceptions

`std::logic_error` when the handle holds no client.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>

using namespace sgcl;

int main() {
    net::jsonrpc::client rpc("http://127.0.0.1:1/rpc");  // an HTTP client of its own
    rpc.close();
    println("{}", rpc.call("sum").error().code() == io::errc::closed);

    net::http::client web;
    net::jsonrpc::client shared("http://127.0.0.1:1/rpc", web);  // the program's: it stays open
    shared.close();
    println("{}", web.get("http://127.0.0.1:1/").error().code() == io::errc::closed);
}
```

Output:

```text
true
false
```

## See also

- [http::client::close](../../http/client/close.md)
- [sgcl::net::jsonrpc::client](README.md)
