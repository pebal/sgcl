[sgcl](../../README.md) › [net](../README.md) › [dns](README.md)

# sgcl::net::dns::lookup_tlsa, async_lookup_tlsa

```cpp
static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port);                          // (1)
static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port,                           // (2)
                                                     const options& o);
static expected<vector<tlsa>, io::error> lookup_tlsa(const string& host, uint16_t port,                           // (3)
                                                     const string& protocol, const options& o);
static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host,                              // (4)
                                                                        uint16_t port,
                                                                        async::stop_token stop = {}) noexcept;
static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host,                              // (5)
                                                                        uint16_t port,
                                                                        options o,
                                                                        async::stop_token stop = {}) noexcept;
static async::task<expected<vector<tlsa>, io::error>> async_lookup_tlsa(string host,                              // (6)
                                                                        uint16_t port,
                                                                        string protocol,
                                                                        options o,
                                                                        async::stop_token stop = {}) noexcept;
```

The TLSA records of a service, `_<port>._<protocol>.<host>.` (RFC 6698 §3), always validated by DNSSEC, since DANE
means nothing without it (RFC 7671 §4): the records when DNSSEC secures them; an empty list when the name provably
has none or lies outside every signed zone (insecure: no DANE, RFC 7672 §2.2); an error when the answer is bogus —
the client must not connect then (RFC 7671 §4). Only the records at the end of the service name's own chain count;
records of an unknown usage, selector or matching type are dropped (RFC 7671 §4.1). What a client gives TLS as
[tls::config](../tls/config.md)`::dane`.

- The protocol is `"tcp"` but in (3, 6).
- (1, 4) The servers of `/etc/resolv.conf` and the process's validator; the others `o`'s, `dnssec` set whatever it
  says.
- (1–3) Wait on the calling thread; (4–6) the same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `host` | the server's name, with or without its trailing dot |
| `port` | its port |
| `protocol` | `"tcp"`, `"udp"` (DTLS), `"sctp"` |
| `o` | the servers and the [validator](../dns-validator/README.md) ([dns::options](../dns-options.md)) |
| `stop` | ends the lookup when stopped; none by default |

## Return value

The usable [tlsa](../dns-tlsa/README.md) records (an empty vector for none or insecure), or the
[io::error](../../io/error/README.md): `net::errc::dnssec_bogus` for a bogus answer, with the reason in its path;
for an indeterminate one, the error of the fetch that failed; the transport's.

## Complexity

[ask](ask.md)'s with `dnssec`.

## Exceptions

- (1–3) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (4–6) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@      SOA    ns1 hostmaster 1 3600 600 86400 300
       NS     ns1
       DNSKEY 257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
       RRSIG  DNSKEY 15 2 300 20600101000000 20260101000000 15738 example.test. (
              6ld4Ljh1YCklW+J4O0HHl9X3dzIn00dwMQYpV/kOzI9U+r/MJH2FCGQU
              bJwzW/kol21DU+rqoG4rJPk+/xpLBQ== )
ns1    A      127.0.0.1
www    A      192.0.2.10
       RRSIG  A 15 3 300 20600101000000 20260101000000 15738 example.test. (
              ToC3VOo+WnK7wUVk23lGPZo9y79JxBM9IVedht6C/aUUF3vLswuuwzF8
              THDirdXT6riYMQ3145CqlLlAD9UcAQ== )
_443._tcp.www TLSA 3 1 1 (
              ed422cda6171562c6556732af6ee3dab87a1c2a5cbd682b60fea872b6c672f9f )
       RRSIG  TLSA 15 5 300 20600101000000 20260101000000 15738 example.test. (
              09dfdd81QRQlMn+9zG8UTMH3KL+wWs4wyztcXKjkxglHPNoSaCxs5mkV
              m7XUQxfZang/iAYL512Tly5je7cJBQ== )
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    // the zone's DS as the trust anchor: what its parent would publish
    net::dns::record anchor = net::dns::record::parse(
        "example.test. DS 15738 15 2 "
        "DA046EE95A50A80522EA91EC20D0B43495C2756E566DE5A7F80EC8575D7884BE").value();
    net::dns::validator v({.trust_anchors = {anchor}, .dns = o});
    o.dnssec = true;
    o.validator = v;
    vector<net::dns::tlsa> records = net::dns::lookup_tlsa("www.example.test", 443, o).value();
    for (auto& t : records) {
        println("{} {} {} {}", int(t.usage), int(t.selector), int(t.matching), t.data.size());
    }
    ns.close();
}
```

Output:

```text
3 1 1 32
```

The records given to a TLS client, DANE-EE: the server's key is the record's, and its name, its issuer and the
system's roots are not looked at.

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/tls.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@      SOA    ns1 hostmaster 1 3600 600 86400 300
       NS     ns1
       DNSKEY 257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
       RRSIG  DNSKEY 15 2 300 20600101000000 20260101000000 15738 example.test. (
              6ld4Ljh1YCklW+J4O0HHl9X3dzIn00dwMQYpV/kOzI9U+r/MJH2FCGQU
              bJwzW/kol21DU+rqoG4rJPk+/xpLBQ== )
ns1    A      127.0.0.1
www    A      192.0.2.10
       RRSIG  A 15 3 300 20600101000000 20260101000000 15738 example.test. (
              ToC3VOo+WnK7wUVk23lGPZo9y79JxBM9IVedht6C/aUUF3vLswuuwzF8
              THDirdXT6riYMQ3145CqlLlAD9UcAQ== )
_443._tcp.www TLSA 3 1 1 (
              ed422cda6171562c6556732af6ee3dab87a1c2a5cbd682b60fea872b6c672f9f )
       RRSIG  TLSA 15 5 300 20600101000000 20260101000000 15738 example.test. (
              09dfdd81QRQlMn+9zG8UTMH3KL+wWs4wyztcXKjkxglHPNoSaCxs5mkV
              m7XUQxfZang/iAYL512Tly5je7cJBQ== )
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    // the zone's DS as the trust anchor: what its parent would publish
    net::dns::record anchor = net::dns::record::parse(
        "example.test. DS 15738 15 2 "
        "DA046EE95A50A80522EA91EC20D0B43495C2756E566DE5A7F80EC8575D7884BE").value();
    net::dns::validator v({.trust_anchors = {anchor}, .dns = o});
    o.dnssec = true;
    o.validator = v;
    vector<net::dns::tlsa> records = net::dns::lookup_tlsa("www.example.test", 443, o).value();
    ns.close();

    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", server_cfg);
    async::go([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;  // the listener closed before the handshake ended
        }
        if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
    }(l));
    net::tls::config cfg = {.server_name = "www.example.test", .dane = records};
    net::connection c = net::tls::connect(l.local_endpoint().to_string(), cfg).value();
    println("{}", net::tls::state_of(c)->dane.has_value());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
```

## See also

- [tlsa](../dns-tlsa/README.md): a record, matched against a certificate
- [tls::config](../tls/config.md): `dane`
- [smtp::options](../smtp/options.md): `dane`, which looks the exchangers' records up itself
- [sgcl::net::dns](README.md)
