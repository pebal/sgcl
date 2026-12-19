[sgcl](../../../README.md) › [net](../../README.md) › [dtls](../README.md) › [listener](README.md)

# sgcl::net::dtls::listener::accept, async_accept

```cpp
expected<connection, io::error> accept() const;                       // (1)
async::task<expected<connection, io::error>> async_accept() const;    // (2)
```

The next association whose handshake is done, in the order they finished. A peer whose handshake fails or times out
is never given: a client that never finishes holds no other up.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

None.

## Return value

The [connection](../connection/README.md), or the [io::error](../../../io/error/README.md) `io::errc::closed` after
[close](close.md).

## Complexity

Constant.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::dtls::listener l = net::dtls::listen("127.0.0.1:0", server_cfg).value();

    auto client = async::spawn([](string at) -> async::task<> {
        net::tls::config cfg;
        cfg.roots = crypto::x509::certificate_pool::from_pem(
            io::read_text("tests/net/tls_testdata/ca.pem"));
        cfg.server_name = "localhost";
        auto c = co_await net::dtls::async_connect(at, cfg);
        co_await c->async_send(string("hello"));
    }(l.local_endpoint().to_string()));

    net::dtls::connection c = l.accept().value();
    vector<byte> room(64);
    size_t n = c.receive(room).value();
    println("{} from {}", string(room.as_slice(0, n)), c.remote_endpoint().address());
    client.wait();
    if (auto done = l.close(); !done) println("{}", done.error().message());
    println("{}", l.accept().error().code() == io::errc::closed);
}
```

Output:

```text
hello from 127.0.0.1
true
```

## See also

- [listen, async_listen](../listen.md)
- [connection](../connection/README.md)
- [listener](README.md)
