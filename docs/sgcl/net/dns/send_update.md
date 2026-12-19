[sgcl](../../README.md) › [net](../README.md) › [dns](README.md)

# sgcl::net::dns::send_update, async_send_update

```cpp
static expected<void, io::error> send_update(const update& u);                                            // (1)
static expected<void, io::error> send_update(const update& u,                                             // (2)
                                             const update_options& o);
static async::task<expected<void, io::error>> async_send_update(update u,                                 // (3)
                                                                async::stop_token stop = {}) noexcept;
static async::task<expected<void, io::error>> async_send_update(update u,                                 // (4)
                                                                update_options o,
                                                                async::stop_token stop = {});
```

Sends a dynamic update (RFC 2136) to the zone's primary and gives its answer: what `nsupdate` does, from a program
— a DHCP server's names, an ACME client's `_acme-challenge` records, a service registering itself. The
[update](../dns-update.md) holds the zone, the prerequisites and the changes; the server applies them all or none. Signed
with a [TSIG key](../dns-tsig_key/README.md) when [update_options](../dns-update_options.md)`::key` names one, and
then only an answer signed by the key counts. Go has no DNS UPDATE in its standard library; miekg/dns builds the
message.

- (1, 3) The primary from the zone's SOA, unsigned; (2, 4) `o`'s server, key, timeout and resolver.
- (1–2) Wait on the calling thread; (3–4) the same for a task, a stop of `stop` ending it with `ECANCELED` unless
  the server's NOERROR came first.
- (2, 4) A key in `o` that is an empty handle (a default-constructed [tsig_key](../dns-tsig_key/README.md)) is the
  program's mistake, refused at the call, never sent unsigned.

## How it works

With no zone named, the zone is the first name's, found by its SOA (an SOA question walking up the name through
`o.dns`); with no server, the primary is the SOA's MNAME (RFC 2136 §4), looked up the same way. The message is built
once — the zone, the prerequisites (§2.4) and the changes (§2.5) — and sent over UDP with a random id, over TCP when
it is longer than 512 bytes or the answer comes truncated, over TLS to a `tls://` server. With a key the message is
signed (RFC 8945: an HMAC over the message and the TSIG's variables, about 0.85 µs to sign and verify an answer of
300 bytes), and over UDP an answer that is not this update's, or whose TSIG does not verify, is waited past (RFC 8945
§5.4) until `o.timeout`: a spoofed datagram cannot end the exchange; the server's unsigned BADKEY or BADSIG is
reported once nothing better came. A stop closes the socket of the exchange: a call that has not succeeded by then ends
with `ECANCELED`, whatever the stop interrupted (the send, the wait for the answer, over UDP or a stream); a stop that
comes after the server's NOERROR was read leaves the success, since the server has applied the update.

## Parameters

| Parameter | Description |
|---|---|
| `u` | the zone, the prerequisites and the changes ([update](../dns-update.md)) |
| `o` | the primary, the key, the timeout, the resolver ([update_options](../dns-update_options.md)) |
| `stop` | ends the exchange when stopped; none by default |

## Return value

Nothing when the server answered NOERROR, or the [io::error](../../io/error/README.md):

- `net::errc::dns_prerequisite_failed` for a prerequisite that did not hold (YXDOMAIN, YXRRSET, NXDOMAIN, NXRRSET,
  the rcode's name in the path); `net::errc::dns_refused` for REFUSED, NOTAUTH and NOTZONE; `server_failure` for
  SERVFAIL; `server_misbehaving` for other codes;
- `net::errc::tsig_failed` for a TSIG the server refused (BADSIG, BADKEY, BADTIME, the server's time in the path of
  BADTIME) and an answer whose TSIG does not verify;
- `io::errc::closed` for a key closed by [tsig_key::close](../dns-tsig_key/close.md): before any packet, or when the
  answer's TSIG is to be checked;
- `EINVAL` for an update that cannot be sent: a record that does not read, a prerequisite both with and without
  data for one name and type; `EPROTONOSUPPORT` for a server over HTTPS;
- `net::errc::no_data` when no SOA was found above the first name, the lookup's errors, `ETIMEDOUT` past
  `o.timeout`, `ECANCELED` for a stop before a NOERROR, the transport's.

## Complexity

One exchange, and a lookup of the SOA and of the primary's address when they are not given.

## Exceptions

- (2, 4) `std::invalid_argument` ("sgcl::net::dns::send_update: an empty tsig key") when `o.key` holds an empty
  handle, at the call: (4) before its task is made.
- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@     SOA   ns1 hostmaster 1 3600 600 86400 300
      NS    ns1
      MX    10 mail
ns1   A     127.0.0.1
www   A     192.0.2.10
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    net::dns::update_options to = {.server = u.local_endpoint().to_string()};
    net::dns::record api = {"api.example.test.", net::dns::type::a, 300, "192.0.2.20"};
    auto added = net::dns::send_update({.zone = "example.test.", .add = {api}}, to);
    println("{} {}", added.has_value(), net::dns::lookup("api.example.test.", o).value()[0]);

    // www exists: the prerequisite fails, nothing changes
    net::dns::record www = {"www.example.test.", net::dns::type::a, 300, "192.0.2.11"};
    auto refused = net::dns::send_update(
        {.zone = "example.test.", .names_not_in_use = {"www.example.test."}, .add = {www}}, to);
    println("{}", refused.error().message());
    ns.close();
}
```

Output:

```text
true 192.0.2.20
dns update YXDOMAIN: DNS UPDATE prerequisite failed
```

Signed with a TSIG key the server knows; an update without it is refused.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.update_clients = net::ip_set("127.0.0.1");
    net::dns::tsig_key key = net::dns::tsig_key::generate("update-key.");
    ns.update_keys = {key};
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@     SOA   ns1 hostmaster 1 3600 600 86400 300
      NS    ns1
      MX    10 mail
ns1   A     127.0.0.1
www   A     192.0.2.10
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    net::dns::update_options to = {.server = u.local_endpoint().to_string(), .key = key};
    net::dns::record api = {"api.example.test.", net::dns::type::a, 300, "192.0.2.20"};
    net::dns::update change = {.zone = "example.test.", .add = {api}};
    println("{}", net::dns::send_update(change, to).has_value());
    to.key = nullopt;
    println("{}", net::dns::send_update(change, to).error().message());
    ns.close();
}
```

Output:

```text
true
dns update REFUSED: DNS UPDATE refused
```

## See also

- [update](../dns-update.md), [update_options](../dns-update_options.md)
- [tsig_key](../dns-tsig_key/README.md): a signed update
- [name_server](../dns-name_server/README.md): `update_clients`, `update_keys`, the server's side
- [sgcl::net::dns](README.md)
