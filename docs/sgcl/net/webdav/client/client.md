[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md) › [client](README.md)

# sgcl::net::webdav::client::client

```cpp
client() noexcept;                                                               // (1)
explicit client(string_view url, const client_options& o = {});                  // (2)
client(string_view url, const http::client& h, const client_options& o = {});    // (3)
client(const client& other) noexcept;                                            // (4)
```

1. No client: `operator bool` is false and `==` works; every other operation throws `std::logic_error` at the call
   ("sgcl::net::webdav::client: an operation on an empty handle (default-constructed)"), an async form before its
   task is made.
2. A client of the URL ("https://files.example.com/dav/"), its user and password the credentials when the
   [options](../client_options.md) have none. The credentials are taken out of the URL the requests go to, up to the
   authority's last `@` (a password may hold a raw `@`), whether the URL's or the options' are used. An error quotes
   the URL without its user and password. A URL that parses with a host loses exactly the user, the password and the
   `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
   `https://joe:s3cret@example.com/` reads `https://example.com/`; an `@` of its path, query or fragment stays. A
   text that does not parse, or parses without a host, loses everything from after the scheme's `://` (from its
   start without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error
   drops what the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as
   a path, `http://u://x:pw@host/`, is shown whole, the password in it. The URL is read at the call, a
   [string_view](../../../core/aliases.md); the client keeps its own copy of the base and the path. Its HTTP client is
   the handle's own: [close](close.md) closes it.
3. The same through the program's HTTP client (its TLS, proxy and timeouts): its settings are taken now, its
   credentials among them, and [close](close.md) ends the handle's use of it, the program's client staying open.
4. The same client as `other`: a copy of its word, sharing the HTTP client and the lock token.

## Parameters

| Parameter | Description |
|---|---|
| `url` | the root's URL |
| `o` | the credentials |
| `h` | the HTTP client |
| `other` | the handle copied |


## Return value

None.

## Complexity

Constant.

## Exceptions

None.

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
    net::webdav::client other(string::concat("http://", l.local_endpoint().to_string(), "/dav/"), net::http::client());
    println("{}", other.read("/hello.txt").value());
    srv.close();
    serving.wait();
}
```

Output:

```text
hello, world
```

## See also

- [list](list.md)
- [client](README.md)
