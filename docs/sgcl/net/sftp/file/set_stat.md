[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [file](README.md)

# sgcl::net::sftp::file::set_stat, async_set_stat

```cpp
expected<void, io::error> set_stat(const attributes& a) const;                       // (1)
async::task<expected<void, io::error>> async_set_stat(const attributes& a) const;    // (2)
```

Changes the attributes of the open file (`FSETSTAT`): what `a` holds is sent, the rest left as it is. SFTP version 3
carries the times in whole seconds since 1970 in 32 bits: a time the field cannot carry — before
1970-01-01T00:00:00Z or after 2106-02-07T06:28:15Z, taken to the second below — is refused at the call, never sent as
another time.

1. On a thread, as [task::wait](../../../async/task/wait.md) is.
2. In a task, which holds no worker while it waits.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the attributes to change ([attributes](../attributes.md)) |

## Return value

Nothing. Or the server's status as an [io::error](../../../io/error/README.md) (`is_not_found()`, `is_permission()`, `ENOTSUP`, `net::errc::sftp_failure` with the server's message), `io::errc::closed` for a file closed or a session ended.

## Complexity

One round trip; two when one time is set alone.

## Exceptions

- (1–2) `std::invalid_argument` for a time of `a` outside what SFTP version 3 carries, at the call, before anything is
  sent: "sftp::file::set_stat: a time outside what SFTP version 3 carries (1970-01-01 to 2106-02-07T06:28:15Z)".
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
    net::sftp::file f = fs.create("/secret.txt");
    net::sftp::attributes a;
    a.mode = io::permissions(0600);
    f.set_stat(a);
    println("{:o}", unsigned(f.stat()->mode));
    srv.close();
}
```

Output:

```text
600
```

## See also

- [truncate](truncate.md)
- [client::set_stat](../client/set_stat.md)
- [sgcl::net::sftp::file](README.md)
