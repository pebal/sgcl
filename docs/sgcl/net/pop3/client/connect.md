[sgcl](../../../README.md) › [net](../../README.md) › [pop3](../README.md) › [client](README.md)

# sgcl::net::pop3::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& address);                                    // (1)
static async::task<expected<client, io::error>> async_connect(string address) noexcept;               // (2)
static expected<client, io::error> connect(const string& address, const options& o);                  // (3)
static async::task<expected<client, io::error>> async_connect(string address, options o) noexcept;    // (4)
static expected<client, io::error> connect(const net::connection& transport, const options& o);       // (5)
static async::task<expected<client, io::error>> async_connect(net::connection transport,              // (6)
                                                              options o);
```

A session with a POP3 server: the connection, TLS from the first byte for `pop3s://`, port 995 or
`security::tls`; the greeting; CAPA; STLS when the security asks for it (`automatic` and `starttls`; a server
without STLS is `errc::starttls_unavailable`), CAPA again over TLS; the login when there is a user — SASL SCRAM
or PLAIN, the first the server offers ([mechanism](../mechanism.md)), else USER and PASS, APOP when the options ask
for it. A session without credentials is connected and not logged in.

- (1–4) The server of the address: `host[:port]`, `[v6]:port`, or a `pop3://` or `pop3s://` URL whose user and
  password are the credentials when the options have none.
- (5–6) Over a connection the program made (a tunnel, a pipe in memory); on a failure the session does not start
  and that connection is closed.

The options' timeout bounds the dial, the TLS handshake and the login together, then each reply's wait; their stop
ends the dial with `ECANCELED`.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where the server is |
| `transport` | a connection to it |
| `o` | the credentials, the mechanism, the security, TLS, the timeout, the stop |

## Return value

The session; the dial's error, TLS's, `errc::authentication_failed` for credentials refused, `errc::in_use` for a
maildrop held by another session, `errc::malformed_response` for a server that is no POP3 server or a reply line
past 8192 bytes without its CRLF, `net::errc::sasl_failed` for SCRAM whose exchange fails (a user or password
SASLprep refuses, a message of the server's that SCRAM refuses, a server that does not prove it knows the password),
`net::errc::invalid_url` for a URL that is not one, `std::errc::invalid_argument` for a user name or a password
holding CR, LF or NUL (`pop3://a%0D%0ADELE%201@host` would delete a message), before anything is sent.

An error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`pop3s://alice:s3cret@mail.example.com` reads `pop3s://mail.example.com`; an `@` of its path, query or fragment
stays. A text that does not parse, or parses without a host, loses everything from after the scheme's `://` (from
its start without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error
drops what the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as a
path, `http://u://x:pw@host/`, is shown whole, the password in it.

## Complexity

A few round trips.

## Exceptions

- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (5–6) `std::logic_error` when `transport` is empty (default-constructed); (6) throws it at the call, before a task
  is made.
- (2), (4) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "From: bob@example.com\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
    net::pop3::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::pop3::client::options o;
    o.security = net::pop3::security::none;  // the loopback, no TLS
    string url = string::concat("pop3://alice:secret@", l.local_endpoint().to_string());
    net::pop3::client c = net::pop3::client::connect(url, o).value();
    println("{}", c.status()->messages);
    auto refused = net::pop3::client::connect(
        string::concat("pop3://alice:wrong@", l.local_endpoint().to_string()), o);
    println("{}", refused.error().code() == net::pop3::errc::authentication_failed);
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
1
true
```

## See also

- [options](../client-options.md)
- [client](README.md)
