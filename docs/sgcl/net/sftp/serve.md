[sgcl](../../README.md) › [net](../README.md) › [sftp](README.md)

# sgcl::net::sftp::serve, async_serve

```cpp
expected<void, io::error> serve(const ssh::server_session& s, const string& root,         // (1)
                                const server_options& o = {});
async::task<expected<void, io::error>> async_serve(ssh::server_session s,                 // (2)
                                                   string root,
                                                   server_options o = {});
expected<void, io::error> serve(const ssh::server_session& s, const io::fs& tree,         // (3)
                                const server_options& o = {});
async::task<expected<void, io::error>> async_serve(ssh::server_session s, io::fs tree,    // (4)
                                                   server_options o = {});
```

Serves a tree over the session `s` as SFTP version 3, until the client ends it: the directory `root`, or any
[io::fs](../../io/fs/README.md) — a [dir_fs](../../io/dir_fs.md) of a user's home, a [memory_fs](../../io/memory_fs.md),
an [overlay](../../io/overlay.md), a [mapped_fs](../../io/mapped_fs.md) — as the client's `/`, a relative path under
`o.home`. Every path the client names is resolved within the tree ([io::fs::resolve](../../io/fs/resolve.md)), as a
chroot reads it: a `..` stops at the root, an absolute path starts at it, a symlink is followed within it (an absolute
target from the root, at most 40 links), so that no request reaches a file outside, whatever the links in the tree
say. The calls on the tree then follow no link at all: a link put on a resolved name's way since is refused, never
followed. With [server_options](server_options.md)`::authorize` each request's name is mapped and authorized by the
program before the tree is looked at. The modes a client gives lose their set-uid, set-gid and (but for a directory)
sticky bits, and its owner and group are refused (but for those the file has), unless the options allow them. The
requests are served in the order they come, with OpenSSH's extensions: `posix-rename@openssh.com`,
`statvfs@openssh.com` and `fstatvfs` (from the tree's [space](../../io/fs/space.md): blocks of 4096 bytes, no counts of
files), `fsync@openssh.com`, `hardlink@openssh.com`, `limits@openssh.com`, `lsetstat@openssh.com`,
`expand-path@openssh.com` and `home-directory`.

- (1–2) `serve(s, root)` is `serve(s, io::dir_fs(root))`, the tree it opens closed when serving ends, on every end
  (the client's, an error, a throw): its directory's descriptor goes back at once, not at a collection.
- (3–4) Any tree. A tree per user is one line of the handler: `serve(s, io::dir_fs("/srv/home/" + s.user()).value())`,
  or one tree with an `authorize` hook that maps a name to the user's place in it.
- (1), (3) On the calling thread: a handler that returns `void` runs on the blocking pool and calls it.
- (2), (4) In a task: a handler that returns `async::task<>` awaits it; the session is served on a thread of the
  blocking pool.

The handler decides who gets which tree, read-only or not, as it decides everything a session does: it calls
`serve` for a session whose [subsystem](../ssh/server_session/subsystem.md) is `sftp`.

## How it works

The requests are read into a buffer of 64 KiB. A request larger than what is buffered (a WRITE of up to 256 KiB)
grows it by doubling, never past the size the request declares, and the room is given back once the request is
served and nothing else is buffered: a session holds 64 KiB between requests, whatever its largest. The answers of
the requests read together are written as one, from a buffer that keeps up to 1 MiB.

Each request is one or a few calls of the tree on the serving thread: on a [dir_fs](../../io/dir_fs.md) system calls
from the root's descriptor (a `STAT` of a path with no link and no `..` one `fstatat` on macOS, about 2.5 µs at nine
levels), on a [memory_fs](../../io/memory_fs.md) lookups under its lock. A path's walk is linear in its length, a
path longer than a name may be (`PATH_MAX`, an element past 255 bytes) answered "no such file" before any look, and a
file of the tree is opened by handle ([io::fs_file](../../io/fs_file/README.md)) for its reads and writes. A
[memory_fs](../../io/memory_fs.md) served keeps within its [limits](../../io/memory_fs_options.md): a client that makes
files, links or bytes past them gets "failure" (`ENOSPC`), never the end of the process.

A directory's listing keeps its names alone while its handle is open, each `READDIR` looking up a batch of up to 100
of them; the names of a session's open listings are bounded together by
[server_options](server_options.md)`::max_listing_bytes`, 16 MiB by default (its section "How it works").

## Parameters

| Parameter | Description |
|---|---|
| `s` | the session, its subsystem `sftp` |
| `root` | the directory served, which must be there |
| `tree` | the tree served |
| `o` | read-only, the limit of open handles, the home, the owners and modes a client may set, the listings' budget ([server_options](server_options.md)) |

## Return value

Nothing when the client ended the session. Or the [io::error](../../io/error/README.md): the system's for a `root`
that is not there or not a directory (1–2), `net::errc::sftp_protocol` for a client that broke the protocol (a packet
longer than 256 KB, a request before `INIT`), the session's error when the connection ended.

## Complexity

Linear in the requests and the bytes moved.

## Exceptions

- (1–4) `std::logic_error` when `s` is empty (default-constructed), at the call: (1) before the root is looked at,
  (2) and (4) before a task is made.
- (3–4) `std::invalid_argument` when `tree` is an empty fs (default-constructed), before the session is looked at;
  (4) throws it at the call, before a task is made.
- (1), (3) `std::system_error` when a thread of the blocking pool cannot be started.

## Notes

A file left open by a client is closed when the session ends. The ids of a listing's owner are
numbers: the long form of an entry (what `sftp`'s `ls -l` prints) names the user and group by their ids. A symlink
whose target is longer than 4096 bytes is refused, "a target longer than 4096 bytes".

A file's times go out as version 3 carries them, whole seconds since 1970 in 32 bits (taken to the second below).
A time it cannot carry, before 1970-01-01T00:00:00Z or after 2106-02-07T06:28:15Z, goes out as no time: the two times
share one flag, so an entry with either outside the range is sent without both, in the answers of `STAT`, `LSTAT`,
`FSTAT` and `READDIR`, and its long form shows `?` in the date's place (as does an entry whose attributes the
server could not read). Here the server differs from OpenSSH's `sftp-server` (10.2p1), which sends such a time's low 32 bits
with the flag set (2^32 seconds as 0, −1 as 4294967295) and the true date in the long form: a client would take a
date the file does not have, where no time is no date at all. A client of this module cannot tell an entry sent
without times from one of 1970-01-01T00:00:00Z ([file_info](file_info/README.md) has no absent time).

While a [simulated disk](../../io/simulated_disk/README.md) is in use, (1–2) look at `root` on the real disk first,
then make an [io::dir_fs](../../io/dir_fs.md) of it, which the simulated disk refuses (`ENOTSUP`, and in a run of
[sgcl::sim](../../sim/README.md) the run fails with `failure_kind::escape`): `serve` answers that error. A program
serving a simulated tree passes an [io::fs](../../io/fs/README.md) to (3–4).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("files");  // the directory the server serves
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::serve(s, "files");
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    fs.write_file("/../../escape.txt", "inside");
    println("{}", io::read_text("files/escape.txt").value());
    srv.close();
}
```

Output:

```text
inside
```

A tree in memory, served as it is:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("motd.txt", "hello from memory").value();
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([tree](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::serve(s, tree);
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    println("{}", fs.read_text("/motd.txt").value());
    fs.write_file("/upload.txt", "kept in memory");
    println("{}", tree.read_text("upload.txt").value());
    srv.close();
}
```

Output:

```text
hello from memory
kept in memory
```

## See also

- [server_options](server_options.md), [access](access.md)
- [io::fs](../../io/fs/README.md), [io::mapped_fs](../../io/mapped_fs.md): the trees served
- [ssh::server](../ssh/server/README.md)
- [client](client/README.md): the other side
