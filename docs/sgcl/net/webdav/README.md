[sgcl](../../README.md) › [net](../README.md) › webdav

# sgcl::net::webdav

```cpp
#include <sgcl/net/webdav.h>   // namespace sgcl::net::webdav
```

WebDAV both ways (RFC 4918, classes 1 and 2): a [server](server/README.md) of a directory or of any
[io::fs](../../io/fs/README.md) (a tree in memory, a per-user [mapped_fs](../../io/mapped_fs.md)), an HTTP handler mounted on
a route of an [http::server](../http/server/README.md), and a [client](client/README.md) of a server's tree. What Go
has in `golang.org/x/net/webdav` outside its standard library; what Finder, Windows and `davfs2` mount.

## The rules

1. Who is served: the server options' `authorize`, request by request (401 with a Basic challenge for a refusal);
   without it no one, every request answered 401 (a `read_only` server's too), unless the options'
   `allow_anonymous` names the server open to everyone who reaches it.
2. The server resolves every path within its tree, as the [SFTP server](../sftp/README.md) does
   ([io::fs::resolve](../../io/fs/resolve.md)): a "..", in any spelling, and a symlink that leads out stay inside it;
   the calls on the tree then follow no link; no request reaches a file outside. A path longer than a name may be is
   414.
3. Properties: the live ones of the tree (resourcetype, getcontentlength, getlastmodified, getetag, getcontenttype,
   displayname, creationdate, supportedlock, lockdiscovery); dead ones PROPPATCH sets are kept in memory, all of a
   request's or none, at most 256 a resource, the options' `max_property_bytes` in all and one client's
   `max_property_bytes_per_client`, a tenth of it by default (507 past them); they go with their resources when a
   collection is moved, copied or deleted, a copy counting for the client that made it. PROPFIND with Depth infinity is refused (403,
   `propfind-finite-depth`).
4. Locks: exclusive write locks in memory with their timeouts (a week at most); a resource locked is changed only by
   a request whose If header names the token (423 otherwise) and that comes from the lock's taker (403 otherwise,
   by the options' `principal`). The server holds at most 65 536 locks, and one client at most the options'
   `max_locks_per_client` (1024 by default): a LOCK past either is 507, while other clients go on locking. The
   share does not catch a client that chooses its identity (many addresses, the addresses of an IPv6 /64, a
   `principal` reading unchecked input): 64 identities fill the table, every LOCK then 507 until their locks expire,
   up to a week, memory and work still bounded. It holds while a client's key is its address or a checked identity;
   lifting it would take keying IPv6 addresses by their /64 and a `principal` only after `authorize`.
5. A long request gives the tree's lock up between its steps: a GET is streamed a block at a time, a COPY of a large
   tree lets the other requests go on; what it works on is held (423) until it ends.
6. The client's failures are the errno a file system would give: `ENOENT`, `EEXIST`, `EACCES`, `EBUSY` for a lock;
   another status is `net::errc::http_status`.
7. Every call of the client that waits has two forms, `list()` on a thread and `co_await async_list()` in a task.
8. [server](server/README.md) and [client](client/README.md) are handles of one word: a copy is the same server or
   client, `==` compares their states, a moved-from handle is the same handle. On an empty one (default-constructed)
   `operator bool` and `==` work and every other operation throws `std::logic_error` at the call, an async form
   before its task is made.
9. A server made of a root opened the directory and gives it back after its [close](server/close.md): a request that
   starts after the close is 503, one already at work ends on the open tree, and the last of them closes it; a tree
   the program gave stays the program's.

## Classes

| Class | Header | Description |
|---|---|---|
| [client](client/README.md) | `client.h` | a client of a server's tree: list, stat, read, write, mkdir, remove, copy, move, lock |
| [client_options](client_options.md) | `client.h` | the credentials |
| [resource](resource.md) | `types.h` | a resource as a PROPFIND tells of it |
| [server](server/README.md) | `server.h` | a WebDAV server of a directory or of any io::fs, an HTTP handler |
| [server_options](server_options.md) | `server.h` | the prefix, read only, the authorization and the principal, the limits of a request, a client's share of the locks and of the dead properties |

## See also

- [http](../http/README.md)
- [sftp](../sftp/README.md)
- [Benchmarks](../benchmarks.md)
- RFC 4918; `tests/net/webdav/` (curl, and a client of Python's)
