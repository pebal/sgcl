[sgcl](../../README.md) › [net](../README.md) › [amqp](README.md) › [client](client/README.md) › options

# sgcl::net::amqp::client::options

```cpp
#include <sgcl/net/amqp/client.h>   // or <sgcl/net/amqp.h>

namespace sgcl::net::amqp {
    class client {
    public:
        struct options {
            net::tls::config tls;
            duration heartbeat = std::chrono::seconds(60);
            uint32_t frame_max = 131072;
            uint16_t channel_max = 2047;
            duration timeout = std::chrono::seconds(30);
            string name;
            size_t queue = 1000;
            async::stop_token stop;
            string user;
            crypto::secret_text password;
            size_t max_body = 128 * 1024 * 1024;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::amqp::client::options` is how a [client](client/README.md) talks to its broker, the argument of
[connect](client/connect.md).

`password` is a [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets it unchanged, in an
assignment or a designated initializer, a `string` by name, `crypto::secret_text(s)`, and it is read through
`as_string_view()`. The login (connection.start-ok of PLAIN) is built in wiping storage, written from there and zeroed
once written; a password given here is left nowhere else. One given inside the URL stays in the program's URL, a
managed text zeroed by nobody, whose bytes stay in the freed memory after it is collected until that memory is used
again, and each call of the URL's `password()` makes another such copy, as the client's reading of it does
([url::parse](../url/parse.md) zeroes its own working copies): a password kept out of reach goes in the options.

## Member objects

| Member | Description |
|---|---|
| `tls` | the [tls::config](../tls/config.md) of `amqps://`: the roots, a client certificate; the server's name the URL's host when none is set |
| `heartbeat` | the interval asked for; the lower of both sides' is taken, a broker silent for two of them ends the connection; 60 s by default; zero: none |
| `frame_max` | the largest frame asked for (4096 at least), its 7 bytes of head and its end octet counted (0-9-1 §4.2.3); a larger body goes in several frames; a method or properties of ours that would pass it in one frame are refused with `errc::frame_error` before anything is sent, a frame of the broker's past it ends the connection with `errc::frame_error`, and a broker that asks less than 4096 is refused at connect; 128 KB by default |
| `channel_max` | the channels at most; 2047 by default |
| `timeout` | the dial, TLS and the handshake together, then each method's wait (past it `ETIMEDOUT`, and the method's channel is closed), a confirmed publication's wait for its ack (past it `ETIMEDOUT`, the channel goes on) and a write that has to wait for room in the socket's buffer, which ends within it (past it the connection ends with `ETIMEDOUT`); 30 s by default; zero: none |
| `name` | the connection's name the broker shows (RabbitMQ's management) |
| `queue` | the deliveries a consumer keeps until they are received; past it the connection waits; 1000 by default |
| `stop` | ends the dial with `ECANCELED` |
| `user`, `password` | the login, the password a `crypto::secret_text`; each the options' when set, else the URL's; guest:guest when neither gives a user; a user with a password from neither logs in with an empty one |
| `max_body` | the largest body of a message taken, 128 MiB by default (RabbitMQ's own limit). A content header that declares more ends the connection with `errc::content_too_large` before a byte of the body is read: the call waiting gets that error, and every later call too. A [publish](channel/publish.md) of a body past it is refused with `errc::content_too_large` before anything is written, and the channel goes on: what a client publishes, a client of the same options reads back. 0, or a value past 4 GB: no limit but the 4 GB a body's string holds |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client::options o;
    o.heartbeat = std::chrono::seconds(10);
    o.name = "orders-service";
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/", o).value();
    println("{}", bool(c));
}
```

Output:

```text
true
```

## See also

- [connect](client/connect.md)
