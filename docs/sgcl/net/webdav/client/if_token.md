[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md) › [client](README.md)

# sgcl::net::webdav::client::if_token

```cpp
void if_token(const string& token) const;
```

The token of a lock the calls present from now on (the If header); an empty string: none, no If header. It goes with
every call, to any path, as `(<token>) (Not <DAV:no-lock>)`: the second list always holds (RFC 4918 §10.4.8), so the
token is offered where the lock covers the path and refuses nothing where it does not. A token whose lock ended no
longer refuses anything either: a write after the lock expired goes through, where a server that requires the lock
would have answered 412.

The client keeps the [string](../../../core/string/README.md) itself, shared with every copy of the client: one
atomic store of its word, no copy of its text. A call in progress on another thread while the token changes sends
the old token or the new one, whole. Each request makes its If header of the token it reads.

## Parameters

| Parameter | Description |
|---|---|
| `token` | a lock's token, from [lock](lock.md) |


## Return value

None.

## Complexity

Constant.

## Exceptions

`std::logic_error` on an empty handle (default-constructed): "sgcl::net::webdav::client: an operation on an empty
handle (default-constructed)".

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    // a directory served under /dav on the loopback
    io::mkdir_all("files/docs");
    io::write_file("files/hello.txt", "hello, world");
    net::webdav::server dav("files", {.prefix = "/dav", .allow_anonymous = true});
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::webdav::client c(string::concat("http://", l.local_endpoint().to_string(), "/dav/"));
    string token = c.lock("/hello.txt").value();
    c.if_token(token);
    c.write("/hello.txt", "changed while locked").value();
    c.if_token("");
    println("{}", c.read("/hello.txt").value());
    srv.close();
    serving.wait();
}
```

Output:

```text
changed while locked
```

## See also

- [lock](lock.md)
- [client](README.md)
