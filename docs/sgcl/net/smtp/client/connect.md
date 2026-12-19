[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [client](README.md)

# sgcl::net::smtp::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& url, const options& o = {});         // (1)
static async::task<expected<client, io::error>> async_connect(string url, options o = {});    // (2)
```

A session opened with the server of `url`: the connection (TLS from the first byte for `smtps://`), the greeting
(220), EHLO and its extensions (HELO when the server refuses EHLO with a 5xx), STARTTLS when offered and
`o.starttls` is on (EHLO again over TLS), AUTH when there are credentials.

## Parameters

| Parameter | Description |
|---|---|
| `url` | `smtp://[user:password@]host[:port]` or `smtps://...` |
| `o` | the credentials, TLS, the waits, the stop |

## Return value

The session; or the [io::error](../../../io/error/README.md) of the connection, of TLS, `net::errc::smtp_reply` (a refused greeting or EHLO), `smtp_auth_failed`, `sasl_failed` for SCRAM (taken when the server offers it, or by `o.auth`) whose exchange fails — a user or password SASLprep refuses, a message of the server's that SCRAM refuses (a nonce that does not extend the client's, an iteration count past the limit, an `e=` error), a server that does not prove it knows the password —, `smtp_tls_required`, `smtp_unsupported`, `malformed_smtp_reply` (a reply that does not read, a reply line past 4096 bytes without its CRLF), `limit_exceeded` (an EHLO reply past the client's bound, below), `invalid_url`, `unsupported_scheme` (their message never holds the URL, whose userinfo is a password), `EINVAL` for a `hostname` of the options that holds a control or a space (refused before anything is dialled), `ETIMEDOUT`, `ECANCELED`.

## Complexity

Four round trips (six with STARTTLS, more with AUTH LOGIN), and the TLS handshake.

## Exceptions

- (1–2) `std::invalid_argument` ("sgcl::net::smtp::client::connect: an empty dkim signer") when `o.dkim` holds an
  empty handle (a default-constructed [dkim::signer](../../dkim/signer/README.md)), at the call: (2) before its task is
  made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Notes

What one EHLO reply may make the session keep is bounded: 64 extension lines and 16384 bytes of them, without their
line ends (the reply's first line, the server's name, is not counted). The counts are taken once, before anything of
the reply is kept; past either the connect fails with `net::errc::limit_exceeded`, the operation `smtp EHLO` and the
error's path the counts, so that `message()` reads `smtp EHLO 65 extension lines of 900 bytes, past the client's 64
lines and 16384 bytes: limit exceeded`, and the connection is closed. The reply breaks no rule of RFC 5321, so the
code is not `malformed_smtp_reply`. The figures leave room over what servers send: about 10 to 20 lines of a few
hundred bytes in all (Postfix about 11, Gmail about 9, Exchange about 15), while IANA's registry of SMTP service
extensions holds fewer than 64 keywords, and 16 KiB is 256 bytes a line at 64. What the bound does not catch: the
reply is read whole before it is counted, within the reply reader's own limits (1000 lines of at most 4096 bytes), so
one reply may take that much for the time of the connect; and a server that announced more than 64 extensions, or
more than 16 KiB of them, would be refused though it broke no rule, which no server known does. Lifting the bound
takes larger constants in the library, a change of its design.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.hostname = "mx.example";
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());

    net::smtp::client c = net::smtp::client::connect(url);
    println("{} | {}", c.greeting(), c.has("PIPELINING"));
    c.quit();
    println("{}", net::smtp::client::connect("smtp://127.0.0.1:1").error().message());
    srv.close();
    serving.wait();
}
```

Output:

```text
mx.example ESMTP ready | true
dial tcp 127.0.0.1:1 (its only address: 127.0.0.1:1: Connection refused): Connection refused
```

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::tls::config cert;
    cert.identities = {net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                                          crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::smtp::server srv;
    srv.starttls = cert;
    srv.auth = [](const string& user, string_view password) {
        return user == "alice" && password == "s3cret";
    };
    srv.handle([](net::smtp::message m) { println("from user {}", m.envelope().user); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::smtp::options o;
    string ca = io::read_text("tests/net/tls_testdata/ca.pem");
    o.tls.roots = crypto::x509::certificate_pool::from_pem(ca);
    o.tls.server_name = "localhost";
    o.require_tls = true;
    string port = to_string(l.local_endpoint().port());
    string url = string::concat("smtp://alice:s3cret@127.0.0.1:", port);
    net::smtp::client c = net::smtp::client::connect(url, o);
    println("{}", c.is_tls());
    c.send(encoding::email("alice@example.com", {"bob@example.org"}, "Hi", "Hello."));
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
true
from user alice
```

A server whose EHLO reply passes the bound:

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> serve(net::listener l) {
    auto c = co_await l.async_accept();
    co_await c->async_write("220 mx.example ESMTP\r\n");
    co_await c->async_read_line();   // EHLO
    vector<string> lines = {"250-mx.example\r\n"};
    for (int i : range(64)) {
        lines.push_back(string::concat("250-X-EXTENSION-", to_string(i), "\r\n"));
    }
    lines.push_back("250 X-ONE-TOO-MANY\r\n");
    co_await c->async_write(string::join(lines, ""));
    co_await c->async_read_line();   // the end of the connection
    if (auto done = c->close(); !done) println("{}", done.error().message());
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto server = async::spawn(serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    auto c = net::smtp::client::connect(url);
    println("{}", c.error().code() == net::errc::limit_exceeded);
    println("{}", c.error().message());
    server.wait();
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
smtp EHLO 65 extension lines of 900 bytes, past the client's 64 lines and 16384 bytes: limit exceeded
```

## See also

- [send](send.md)
- [options](../options.md)
- [client](README.md)
