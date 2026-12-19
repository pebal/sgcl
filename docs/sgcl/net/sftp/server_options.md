[sgcl](../../README.md) › [net](../README.md) › [sftp](README.md)

# sgcl::net::sftp::server_options

```cpp
#include <sgcl/net/sftp/types.h>   // or <sgcl/net/sftp.h>

namespace sgcl::net::sftp {
    struct server_options {
        bool read_only = false;
        uint32_t max_handles = 256;
        string home = "/";
        bool allow_chown = false;
        bool keep_special_bits = false;
        function<decision<string>(const sftp::access& a)> authorize;
        size_t max_listing_bytes = size_t(16) << 20;
        function<void(const string&)> on_error;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`net::sftp::server_options` is how [serve](serve.md) serves a tree: read-only or not, how many files a client may hold
open, where its home is, what of a file's owner and mode a client may set, a hook that maps and authorizes each
request's name, how many bytes of names a session's open directory listings may hold, and where the hook's
exceptions are told. The handler gives each user
the options it decides on, as it gives the tree.

The server makes every file as the server's own user (it has no system login), so by default a client sets neither
the owner nor the set-id bits: a file made set-uid would run as the server's user, root's when the server runs as
root.

## How it works

`authorize` does two things in order: the mapping first, then the authorization of what it maps to, both by the program's
hook, before the tree is looked at. The client's path is cleaned as text against the home (a `..` takes the element
before it, link or not), and the hook is asked with that name. The name is then walked in the tree below the root the
answer maps it under — the tree's root for `allow`, for `replace` the replacement with the name taken off its end —
with links followed there and never out of it: an absolute target from that root, a `..` stopping at it. So a user's
own link cannot reach another's files. A name a link changed is asked again (its `access.name` the name the link led
to), and its answer must map it under the same root, else the request is refused ("a link leads out of the area the
name is mapped to"). A replacement that does not end with the name (a rename into another place) is taken as the
tree's name as it is, with no link followed on its way. A replacement that is no valid name is refused. A handle's
reads and writes were decided at its `OPEN`; `REALPATH` and `expand-path` answer the client's view (the hook asked with
`fs_op::stat`; a deny answers the path's text, nothing looked up). A hook that throws fails that request alone,
`SSH_FX_FAILURE` with the text "internal error" (`REALPATH` and `expand-path` too: no name is told), nothing of the
exception sent; `on_error` is told once, with the session's user (its controls escaped) and the exception's `what()`
(a constant text for an exception that is no `std::exception`), and the session goes on.

The hook runs on the session's thread for every request that names a path, once for each name (twice for a rename or
a link, once more for each link that changes a name): it returns quickly and never blocks.

A directory is listed in two steps. `OPENDIR` reads the directory's names, nothing looked up: the handle keeps them in
one string, each name and a NUL: the name's length and one byte a name while it is open, as the string allocates them.
Each `READDIR` then `lstat`s a batch of up to 100 of them and answers them in the directory's order, with their
attributes: a name gone since `OPENDIR` is left out, as a directory read at that time would not show it, and one whose
`lstat` fails otherwise is listed with no attributes, never dropped. The names of a session's open directory handles
count against `max_listing_bytes` together, as allocated: an `OPENDIR` whose names would pass what is left is refused
whole, never cut, with "failure" (`SSH_FX_FAILURE`, the client's `net::errc::sftp_failure`) and the message "the
session's listing budget (N bytes) is spent: H held, C more asked"; `CLOSE` and the session's end give the bytes back.
A session holds at most the budget in listings, so a server's worst is the budget times the sessions it serves at once
(the [ssh::server](../ssh/server/README.md)'s sessions per connection times its connections).

What remains: an `OPENDIR` still reads one directory's names whole, up to the budget, since
[io::fs](../../io/fs/README.md) has no stream of a directory's entries; lifting that takes such a stream in io::fs,
read a batch at a time by each `READDIR`.

## Member objects

| Member | Description |
|---|---|
| `read_only` | every request that would change a file refused with "permission denied"; `false` by default |
| `max_handles` | the files and directories a client may hold open at once, refused past it; 256 by default |
| `home` | the user's home, a path under the served directory: what `home-directory` gives and `~` stands for in `expand-path@openssh.com`; `/` by default |
| `allow_chown` | a client's owner and group taken (`set_stat` with a uid and gid, as `chown` sets them, the system's rules deciding); `false` by default: refused with "permission denied", but for the owner and group the file has already (a no-op, taken as OpenSSH's sftp-server takes it) |
| `keep_special_bits` | the set-uid, set-gid and sticky bits kept in the modes a client gives (open, mkdir, `set_stat`); `false` by default: the permission bits alone, a directory's sticky bit kept |
| `authorize` | when set, each request's name mapped and authorized before the tree is looked at (section "How it works"): called with an [access](access.md), it gives `allow()` (the name in the tree as it is), `deny(reason)` ("permission denied" with the reason as the status message) or `replace(name)` (the tree's name for it, e.g. `io::path::join({"home", a.user, a.name})`). Empty by default: every request allowed, the path resolved within the whole tree |
| `max_listing_bytes` | the bytes the names of a session's open directory handles may hold together, each name and its separator counted as allocated: an `OPENDIR` past it is refused whole ("failure"), `CLOSE` gives them back (section "How it works"); 16 MiB by default, about 650 000 names of 24 bytes; 0 is taken as 1, every listing but an empty directory's refused |
| `on_error` | `authorize`'s exception, its request then failed ("internal error"); empty by default: a line on stderr |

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
    io::write_file("files/notice.txt", "read me");
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::server_options so;
            so.read_only = true;
            net::sftp::serve(s, "files", so);
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    println("{}", fs.write_file("/new.txt", "x").error().is_permission());
    println("{}", fs.read_text("/notice.txt").value());
    srv.close();
}
```

Output:

```text
true
read me
```

A hook that keeps a shared area read-only and puts every other name in the user's home:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

decision<string> per_user(const net::sftp::access& a) {
    if (a.name == "shared" || a.name.starts_with("shared/")) {
        bool reads = a.op == io::fs_op::stat || a.op == io::fs_op::read_dir
                  || a.op == io::fs_op::read;
        return reads ? decision<string>::allow()
                     : decision<string>::deny("the shared area is read-only");
    }
    return decision<string>::replace(io::path::join({"home", a.user, a.name}));
}

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("home/ann").value();
    tree.mkdir("shared").value();
    tree.write_file("shared/rules.txt", "be kind").value();
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([tree](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::serve(s, tree, {.authorize = per_user});
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    println("{}", fs.read_text("/shared/rules.txt").value());
    println("{}", fs.write_file("/shared/rules.txt", "x").error().is_permission());
    fs.write_file("/notes.txt", "mine");
    println("{}", tree.read_text("home/ann/notes.txt").value());
    srv.close();
}
```

Output:

```text
be kind
true
mine
```

## See also

- [serve](serve.md), [access](access.md)
- [io::mapped_fs](../../io/mapped_fs.md): the same mapping as a file system
- [net::sftp](README.md)
