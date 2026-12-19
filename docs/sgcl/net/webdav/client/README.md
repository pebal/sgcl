[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md)

# sgcl::net::webdav::client

```cpp
#include <sgcl/net/webdav/client.h>   // or <sgcl/net/webdav.h>

namespace sgcl::net::webdav {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::webdav::client` is a client of a WebDAV server's tree, the URL's path its root ("/" of its calls):
[list](list.md), [stat](stat.md), [read](read.md), [write](write.md), [mkdir](mkdir.md), [remove](remove.md),
[copy](copy.md), [move](move.md), [lock](lock.md) and [unlock](unlock.md), through an
[http::client](../../http/client/README.md).

## Rules

- **A handle.** A client is one word, a tracked word to its state: a copy is the same client, sharing the HTTP
  client and the lock token given by [if_token](if_token.md) ([operator==](operator_cmp.md) says whether two are
  one). A moved-from client is the same client, a move of the word being a copy. The token is kept atomically: a
  call in progress on another thread while it changes sends the old one or the new one, whole.
- **The empty handle.** A default-constructed client holds none (`!c`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` ("sgcl::net::webdav::client: an operation on an empty handle
  (default-constructed)") at the call, an async form before its task is made. A client is given to it by an
  assignment.
- A path names a resource under the root ("/docs/a.txt"); it is percent-encoded on the way.
- A failure is the errno a file system would give: `ENOENT` for a resource or a parent that is not there, `EEXIST`
  for one that is, `EACCES` for a refusal, `EBUSY` for a locked one, `EFBIG` for a file larger than the server takes
  (413), `ENOSPC` for no room on the server or a lock past the server's bound or this client's share of it (507);
  another status `net::errc::http_status`.
- **The end of the work.** [close](close.md), through any copy, zeroes the Basic credential and the copy of the HTTP
  client's credentials, and closes an HTTP client the handle made. One the program gave stays the program's to close:
  its idle connections are closed, and a call in flight through it ends with its request.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | a client of a URL |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another client |
| [list, async_list](list.md) | the members of a collection |
| [stat, async_stat](stat.md) | a resource's properties |
| [read, async_read](read.md) | a file's bytes |
| [write, async_write](write.md) | a file made or replaced |
| [mkdir, async_mkdir](mkdir.md) | a collection made |
| [remove, async_remove](remove.md) | a file or a collection removed |
| [copy, async_copy](copy.md) | a copy |
| [move, async_move](move.md) | a move or a rename |
| [lock, async_lock](lock.md) | an exclusive write lock |
| [unlock, async_unlock](unlock.md) | a lock taken off |
| [close](close.md) | ends the client's work for every copy |
| [if_token](if_token.md) | the lock token the changes present |
| [operator bool](operator_bool.md) | whether the handle holds a client |
| [operator==](operator_cmp.md) | whether two handles are the same client |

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
    c.write("/docs/notes.txt", "remember the milk");
    auto members = c.list("/docs").value();
    for (auto& r : members) {
        println("{} {} bytes", r.path, r.size);
    }
    srv.close();
    serving.wait();
}
```

Output:

```text
/docs/notes.txt 17 bytes
```

## See also

- [server](../server/README.md)
- [resource](../resource.md)
