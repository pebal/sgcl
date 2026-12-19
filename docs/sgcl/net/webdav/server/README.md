[sgcl](../../../README.md) › [net](../../README.md) › [webdav](../README.md)

# sgcl::net::webdav::server

```cpp
#include <sgcl/net/webdav/server.h>   // or <sgcl/net/webdav.h>

namespace sgcl::net::webdav {
    class server;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::webdav::server` is a WebDAV server of a directory, or of any [io::fs](../../../io/fs/README.md) — a tree in
memory, an overlay, a per-user [mapped_fs](../../../io/mapped_fs.md) — (RFC 4918, classes 1 and 2), an HTTP handler: a
route of an [http::server](../../http/server/README.md) hands it its requests ([async_serve](async_serve.md)), and it
does OPTIONS, GET, HEAD, PUT, DELETE, MKCOL, COPY, MOVE, PROPFIND, PROPPATCH, LOCK and UNLOCK on the tree. Every path
is resolved within the tree as the SFTP server's are ([io::fs::resolve](../../../io/fs/resolve.md): a `..` or a link
that leads out stays in it), and the calls on the tree then follow no link: a link put on a resolved name's way since
is refused, never followed.

## Rules

- **A handle.** A server is one word, a tracked word to its state: a copy is the same server, sharing the tree, its
  dead properties and its locks ([operator==](operator_cmp.md) says whether two are one). A moved-from server is the
  same server, a move of the word being a copy. A route's lambda keeps a copy, and the options' `authorize` and
  `principal` may capture what holds the server: the cycle through them is collected.
- **The empty handle.** A default-constructed server holds none (`!dav`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` ("sgcl::net::webdav::server: an operation on an empty handle
  (default-constructed)") at the call, [async_serve](async_serve.md) before its task is made. A server is given to
  it by an assignment.
- An empty tree (a default-constructed [io::fs](../../../io/fs/README.md)) is refused at the
  [constructor](server.md) with `std::invalid_argument`, before it is kept.
- **Closing.** A server made of a root opens the directory ([io::dir_fs](../../../io/dir_fs.md)) and holds its
  descriptor. [close](close.md) may be called while the server serves: a request that starts after it is 503, one
  already at work ends on the open tree (a PUT, a COPY or a MOVE finishes its steps and leaves no hidden part), and
  the tree is closed once, by `close` when no request is at work, else by the last one as it ends. Without `close`
  the descriptor goes back only when the collector sweeps the server. A tree the program gave the
  [constructor](server.md) is the program's: `close` leaves it open.
- On a [simulated disk](../../../io/simulated_disk/README.md), which refuses `io::dir_fs` with `ENOTSUP` (it is
  under the disk's "Not simulated"), a server made of a root has no tree: a request that reaches the tree is
  answered 500, the status of that error, and in a run of [sgcl::sim](../../../sim/README.md) the refusal fails
  the run (`failure_kind::escape`).
- **Who is served.** The [options](../server_options.md)' `authorize` decides, request by request; a refusal is 401
  with a Basic challenge. A server without `authorize` serves no one by default: every request, a GET of a
  `read_only` server too, is answered so, before its body is read or the tree is touched, so that a server mounted
  and forgotten writes, removes and locks nothing. The options' `allow_anonymous` names the open server, serving
  every request that reaches it (a program's own on the loopback, a tree meant for anyone); with `authorize` set it
  changes nothing.
- The [options](../server_options.md)' prefix is the URL path the root is served under; the route mounts it there.
- The tree's work runs under one lock of the tree, given up between the steps of a long request: a GET is read and
  sent 64 KB at a time (one Range answered with 206), a PUT written 1 MB at a time under a hidden name and renamed
  over the file at the end (a reader sees the old file or the new one whole), a COPY, a MOVE or a DELETE a file and a
  block at a time; meanwhile another request goes on, and one that would change a path such a request works on gets
  423. The work runs on the blocking pool, except a LOCK whose body is at most 8 KiB, an UNLOCK or an OPTIONS of a
  server made of a root whose lock of the tree is free when the request comes (nobody holds it or waits for it):
  that one is done on the worker serving the request, which never waits for the lock, and one that finds it taken
  goes to the pool. A tree the
  program gave the [constructor](server.md), an [io::dir_fs](../../../io/dir_fs.md) too, is always worked on the
  pool, its calls free to block.
- A COPY is measured before anything is made: past the options' `max_copy_bytes` or `max_copy_entries` it is 507
  and nothing is made. It is made under a hidden name beside the destination and renamed into place: a destination
  there before stays whole until then, and stays when the copy fails.
- A lock is its taker's (the options' `principal`): another principal's request is refused even with the token
  (403), and only the taker sees the token in `lockdiscovery`. A lock of a collection, Depth 0 too, guards the names
  of its members (RFC 4918 §7.4). A lock lasts a week at most (`Infinite` too) and keeps an owner element of 4 KiB
  at most (400). The server holds at most 65 536 locks, and one client at most the options'
  [max_locks_per_client](../server_options.md) (1024 by default; 0 counts as 1): a LOCK past either bound is 507,
  while other clients go on locking; a refresh adds nothing, an UNLOCK or an expiry gives the place back. The client
  is the options' `principal`'s answer where it gives one, else the request's
  [authenticated_user](../../http/request/authenticated_user.md), else its remote address (after
  [real_ip](../../http/real_ip/README.md) where the program uses it: behind a proxy without it, one share for all).
  A client that chooses its identity (many addresses, an IPv6 /64, a `principal` reading unchecked input) is not
  held by the share: 64 such identities fill the table, as [server_options](../server_options.md) says.
- Dead properties are kept in memory: at most 256 a resource, the options' `max_property_bytes` in all, and one
  client at most its [max_property_bytes_per_client](../server_options.md) (a tenth of `max_property_bytes` by
  default), the client counted as for the locks: a PROPPATCH or a COPY past any of them is 507, nothing set or made,
  while other clients go on setting theirs. A property counts for the client that set it, a copy for the client of
  its COPY; one removed, set by another client or gone with its resource gives its bytes back. The server keeps a
  row a client holding a property, dropped at zero, so the shares' table holds at most a row a property.
- A path longer than a name may be (`PATH_MAX`, or an element past 255 bytes) is 414, before any look at the tree. A
  [memory_fs](../../../io/memory_fs.md) served keeps within its [limits](../../../io/memory_fs_options.md), never
  ending the process: a PUT of a file past `max_file` is 413 (it never fits, RFC 9110 §15.5.14), a request past
  `max_bytes` or `max_nodes` 507 Insufficient Storage (RFC 4918 §11.5), as is any refusal for room of the tree under
  the server (`ENOSPC`, a quota's `EDQUOT`; a COPY or a MOVE whose destination has no room, §9.8.5).
- A PUT over a file the server may not write is refused (403) as a write into it would be, though the new file is
  renamed into place; the hidden names of the work in progress (`.dav-part-…`, `.dav-aside-…`) are never listed.
- The If header is read as RFC 4918 §10.4 writes it (lists, `Not`, state tokens, entity tags, tagged lists, at most
  64 lists of 64 conditions): one that does not read is 400, one that does not hold 412. A list without a tag holds
  for the request's resource, its destination, what is under them and the collection they are members of.

## How it works

A request's body is read whole into one string before its method runs, and the method reads that string, never a
copy of it: a PUT of n bytes holds n bytes while its blocks are written, an XML method parses the body it read. The
reading stops at the method's limit: `max_body` for a PUT, `max_xml_body` (1 MiB) for PROPFIND, PROPPATCH, LOCK and
MKCOL, refused with 413 by the Content-Length before a byte is read, a chunked body as it passes the limit. The tree's
work then runs on the blocking pool, or on the worker for a LOCK whose body is at most 8 KiB, an UNLOCK or an
OPTIONS of a server made of a root that finds the tree's lock free (the rules above): their work is a path resolved
and looked at, the locks in memory, at most one empty file made (a LOCK of a new name) and the parse of that small
body, which costs less than a hop to the pool and back, where a pool thread is woken, through the kernel when the
pool is parked. A LOCK with a larger body, up to `max_xml_body`, is done on the pool, with the same answer.

A PUT costs a file of its own beside its target: the body is written under a hidden name and renamed over the target
at the end, so that a reader sees the old file or the new one whole — about twice the time of a server that writes
in place (Go's `x/net/webdav`). A GET streams the file a block at a time from a handle of the tree
([io::fs_file](../../../io/fs_file/README.md)); a PROPFIND reads each entry's attributes with one `lstat`. The
request's own copies of its fields and what its method answered are let go of before the stream starts: while a
client reads a large file slowly, its request holds the block being written, the file's handle and the request's head
as it came, never a copy of its fields or what its method answered.

The locks are kept by their token and indexed twice: by the locked path, and by their deadline. A lock operation (a
LOCK, an UNLOCK, the check of every request that changes a resource: PUT, DELETE, MKCOL, MOVE, COPY, PROPPATCH)
looks up the path's own locks, then the deep locks of each of its ancestors, the ancestors looked at only while a
deep lock exists, and the locks under the path by one lookup and a walk of those alone: O(d · log L) for a path of
depth d among L locks, plus the locks it meets, never a walk of the table. A DELETE or a MOVE takes the locks of what
it removes through the same index. Expired locks leave as requests come: a request that looks at the locks first
pops those whose deadline has passed off the deadline index, the soonest first, O(log L) each. A lock costs about 416 bytes of plain memory (its
token, path and owner, and its two index entries), so the table holds about 27 MB at its bound of 65 536 locks.

The dead properties are kept in plain memory, a map of the resources with properties, each a map of its properties
by name: a resource's entry costs 80 bytes and a property 96 bytes and its element's characters past those its
strings hold inside (22), besides its name's. Each client's share is counted in a tree ordered by the client's key
(never hashed): a row per client holding or holding back a property's bytes, 80 bytes, and 80 more for a key past
22 bytes; a key is the principal's, the user's or the address's text, a name past 64 bytes kept as the hex of its
SHA-256, so at most 67 bytes whatever the name a peer sends, and a row at most 160 bytes. A property refers to its
client's row and keeps no copy of the key. A PROPPATCH or a COPY costs O(log C) more for C clients with properties,
a removal or a resource's end the same, and a row is dropped when its bytes reach zero.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server of a directory or of any io::fs |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another server |
| [async_serve](async_serve.md) | an HTTP request served |
| [close](close.md) | the server closed: the directory it opened given back, every later request 503 |
| [operator bool](operator_bool.md) | whether the handle holds a server |
| [operator==](operator_cmp.md) | whether two handles are the same server |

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
    auto members = c.list("/").value();
    for (auto& r : members) {
        println("{}{}", r.path, r.collection ? " (collection)" : "");
    }
    srv.close();
    serving.wait();
}
```

Output:

```text
/docs/ (collection)
/hello.txt
```

## See also

- [client](../client/README.md)
- [server_options](../server_options.md)
