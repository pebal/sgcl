[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [file](README.md)

# sgcl::net::sftp::file::read_at, async_read_at

```cpp
expected<size_t, io::error> read_at(span<byte> buffer, uint64_t offset) const;       // (1)
async::task<expected<size_t, io::error>> async_read_at(const slice<byte>& buffer,    // (2)
                                                       uint64_t offset) const;
```

Reads up to `buffer.size()` bytes at `offset`, the position untouched: one request, as [read](read.md) makes.
Several may run at once, from any number of tasks.

1. On a thread, as [task::wait](../../../async/task/wait.md) is: the server's answer is copied straight into the
   caller's memory, which the call lends to its request until it returns, and nothing of it is kept after.
2. In a task, which holds no worker while it waits, and holds `buffer` until it ends.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice); (2) a slice, which the task holds, and its owner with it, until it ends — a `vector<byte>` converts to it |
| `offset` | where in the file to read |

## Return value

The number of bytes read, 0 at or past the end or for an empty buffer. Or the server's status as an [io::error](../../../io/error/README.md) (`is_not_found()`, `is_permission()`, `ENOTSUP`, `net::errc::sftp_failure` with the server's message), `io::errc::closed` for a file closed or a session ended.

## Complexity

One round trip.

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
    fs.write_file("/alphabet", "abcdefghij");
    net::sftp::file f = fs.open("/alphabet");
    vector<byte> buf(3);
    f.read_at(buf, 7);
    println("{} {}", string(buf), *f.tell());
    srv.close();
}
```

Output:

```text
hij 0
```

## See also

- [write_at](write_at.md)
- [read](read.md)
- [sgcl::net::sftp::file](README.md)
