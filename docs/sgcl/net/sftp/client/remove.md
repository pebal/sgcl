[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [client](README.md)

# sgcl::net::sftp::client::remove, async_remove

```cpp
expected<void, io::error> remove(const string& path) const;                       // (1)
async::task<expected<void, io::error>> async_remove(const string& path) const;    // (2)
```

Removes the file at `path` (`REMOVE`), or the empty directory there (then `RMDIR`), as
[io::remove](../../../io/remove.md) does locally. A symlink is removed, not what it points to.

1. On a thread, as [task::wait](../../../async/task/wait.md) is.
2. In a task, which holds no worker while it waits.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path on the server |

## Return value

Nothing. Or the server's status as an [io::error](../../../io/error/README.md): `is_not_found()` for no such file, `is_permission()` for a refusal, `ENOTSUP` for an operation the server does not have, `net::errc::sftp_failure` for any other failure (the server's message after the path), `io::errc::closed` once the session ended.

## Complexity

One round trip; three for a directory.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    fs.write_file("/tmp.txt", "x");
    fs.mkdir("/dir");
    fs.remove("/tmp.txt");
    fs.remove("/dir");
    println("{} {}", *fs.exists("/tmp.txt"), *fs.exists("/dir"));
    srv.close();
}
```

Output:

```text
false false
```

## See also

- [rmdir](rmdir.md)
- [remove_all](remove_all.md)
- [sgcl::net::sftp::client](README.md)
