[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md) › [server](README.md)

# sgcl::net::webdav::server::close

```cpp
void close() const;
```

The server closed, beside the traffic it serves. A request that starts after the call, through this handle or a copy,
is answered 503 without a look at the tree. A request already at work on the tree runs to its end on the open tree:
a PUT, a COPY or a MOVE of several steps finishes them and its cleanup, and answers as it would have, leaving no
hidden part behind. A request that races the call is either counted at work first and runs on, or sees the server
closed and answers 503. `close` does not wait for them: it returns at once.

The tree the server made of a root ([io::dir_fs](../../../io/dir_fs.md)) is closed once, its directory's descriptor
given back: by `close` itself when no request is at work, else by the last request at work as it ends. A GET whose
file is still being sent reads the file it has open to the end, its descriptor left open by the tree's close. A tree
the program gave the [constructor](server.md) stays open, the program's to close. A second call does nothing.

Without `close` the directory's descriptor goes back only when the collector sweeps the server.

## How it works

Each request counts itself at work on the tree from the start of its work there to its end. `close` sets the
server's closed flag, then reads the count; a request raises the count, then reads the flag, so one of the two
always sees the other: no request works on a closed tree, and none closes it twice. The cost to a request is two
atomic operations on the count.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

`std::logic_error` on an empty handle (default-constructed): "sgcl::net::webdav::server: an operation on an empty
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
    io::mkdir_all("files");
    io::write_file("files/hello.txt", "hello, world");
    net::webdav::server dav("files", {.prefix = "/dav", .allow_anonymous = true});
    net::http::server srv;
    srv.route("/dav/", [dav](net::http::request r, net::http::response_writer w) { return dav.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::webdav::client c(string::concat("http://", l.local_endpoint().to_string(), "/dav/"));
    println("{}", c.read("/hello.txt").value());
    dav.close();
    dav.close();  // again: nothing
    println("{}", c.read("/hello.txt").error().message());
    srv.close();
    serving.wait();
}
```

Output:

```text
hello, world
webdav read /hello.txt 503: the response's status is not 2xx
```

## See also

- [(constructor)](server.md)
- [async_serve](async_serve.md)
- [server](README.md)
