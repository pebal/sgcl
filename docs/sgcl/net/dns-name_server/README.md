[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › name_server

# sgcl::net::dns::name_server

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class name_server
        : public mixin::server<name_server> {
        public:
            using families = sgcl::families<net::family::server>;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::name_server` is a DNS server (RFC 1034, RFC 1035): authoritative for the
[zones](../dns-zone/README.md) put into it, and for the rest a caching resolver that forwards to upstreams (the
client's every transport: UDP, TCP, TLS, HTTPS) or resolves from the root itself; its answers decided first by the
program's hooks, a [blocklist](../dns-blocklist/README.md) and response policy zones. It serves over UDP and TCP (RFC
7766), TLS (RFC 7858) and HTTPS (RFC 8484), every face sharing the zones, the cache and the counters, and transfers
its zones to secondaries (AXFR, IXFR, NOTIFY, also over TLS) or is the secondary of others, TSIG-signed (RFC 8945)
when it is told keys; its resolver validates the upstreams' answers by DNSSEC when told to (`validate`). What BIND, Unbound,
dnsmasq, CoreDNS and Pi-hole are, in the program. Go's standard library has none; its `net` resolves only.

Its state — the zones, the cache, the counters, what it serves — is shared by its copies: a copy is the same server.
Its fields are its settings, each copy's own (copied with it), read when a [serve](serve.md) is called; its zones and
its blocklist change at any time ([put_zone](put_zone.md), [set_blocklist](set_blocklist.md)), and a query sees the
old or the new, never a mixture.

## Rules

- A query goes through, in order: the request read (FORMERR, NOTIMP, BADVERS for one that does not; a response is
  never answered); CHAOS (`id.server` and `hostname.bind` the `identity`, everything else REFUSED, `version.bind`
  never told); `on_query`; the blocklist; the policy zones' QNAME and client-IP triggers; the zones (the longest
  origin that holds the name, the view whose clients hold the client); for a name of none, the resolver, for a client
  of `recursion_clients` that asked for recursion (RD), else REFUSED with an Extended DNS Error (RFC 8914: 18
  Prohibited, 20 Not Authoritative); the policy zones' response-IP triggers; `on_answer`.
- **Who is served.** What a stranger may do differs by the request, and the defaults admit only the first:
  - Questions: a zone put without `clients` is answered to every client, as an authoritative server answers every
    resolver. A [zone_options](../dns-name_server-zone_options.md)`::clients` keeps a view to its networks,
    `on_query` refuses any question (deny: REFUSED, or no answer with `dns::drop`), and the resolver (`forward`,
    `forward_zones`, `recursive`, all off by default) answers only `recursion_clients`, by default the loopback and
    the private networks, every other client REFUSED (EDE 18).
  - Zone transfers: with `transfer_clients` empty, none but to the addresses of a zone's notify list, each of which
    may transfer that zone; every other client is REFUSED (EDE 18, "zone transfer refused"). `transfer_keys` asks a
    signature besides the address, never in its place.
  - Dynamic updates: with `update_clients` empty, none: every UPDATE is REFUSED (EDE 18, "UPDATE refused").
    `update_keys` asks a signature besides the address, never in its place. A NOTIFY is taken only from a primary of
    the secondary zone it names.

  Where keys are set, a request's signature is checked before its address (the TSIG rule below).
- Authoritative answers follow RFC 1034 §4.3.2: CNAME chains inside the server's zones (eight links at most),
  wildcards (RFC 4592), DNAME (RFC 6672), referrals with their glue (RFC 9471), negative answers with the SOA (RFC
  2308), and for a query with DO the RRSIGs and NSEC or NSEC3 proofs of a signed zone (RFC 4035, RFC 5155). The server
  serves signed zones; it does not sign.
- The resolver's cache keeps whole answers under their questions (never a record of one answer for another
  question): fresh for their least TTL clamped to `min_ttl` and `max_ttl`, NXDOMAIN and NODATA by their SOA
  (`max_negative_ttl` at most), a failure 5 s (RFC 9520); questions in flight together share one upstream query; an
  answer asked in the last tenth of its TTL is refreshed behind it (`prefetch`); with `serve_stale`, an expired answer
  answers when the upstreams fail (TTL 30, EDE 3, RFC 8767). Its size is the first serve()'s `cache_size`. It keeps
  no share by client: an answer serves every client that asks its question, so it is no client's, and a client that
  fills it (one allowed recursion asking for names of a zone of its own) pushes the other answers out, which costs
  their next question one upstream query, never a refusal; the cache stays within `cache_size` and 64 MB.
- An upstream that failed is passed over for 30 s while another of its list answers; the server's own addresses are
  never its upstreams. A query's EDNS Client Subnet never goes upstream (RFC 7871 §11.1).
- Over UDP an answer is cut at the payload (the client's, at most `udp_payload`): the additional section's RRsets
  first, then TC with the answer emptied (RFC 2181 §9, never a part of an RRset). Over a stream, 65535 bytes.
- Every response carries an OPT record when its query did (RFC 6891), a server cookie when the query had a client
  cookie and `cookies` is on (RFC 7873, RFC 9018), NSID when asked (RFC 5001), the EDE that applies, and padding over
  TLS and HTTPS when the query was padded (RFC 8467).
- `rate_limit` limits the responses a second to a client's network (/24, /56) and kind over UDP (BIND's RRL): past
  it every second one slips as an empty TC, the others are dropped; a client with a valid server cookie, and every
  stream, is never limited. It is off by default, as BIND's and Unbound's are: a rate that suits one server (a resolver
  of one site answers its own network many times a second) cuts another's clients off, so the program chooses it. Off,
  a source forged by a third party gets up to `udp_payload` bytes (1232) for a question of about 40, about 30 times,
  at any rate; DNS Cookies do not stop it for a query that carries none.
- With `update_keys`, an UPDATE must be signed by one of them and with `transfer_keys` an AXFR or IXFR by one of
  those (RFC 8945): one unsigned is REFUSED (EDE 18, "a TSIG key is required"), one of another operation's key
  REFUSED, one whose key is unknown or whose MAC does not verify NOTAUTH with an unsigned TSIG of BADKEY or BADSIG,
  one signed outside the 300 s of fudge NOTAUTH with BADTIME, signed, the server's time in it (§5.2.3). A signed
  request's answer is signed back, and every message of a transfer. An answer whose key was closed
  ([tsig_key::close](../dns-tsig_key/close.md)) after the request's check is never sent unsigned: it becomes the
  answer to a key the server does not know, NOTAUTH with an unsigned TSIG of BADKEY (§5.2.1, §5.3.2); in a transfer
  the message where the close is found and those after it become one such message, which ends the transfer, the
  signed messages before it sent as they were; `on_error` gets a line naming the key, the message of an
  `io::errc::closed` error. The clients' addresses (`update_clients`, `transfer_clients`, a zone's notify list) still
  apply. An empty handle among the keys (a default-constructed
  [tsig_key](../dns-tsig_key/README.md)) is never skipped: it is a field that does not read.
- The fields are read when a serve starts. One that does not read (an empty key, a name of `forward_zones` or
  `policy_zones` that does not read, an upstream's options) is the error of every serve form — [serve](serve.md) of
  an address, a socket or a listener, [serve_tls](serve_tls.md), [serve_https](serve_https.md),
  [put_secondary](put_secondary.md) — before it serves or sends anything; [doh](doh.md) throws
  `std::invalid_argument` at the call. No form runs on fields it could not read.
- With `validate`, the answers of the upstreams are validated from the trust anchors ([validator](../dns-validator/README.md)):
  a bogus or indeterminate one is answered SERVFAIL with its Extended DNS Error (RFC 8914: 6 DNSSEC Bogus, 7
  Signature Expired, 9 DNSKEY Missing…) and cached as a failure; a secure one is kept no longer than its signatures
  allow. The upstreams must pass DNSSEC records (a resolver that strips them makes every answer insecure). The
  server's own zones are not validated.
- A hook never waits: it runs on the path of the query. One that throws, or answers a record that does not read,
  makes a SERVFAIL and a line of `on_error`.
- A TCP or TLS connection past `max_connections` is closed at once, nothing read or sent (`0` is no limit); so is one
  past `max_connections_per_address`, the TCP and TLS connections one peer address holds at once (100 by default; `0`
  holds no address to a share). The address is the connection's remote address without its port, an IPv4-mapped
  IPv6 address taken as its IPv4 address; a connection without an IP address (a Unix socket's) counts in no address.
  Each connection is checked once, as it is accepted, under the server's lock: against `max_connections` first, then
  against its address's share, so one the server's limit refuses takes no place of its address. The places are
  counted once for the server, its copies and every serve of them, as the connections of `max_connections` are, and
  a connection's place is given back at its end, whatever ends it. UDP has no connections and no share
  (`rate_limit` is its limit). [serve_https](serve_https.md)'s connections are those of an `http::server` of its own,
  bounded by the same two fields but counted by that server for each `serve_https`, apart from the TCP and TLS
  connections: with `max_connections` not zero, the server holds at most `max_connections` TCP and TLS connections
  together, plus `max_connections` for each `serve_https` that runs; zero bounds none of them.
- The share is 100 by default because a resolver reuses its TCP connections (RFC 7766 §6.2) and never needs a hundred
  to one server. Behind a proxy every connection comes from the proxy's address; through a listener of
  [proxy_protocol::listen](../proxy_protocol/listen.md) the address is the header's source, the client the proxy saw.
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it can still take every place (lifting that takes a share per prefix, a /64 or a /24, beside the one per
  address); clients behind one NAT or proxy share one address's places, so a server for many of them raises the share
  or sets `0`. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit is closed
  after its handshake, and the handshakes in progress count in neither: the [TLS config](../tls/config.md)'s
  `max_handshakes` and `max_handshakes_per_address` bound them ([tls::listen](../tls/listen.md)).

## How it works

Each face is a task of the scheduler. Over UDP a task per socket reads the datagrams into a buffer of 64 KB of its own
and writes the response from another; over TCP and TLS a task per connection reads its queries one after another
and answers them as they finish, out of order, up to 64 in flight, its writes one at a time; DoH is a handler of
an `http::server`. What the server can answer at once — CHAOS, a hook's decision, the blocklist, a policy zone, an
authoritative answer, a fresh answer of the cache, a local zone — is answered on the worker that read the query,
from the zone's or the cache's bytes, with nothing waited for; a hook runs there too. A question that needs an
upstream (or the root) becomes a task of its own with a copy of the query (its response written into the worker's
buffer when it comes and kept at its own size), so that the socket's loop goes on; the questions in flight together
share one upstream query; at most 1000 such tasks, transfers and UPDATEs at once, and at most
`max_pending_per_address` of them (100 by default) for one peer address (past either SERVFAIL at once, EDE 22), and
[close](close.md) cancels their upstream exchanges at once. The places of each address are counted in a tree ordered
by the address (never hashed), a row per address with a question waiting, 64 bytes a row, dropped with its last: at
most 1000 rows, 64 000 bytes.

The zones and the blocklist are published as whole immutable objects: a query reads them with one atomic load and no
lock; [put_zone](put_zone.md) copies the server's list of origins (its cost grows with the number of zones, not their
records) and keeps, per zone, the differences of its last 64 versions for IXFR. A zone transfer out is made of the
version a client asks for, its messages built whole before they are written: memory about the zone's wire size for
the transfer's time. A DNS UPDATE makes the next version whole under the server's lock, as
[zone::apply](../dns-zone/apply.md) does: `O(n log n)` in the zone's records, each prerequisite and change one
lookup; a secondary reads a transfer whole before it builds the version (its records twice at most while it does, in
plain memory, at most a million of them, about 300 bytes each, which the collector's trigger does not count), and
gives back what it read when the refresh ends, whether the transfer failed, was refused, was up to date or was
applied. UPDATEs build one at a time: one refused by its opcode, its question or its client (`update_clients`) is
answered as it comes and never waits, and at most 16 allowed ones are held at once (the one building and those
waiting for it); past them an UPDATE is answered SERVFAIL at once (EDE 0) and counted as failed, so no client takes
the server's places for questions in flight.

The cache holds at most `cache_size` answers and 64 MB of them in all (an answer's message, the places of its TTLs,
its key), and evicts the least recently used ([concurrent::cache](../../concurrent/cache/README.md)), each kept as the
upstream's message rewritten once (its id, its OPT record left out, the places of its TTLs remembered), served by
copying it and writing the TTLs aged: no parse per hit.

A TSIG costs a signed request one HMAC pass over the request and one over the answer; a signed transfer one pass per
message, each message's MAC chained to the one before. A secondary's transfer in (`secondary_options::key`) takes up
to 99 unsigned messages between two signed ones (RFC 8945 §5.3.1), each fed into the next signed one's MAC as it
comes and nothing of it kept, the first and the last signed. With `validate`, an upstream's answer is validated in its
question's task before it is cached: at once when the validator holds the keys of its chain, else after fetching them
through the server's own cache and upstreams ([validator](../dns-validator/README.md#how-it-works)); a query with CD
set gets the upstream's answer unvalidated (RFC 4035 §3.2.2).

The places of each address of `max_connections_per_address` are counted in a table of the server's, a tree ordered by
the address under the server's lock, never hashed (the addresses come from the peers): a row per address holding a TCP
or TLS connection, 64 bytes a row, dropped with the address's last connection, so the table keeps nothing of a client
that left and holds no more rows than open connections: at most `max_connections` when it is not zero (64 000 bytes at
the default 1000 connections from as many addresses), with it zero as many as the connections open. [serve_https](serve_https.md)'s connections are counted in its `http::server`'s
table of the same form, one per serve. A connection's entry and its end each cost O(log rows) comparisons and make or
free at most one row, under the lock its accept already takes; with the share zero nothing is counted.

For one program's own names, [dns::lookup](../dns/README.md) with `dns::options` asks a server directly; a few names
to answer differently are a hook, many are a zone.

## Member types

| Type | Definition |
|---|---|
| [zone_options](../dns-name_server-zone_options.md) | a zone's place in the server: the clients of its view, the secondaries to notify |
| [secondary_options](../dns-name_server-secondary_options.md) | a secondary zone's primaries, file, clients, notify list, whether it is a catalog |
| [statistics](../dns-name_server-statistics.md) | the counters of [stats](stats.md) |

## Member objects

| Member | Description |
|---|---|
| `forward` | recursion through these upstreams ([dns::options](../dns-options.md): servers, timeout, attempts, TLS); servers empty: `/etc/resolv.conf`'s; none by default: no recursion but `forward_zones`' |
| `forward_zones` | a domain's own upstreams, the longest match first: `ns.forward_zones["corp.internal."] = {.servers = {"10.0.0.53"}}`; empty by default |
| `recursive` | resolution from the root (RFC 1034 §5.3.3, the question minimised, RFC 9156) for the names no zone and no upstream covers; false by default |
| `root_hints` | `recursive`'s root servers; empty by default: IANA's |
| `recursion_clients` | who may ask for recursion; by default the loopback and the private networks (127/8, ::1, 10/8, 172.16/12, 192.168/16, 100.64/10, fc00::/7, fe80::/10) |
| `cache_size` | the answers the cache keeps (the first serve()'s), within 64 MB of them in all; 100000 by default; 0: none |
| `min_ttl`, `max_ttl` | a cached answer's TTL raised to the first, lowered to the second; 0 and 24 h by default |
| `max_negative_ttl` | NXDOMAIN and NODATA kept at most this; 1 h by default |
| `serve_stale` | how long after its TTL an expired answer answers when the upstreams fail (RFC 8767); zero by default: never |
| `prefetch` | an answer asked in the last tenth of its TTL refreshed in the background; true by default |
| `dns64` | AAAA made of A under this prefix (RFC 6147, RFC 6052: /32, /40, /48, /56, /64, /96), and the PTR of such an address a CNAME to its in-addr.arpa; none by default |
| `local_zones` | `localhost.`, `invalid.`, `test.`, `onion.`, `home.arpa.` and the reverse zones of RFC 6303 and RFC 7793 answered here, never sent upstream (a zone or forward zone of the program's wins); true by default |
| `on_query` | `decision<dns::answer>(const dns::query&)`: before everything else; allow goes on, deny answers its code (0: REFUSED; `dns::drop`: nothing) with EDE 15 or 18 and its reason, replace answers its value |
| `on_answer` | `decision<dns::answer>(const dns::query&, const dns::answer&)`: every answer before it is sent, the cache's as it was |
| `use_client_subnet` | views and hooks see the EDNS Client Subnet's address as the client, and the answer carries the subnet back with its scope (RFC 7871 §7); false by default |
| `policy_zones` | origins of zones of this server applied as response policy (RPZ), in order, and not served as data; empty by default |
| `transfer_clients` | who may AXFR and IXFR every zone; empty by default: a zone's notify list alone |
| `update_clients` | who may send DNS UPDATE (RFC 2136) to the server's primary zones; empty by default: nobody |
| `transfer_keys` | [TSIG keys](../dns-tsig_key/README.md): a transfer (AXFR, IXFR) must be signed by one of them besides coming from an address `transfer_clients` or the zone's notify list holds, its messages signed back; empty by default: `transfer_clients`' rule alone. An empty handle among them is the serve's error `EINVAL` |
| `update_keys` | TSIG keys: an UPDATE must be signed by one of them besides coming from an address of `update_clients`, its answer signed back; empty by default: none needed, the address alone deciding. An empty handle among them is the serve's error `EINVAL` |
| `validate` | the upstreams' answers validated by DNSSEC (RFC 4035 §5): bogus and indeterminate answered SERVFAIL with their EDE, secure kept no longer than their signatures allow; false by default |
| `validator` | with `validate`, the [validator](../dns-validator/README.md): its anchors and its keys' cache; none by default: the process's, from the root's anchors |
| `udp_payload` | the most the server sends over UDP; 1232 by default (DNS Flag Day 2020) |
| `rate_limit` | responses a second to one client network over UDP; 0 by default: no limit |
| `max_connections` | TCP and TLS connections at once, and the connections of each [serve_https](serve_https.md) at once, counted apart; 1000 by default; zero: none |
| `idle_timeout` | a stream connection without a query closed after it (RFC 7766 §6.2.3); 10 s by default |
| `identity` | NSID's and CHAOS's `id.server`; empty by default: none told |
| `cookies` | DNS Cookies (RFC 7873, RFC 9018); true by default |
| `on_error` | a hook's exception, a bad record of a hook, a transfer's failure, a response answered BADKEY because its key closed; a line on stderr by default |
| `max_connections_per_address` | the TCP and TLS connections one peer address holds at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none), and its share of each [serve_https](serve_https.md)'s connections, counted apart; one past them is closed at once, as one past `max_connections`; 100 by default; zero: none |
| `max_pending_per_address` | the questions one peer address keeps waiting on upstreams or the root at once, its transfers and UPDATEs among them, over UDP, TCP, TLS and DoH alike (its address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's peer counted in none); one past them is answered SERVFAIL at once (EDE 22), as one past the server's 1000; 100 by default, so that one address never takes every place of the others; zero: none. What it does not catch: a question over UDP counts for its source address before anything verifies the source (no valid server cookie is required), so a peer that forges another address's source spends that address's share; every client behind one forwarding resolver or NAT shares one address's 100 places; an IPv6 client with many addresses (those of its /64) gets a share for each. Lifting these would take a verified source before the count (TCP, or server cookies required) and a share by network |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dns-name_server.md) | a server, with nothing in it; a copy |

#### Zones

| Function | Description |
|---|---|
| [put_zone](put_zone.md) | a zone answered from now on, in place of its origin's |
| [put_secondary, async_put_secondary](put_secondary.md) | a zone transferred from primaries and kept fresh |
| [erase_zone](erase_zone.md) | every view of an origin taken out |
| [find_zone](find_zone.md) | the version of an origin |
| [zones](zones.md) | every zone and view |
| [set_blocklist](set_blocklist.md) | the blocklist in use |

#### Serving

| Function | Description |
|---|---|
| [serve, async_serve](serve.md) | UDP and TCP on an address; a socket or a listener of the program's |
| [serve_tls, async_serve_tls](serve_tls.md) | DNS over TLS |
| [serve_https, async_serve_https](serve_https.md) | DNS over HTTPS of its own |
| [doh](doh.md) | DNS over HTTPS as a handler of the program's http::server |
| [shutdown, async_shutdown](shutdown.md) | gracefully: the answers in flight finished |
| [close](close.md) | at once |

#### Cache and counters

| Function | Description |
|---|---|
| [flush_cache](flush_cache.md) | the cache's answers, or a name's and those under it, forgotten |
| [stats](stats.md) | the counters |

#### From net::mixin::server

[mixin::server](../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for. The
server's own [serve](serve.md) of an address, `":53"` by default, and of a UDP socket hides the mixin's; a
using-declaration brings back the rest.

| Function | Description |
|---|---|
| [serve](../mixin/server/serve.md) | serves a listener on the calling thread |
| [serve_tls](../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles are the same server |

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
@     SOA   ns1 hostmaster 1 3600 600 86400 300
      NS    ns1
ns1   A     127.0.0.1
www   A     192.0.2.10
      AAAA  2001:db8::10
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    vector<net::ip_address> addresses = net::dns::lookup("www.example.test.", o).value();
    for (auto& a : addresses) {
        println("{}", a);
    }
    ns.close();
}
```

Output:

```text
192.0.2.10
2001:db8::10
```

## See also

- [family::server](../family/server.md): the family it declares
- [zone](../dns-zone/README.md), [record](../dns-record/README.md): what it answers from
- [blocklist](../dns-blocklist/README.md): names answered as blocked
- [query](../dns-query.md), [answer](../dns-answer.md): its hooks' fact and subject
- [dns](../dns/README.md): the client
