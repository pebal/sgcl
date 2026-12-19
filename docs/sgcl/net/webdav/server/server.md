[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md) › [server](README.md)

# sgcl::net::webdav::server::server

```cpp
server() noexcept;                                                    // (1)
explicit server(string_view root, const server_options& o = {});      // (2)
explicit server(const io::fs& tree, const server_options& o = {});    // (3)
server(const server& other) noexcept;                                 // (4)
```

1. No server: `operator bool` is false and `==` works; every other operation throws `std::logic_error` at the call
   ("sgcl::net::webdav::server: an operation on an empty handle (default-constructed)").
2. A server of the directory: [io::dir_fs](../../../io/dir_fs.md)`(root)`, the server's own, whose descriptor
   [close](close.md) gives back; a directory that is not there answers every request with its error. A relative
   root (`"."`) is taken from the current directory when the server is made; `"/"` serves the whole file system
   (`read_only` keeps it from being changed: a PUT is then 403); a root with an embedded NUL names no directory
   (io refuses it, `invalid_path`), and its server answers every request that reaches the tree with 500, creating
   nothing. On a [simulated disk](../../../io/simulated_disk/README.md), which refuses `io::dir_fs` with `ENOTSUP`,
   a request that reaches the tree is answered 500, and a run of [sgcl::sim](../../../sim/README.md) fails
   (`failure_kind::escape`).
3. A server of any tree ([io::fs](../../../io/fs/README.md)): a [memory_fs](../../../io/memory_fs.md), an
   [overlay](../../../io/overlay.md), a [mapped_fs](../../../io/mapped_fs.md) that maps a path per user (the options'
   `authorize` decides on the request, the mapped_fs on each name). Its paths are resolved within it, and the calls on
   it then follow no link. The tree stays the program's: [close](close.md) leaves it open.
4. The same server as `other`: a copy of its word, sharing the tree and the locks.

## Parameters

| Parameter | Description |
|---|---|
| `root` | the directory served |
| `tree` | the tree served |
| `o` | the prefix, read only, the limits of a request, the authorization and the principal, a client's share of the locks |
| `other` | the handle copied |


## Return value

None.

## Complexity

Constant.

## Exceptions

- (3) `std::invalid_argument` when `tree` is empty (a default-constructed `io::fs`):
  `sgcl::net::webdav::server: an empty fs`.
- (1–2, 4) None.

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
    net::webdav::server none;
    net::webdav::server same = dav;
    println("{} {}", bool(none), same == dav);
    srv.close();
    serving.wait();
}
```

Output:

```text
false true
```

A tree in memory, served as it is:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("hello.txt", "hello from memory").value();
    net::webdav::server dav(tree, {.prefix = "/dav", .allow_anonymous = true});
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::webdav::client c(string::concat("http://", l.local_endpoint().to_string(), "/dav/"));
    println("{}", c.read("/hello.txt").value());
    c.write("/upload.txt", "kept in memory").value();
    println("{}", tree.read_text("upload.txt").value());
    srv.close();
    serving.wait();
}
```

Output:

```text
hello from memory
kept in memory
```

## See also

- [async_serve](async_serve.md), [close](close.md)
- [io::fs](../../../io/fs/README.md), [io::mapped_fs](../../../io/mapped_fs.md): the trees served
- [server](README.md)
