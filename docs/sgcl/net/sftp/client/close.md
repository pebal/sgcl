[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [client](README.md)

# sgcl::net::sftp::client::close

```cpp
expected<void, io::error> close() const;
```

Ends the session at once, and the SSH connection when [connect](connect.md) made it: the requests in progress
end with `io::errc::closed`, as does every call after it, of the client and of its files. A second close does
nothing.

## Parameters

None.

## Return value

Nothing.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
  started ([async: The rules](../../../async/README.md#the-rules), 5): it comes after every request in progress has
  ended with `io::errc::closed`, the session is closed and the SSH connection closed when [connect](connect.md) made
  it, each woken task queued for the workers' next start, and in place of the result.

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
    if (auto done = fs.close(); !done) println("{}", done.error().message());
    println("{} {}", fs.is_closed(), fs.stat("/").error().code() == io::errc::closed);
    srv.close();
}
```

Output:

```text
true true
```

## See also

- [is_closed](is_closed.md)
- [connect](connect.md)
- [sgcl::net::sftp::client](README.md)
