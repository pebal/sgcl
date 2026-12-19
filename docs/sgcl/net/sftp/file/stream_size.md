[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [file](README.md)

# sgcl::net::sftp::file::stream_size

```cpp
expected<uint64_t, io::error> stream_size() const;
```

The size of the file as the server's stat gives it (FSTAT), the position untouched: one round trip, where
[mixin::seeker](../../../io/mixin/seeker/README.md)'s form over [seek](seek.md) would take three. It is the file's
own, so it is what an [io::random_source](../../../io/random_source/README.md) made of the file asks, and what a
function over [io::family::seeker](../../../io/family/seeker.md) calls.

## Parameters

None.

## Return value

The size in bytes. Or the server's status as an [io::error](../../../io/error/README.md), `io::errc::closed` for a file
closed or a session ended, as [stat](stat.md) gives it.

## Complexity

One round trip.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    fs.write_file("/data", "0123456789");
    net::sftp::file f = fs.open("/data");
    f.seek(4);
    println("{} {}", f.stream_size().value(), f.tell().value());  // the position untouched
    io::random_source source = f;  // the file's state: read at positions, sought, sized
    vector<byte> two(2);
    source.read_at(two, 8);
    println("{} {}", source.stream_size().value(), char(two[0]));
    srv.close();
}
```

Output:

```text
10 4
10 8
```

## See also

- [stat](stat.md): what the server says about the open file
- [seek](seek.md)
- [io::random_source](../../../io/random_source/README.md): the value of a file read at positions
- [sgcl::net::sftp::file](README.md)
