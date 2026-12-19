[sgcl](../../README.md) › [net](../README.md) › [webdav](README.md)

# sgcl::net::webdav::server_options

```cpp
#include <sgcl/net/webdav/server.h>   // or <sgcl/net/webdav.h>

namespace sgcl::net::webdav {
    struct server_options {
        string prefix;
        bool read_only = false;
        size_t max_body = size_t(1) << 30;
        size_t max_xml_body = size_t(1) << 20;
        function<bool(const http::request&)> authorize;
        function<string(const http::request&)> principal;
        uint64_t max_copy_bytes = uint64_t(1) << 30;
        size_t max_copy_entries = 100000;
        size_t max_property_bytes = size_t(16) << 20;
        size_t max_locks_per_client = 1024;
        size_t max_property_bytes_per_client = (size_t(16) << 20) / 10;
        bool allow_anonymous = false;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::webdav::server_options` is how a [server](server/README.md) serves its directory: where, to whom, whose
the locks are, and what one request may make. A server with neither `authorize` nor `allow_anonymous` set serves no
one: every request is answered 401.

## Member objects

| Member | Description |
|---|---|
| `prefix` | the URL path the root is served under ("/dav"); empty by default: "/" |
| `read_only` | only OPTIONS, GET, HEAD and PROPFIND; the rest 403; false by default. It decides what a request may do, never who is served: without `authorize` a read-only server too answers every request 401 unless `allow_anonymous` |
| `max_body` | the largest PUT taken; past it 413; 1 GiB by default |
| `max_xml_body` | the largest body of an XML method (PROPFIND, PROPPATCH, LOCK; and MKCOL's, which it refuses with 415): such a body is held and parsed whole, so past it 413, by its Content-Length before a byte is read, a chunked one read no further than it; 1 MiB by default (Apache's `LimitXMLRequestBody`) |
| `authorize` | each request checked (its Authorization); a refusal 401 with a Basic challenge; empty by default: no request served, every one answered so, unless `allow_anonymous`. It may capture what holds the server (an object of the program keeping the handle): the server keeps it in its state, and the cycle through it is collected |
| `principal` | who sends the request, the user `authorize` let in: a lock is its taker's, another principal's request with its token is refused (403) and does not see the token in `lockdiscovery`; empty by default: every request the same principal. Its answer is also the client whose share of the locks a LOCK counts in (`max_locks_per_client`). It may capture what holds the server, as `authorize` may: the cycle is collected |
| `max_copy_bytes` | the bytes of the files one COPY may make, measured before anything is made; past them 507 and nothing made; 1 GiB by default; 0: every COPY with a byte to copy 507 |
| `max_copy_entries` | the files and collections one COPY may make; past them 507 and nothing made; 100 000 by default; 0: every COPY 507 |
| `max_property_bytes` | the dead properties' bytes (names and values) the server keeps in memory, over every resource; a PROPPATCH or a COPY that would pass them 507; 16 MiB by default (a resource holds at most 256 of them); 0: no dead property kept (every PROPPATCH that sets one 507) |
| `max_locks_per_client` | the locks one client holds at once, a share of the server's table of 65 536: past it that client's LOCK is 507, as past the table's bound, while other clients go on locking; a refresh adds nothing, an UNLOCK or an expiry gives the place back. The client is `principal`'s answer where it gives one, else [request::authenticated_user](../http/request/authenticated_user.md) where an authentication middleware set one, else the remote address as the request carries it (an IPv4-mapped address as its IPv4 address), after [real_ip](../http/real_ip/README.md) where the program uses it: behind a proxy without `real_ip` every client is the proxy, one share. 0 counts as 1. 1024 by default, a 64th of the table. What the share does not catch: a client that can choose its identity — many IPv4 addresses, the addresses of an IPv6 /64 (each its own client), or a `principal` that reads input nobody checked (set it after `authorize`). 64 such identities of 1024 locks fill the table, and every LOCK is then 507 until their locks expire, up to a week; the memory (about 27 MB at the bound) and the work of an operation stay bounded. The share holds while a client's key is its address or a checked identity; lifting the limit would take keying an IPv6 address by its /64 and a `principal` only after `authorize` |
| `max_property_bytes_per_client` | the dead properties' bytes one client holds, a share of `max_property_bytes`: a PROPPATCH or a COPY of that client that would pass it is 507, nothing set or made, as past `max_property_bytes`, while other clients go on setting theirs. A property counts for the client that set it, or that made it by a COPY (a copy is its COPY's client's, never its source's), until another client sets it (then that client's), it is removed or its resource goes (a DELETE, a MOVE or COPY over it); a MOVE keeps its client. The client is the one `max_locks_per_client` counts, and the share protects it as far as that one does. A client's row in the table of the shares costs 80 bytes while it holds a property, 160 with a key past 22 bytes (a name past 64 bytes is kept as its SHA-256: a key of at most 67 bytes); a property refers to its row and keeps no copy of the key ([server](server/README.md#how-it-works)). A tenth of `max_property_bytes` by default (1 677 721 bytes of 16 MiB); 0: none, `max_property_bytes` alone; a share at or past `max_property_bytes` is that bound alone |
| `allow_anonymous` | whether a server without `authorize` serves anyone: false by default, so that every request, a read one too, is answered 401 with `authorize`'s Basic challenge (`WWW-Authenticate: Basic realm="WebDAV"`) before its body is read or the tree is touched: nothing is written, removed or locked; true serves every request that reaches the server, which is then open to whoever can reach its address (a program's own on the loopback, a tree meant for anyone). With `authorize` set it changes nothing |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("public");
    io::write_file("public/readme.txt", "read me");
    net::webdav::server dav("public", {.prefix = "/pub", .read_only = true, .allow_anonymous = true});
    net::http::server srv;
    srv.route("/pub/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::webdav::client c(string::concat("http://", l.local_endpoint().to_string(), "/pub/"));
    println("{}", c.read("/readme.txt").value());
    println("{}", c.write("/x.txt", "x").error().code() == std::errc::permission_denied);
    srv.close();
    serving.wait();
}
```

Output:

```text
read me
true
```

A lock is its taker's: the principal is the user of the request's Basic credentials, read once `authorize` let
them in, so that Bob cannot write through Alice's lock, even with its token.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("shared");
    io::write_file("shared/plan.txt", "v1");
    net::webdav::server_options o;
    o.prefix = "/dav";
    o.authorize = [](const net::http::request& r) {
        auto c = r.basic_auth();
        if (!c) {
            return false;
        }
        return (c->user.as_string_view() == "alice" && c->password.as_string_view() == "a") ||
               (c->user.as_string_view() == "bob" && c->password.as_string_view() == "b");
    };
    o.principal = [](const net::http::request& r) { return r.basic_auth()->user; };  // after authorize
    net::webdav::server dav("shared", o);
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("http://", l.local_endpoint().to_string(), "/dav/");
    net::webdav::client alice(url, {.user = "alice", .password = "a"});
    net::webdav::client bob(url, {.user = "bob", .password = "b"});
    string token = alice.lock("/plan.txt").value();
    println("{}", bob.write("/plan.txt", "v2").error().code() == std::errc::device_or_resource_busy);
    bob.if_token(token);
    println("{}", bob.write("/plan.txt", "v2").error().code() == std::errc::permission_denied);
    alice.if_token(token);
    println("{}", bool(alice.write("/plan.txt", "v2")));
    srv.close();
    serving.wait();
}
```

Output:

```text
true
true
true
```

A client's share of the locks, here one: Alice's second lock is refused (507, `ENOSPC` to the client), while Bob,
another principal, still locks.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("shared");
    io::write_file("shared/a.txt", "a");
    io::write_file("shared/b.txt", "b");
    net::webdav::server_options o;
    o.prefix = "/dav";
    o.authorize = [](const net::http::request& r) {
        auto c = r.basic_auth();
        if (!c) {
            return false;
        }
        return (c->user.as_string_view() == "alice" && c->password.as_string_view() == "a") ||
               (c->user.as_string_view() == "bob" && c->password.as_string_view() == "b");
    };
    // after authorize: the credentials are there and checked
    o.principal = [](const net::http::request& r) { return r.basic_auth()->user; };
    o.max_locks_per_client = 1;
    net::webdav::server dav("shared", o);
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("http://", l.local_endpoint().to_string(), "/dav/");
    net::webdav::client alice(url, {.user = "alice", .password = "a"});
    net::webdav::client bob(url, {.user = "bob", .password = "b"});
    println("{}", bool(alice.lock("/a.txt")));
    println("{}", alice.lock("/b.txt").error().code() == std::errc::no_space_on_device);
    println("{}", bool(bob.lock("/b.txt")));
    srv.close();
    serving.wait();
}
```

Output:

```text
true
true
true
```

## See also

- [server](server/README.md)
