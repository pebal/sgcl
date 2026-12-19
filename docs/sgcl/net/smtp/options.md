[sgcl](../../README.md) › [net](../README.md) › [smtp](README.md)

# sgcl::net::smtp::options

```cpp
#include <sgcl/net/smtp/envelope.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::smtp {
    struct options {
        string username;
        crypto::secret_text password;
        crypto::secret_text oauth_token;
        string auth;
        string hostname;
        tls::config tls;
        bool starttls = true;
        bool require_tls = false;
        bool allow_insecure_auth = false;
        duration connect_timeout = 30 * second;
        duration timeout = duration::zero();
        uint16_t port = 0;
        net::dns::options dns;
        optional<dkim::signer> dkim;
        dkim::sign_options dkim_options;
        bool mta_sts = true;
        optional<mta_sts::cache> mta_sts_cache;
        optional<tls_rpt::recorder> tls_report;
        async::stop_token stop;
        bool null_sender = false;
        bool dane = true;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::smtp::options` is how a client talks to its server: the credentials, TLS, the waits, the stop. A plain
struct, its fields set by name; the forms without it take its defaults: no credentials beyond the URL's,
STARTTLS when offered, the waits of RFC 5321.

`password` and `oauth_token` are [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets them
unchanged, in an assignment or a designated initializer, a `string` by name, `crypto::secret_text(s)`, and they are
read through `as_string_view()`. A session zeroes its copy of both as soon as AUTH is over, in success or failure,
and a connect that fails before AUTH (the dial, TLS, the greeting, EHLO, STARTTLS) zeroes them before it returns;
SCRAM's prepared password is zeroed when the exchange ends, however it ends. A URL's password is percent-decoded
straight into the secret. A line that carries the password or the token (AUTH PLAIN's, LOGIN's answers, XOAUTH2's,
SCRAM's client-final message with its proof) is built once, at its final size, in a buffer that zeroes its bytes,
written from there (the rest of a partial write sent by the same step) and zeroed as soon as it is written, before
the reply is read, a failed write included: no copy of it is made in a string, managed or not.

## Member objects

| Member | Description |
|---|---|
| `username`, `password` | the credentials of AUTH, the password a `crypto::secret_text`; empty: the URL's, or no AUTH; never sent by [deliver](deliver.md), whose exchangers are not authenticated to |
| `oauth_token` | a bearer token, a `crypto::secret_text`, for XOAUTH2 (RFC 7628's form), with `username`; never sent by [deliver](deliver.md) either |
| `auth` | the mechanism to use, `"SCRAM-SHA-256"`, `"SCRAM-SHA-256-PLUS"`, `"SCRAM-SHA-1"`, `"SCRAM-SHA-1-PLUS"` ([sasl](../sasl/README.md)), `"PLAIN"`, `"LOGIN"` or `"XOAUTH2"`; empty: XOAUTH2 with a token, else SCRAM-SHA-256, SCRAM-SHA-1 (each -PLUS over TLS when offered), PLAIN, LOGIN, as the server offers |
| `hostname` | the name EHLO gives; empty: this host's name when it is a domain, else the connection's address as a literal (`[127.0.0.1]`); one holding a control or a space is refused (`EINVAL`) |
| `tls` | the [tls::config](../tls/config.md) of STARTTLS and `smtps://`: the roots, a client certificate, a session cache; the server's name from the URL when it has none. [deliver](deliver.md) checks an exchanger's certificate against its roots only under an MTA-STS policy of `enforce`, and after the handshake for TLS-RPT otherwise |
| `starttls` | upgrade a plain connection when the server offers STARTTLS; `true` by default |
| `require_tls` | fail with `errc::smtp_tls_required` rather than go on in clear text; `false` by default |
| `allow_insecure_auth` | AUTH over a connection without TLS; `false` by default |
| `connect_timeout` | the dial; 30 s by default |
| `timeout` | every wait for the server; zero by default: RFC 5321 §4.5.3.2's (5 minutes for the greeting, MAIL and RCPT, 2 for DATA, 3 for each block of data, 10 for its end) |
| `port` | [deliver](deliver.md)'s port of the exchangers; zero: 25 |
| `dns` | [deliver](deliver.md)'s [resolver](../dns-options.md) of MX records |
| `dkim` | a [dkim::signer](../dkim/signer/README.md): every message the client sends signed with it before DATA ([dkim::sign](../dkim/signer/sign.md)); none by default. An empty handle (a default-constructed signer) is refused at the call with `std::invalid_argument` by [send](send.md), [deliver](deliver.md) and [client::connect](client/connect.md), never taken as none |
| `dkim_options` | how: the [sign_options](../dkim/sign_options.md); relaxed both ways, the recommended fields, by default |
| `mta_sts` | [deliver](deliver.md) applies each recipient domain's [MTA-STS](../mta_sts/README.md) policy (RFC 8461): under `enforce` only the exchangers its patterns name, only over STARTTLS with a certificate verified for their names; `true` by default |
| `mta_sts_cache` | where deliver keeps the policies between deliveries, a [mta_sts::cache](../mta_sts/cache/README.md); none by default: the process's |
| `tls_report` | a [tls_rpt::recorder](../tls_rpt/recorder/README.md) into which deliver records every session with an exchanger, its TLS's success or failure (RFC 8460); none by default: nothing recorded |
| `stop` | ends any wait with `ECANCELED`, the connection closed |
| `null_sender` | a message with neither Sender nor From sent from the null path `<>`, as a bounce or a delivery status notification is (RFC 5321 §4.5.5); `false` by default: such a message is refused with `EINVAL` before anything is sent |
| `dane` | deliver: DANE for SMTP (RFC 7672). The MX records are asked validated by DNSSEC, and only those of the domain's own name count; for an exchanger of a secure MX its TLSA records are looked up, validated ([dns::lookup_tlsa](../dns/lookup_tlsa.md)): DANE-EE and DANE-TA records make STARTTLS required and the chain checked against them, before MTA-STS, the exchanger's address taken through the validating resolver; a secure non-empty TLSA RRset of no usable record (PKIX-* only, unusable for SMTP) makes STARTTLS required, unauthenticated (§2.2). A domain without DNSSEC, or an exchanger without TLSA records, goes as without DANE (opportunistic TLS, MTA-STS). A bogus MX or TLSA, or one the validator could not check (its own DS or DNSKEY questions failed: indeterminate), defers the delivery, a temporary failure, as Postfix's `dane` mode does. `true` by default: every delivery asks its MX and its exchangers' TLSA records validated |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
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

    net::smtp::options o;
    o.require_tls = true;
    auto r = net::smtp::client::connect(url, o);
    println("{}", r.error().message());
    srv.close();
    serving.wait();
}
```

Output:

```text
smtp STARTTLS the server offers no STARTTLS: TLS required but not available
```

A message without a sender, refused, then sent from the null path:

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.handle([](net::smtp::message m) {
        println("MAIL FROM:<{}>", m.envelope().from);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());

    encoding::email bounce({.to = {"alice@example.com"}, .subject = "Undelivered mail"});
    println("{}", net::smtp::send(url, bounce).error().message());
    net::smtp::options o;
    o.null_sender = true;
    println("{}", net::smtp::send(url, bounce, o)->reply.code);
    srv.close();
    serving.wait();
}
```

Output:

```text
smtp the message has no sender (From or Sender): Invalid argument
MAIL FROM:<>
250
```

## See also

- [send](send.md), [client::connect](client/connect.md), [deliver](deliver.md): what take them
- [smtp](README.md)
