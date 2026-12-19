[sgcl](../README.md) › net

# sgcl::net

```cpp
#include <sgcl/net.h>   // namespace sgcl::net
```

What Go has in `net`, `net/netip` and `net/url`: IP addresses and networks as values, TCP and unix stream sockets,
UDP with multicast, the machine's interfaces, names (the system's resolver for addresses, a stub resolver of the module's own for MX, TXT, SRV, NS, CNAME and any question, over UDP, TCP, TLS or HTTPS, validating by DNSSEC when asked, and DNS UPDATE signed with TSIG), multicast DNS and DNS-SD (the services of the link, browsed and published),
and URLs by the WHATWG URL Standard; HTTP/1.1 and HTTP/2 in [net::http](http/README.md)
(`#include <sgcl/net/http.h>`), IMAP in [net::imap](imap/README.md) (`#include <sgcl/net/imap.h>`), POP3 in [net::pop3](pop3/README.md) (`#include <sgcl/net/pop3.h>`), LDAP in [net::ldap](ldap/README.md) (`#include <sgcl/net/ldap.h>`), JSON-RPC 2.0 in [net::jsonrpc](jsonrpc/README.md) (`#include <sgcl/net/jsonrpc.h>`), AMQP 0-9-1 in [net::amqp](amqp/README.md) (`#include <sgcl/net/amqp.h>`), NATS in [net::nats](nats/README.md) (`#include <sgcl/net/nats.h>`), MQTT in [net::mqtt](mqtt/README.md) (`#include <sgcl/net/mqtt.h>`), SMTP in [net::smtp](smtp/README.md) (`#include <sgcl/net/smtp.h>`) with the checks of a message's origin, [net::spf](spf/README.md), [net::dkim](dkim/README.md), [net::dmarc](dmarc/README.md) and [net::arc](arc/README.md), and a sender's [net::mta_sts](mta_sts/README.md) and [net::tls_rpt](tls_rpt/README.md), TLS 1.3 (and a client's TLS 1.2) in [net::tls](tls/README.md) (`#include <sgcl/net/tls.h>`, on
[crypto](../crypto/README.md)), SSH's client and server in [net::ssh](ssh/README.md) (`#include <sgcl/net/ssh.h>`), SFTP over it in [net::sftp](sftp/README.md) (`#include <sgcl/net/sftp.h>`), certificates from an ACME CA in [net::acme](acme/README.md) (`#include <sgcl/net/acme.h>`), WebDAV in [net::webdav](webdav/README.md) (`#include <sgcl/net/webdav.h>`), the time of a server, plain or under NTS, in [net::ntp](ntp/README.md) (`#include <sgcl/net/ntp.h>`), DTLS in [net::dtls](dtls/README.md) (`#include <sgcl/net/dtls.h>`), SNMP in [net::snmp](snmp/README.md) (`#include <sgcl/net/snmp.h>`), the PROXY protocol of load balancers in [net::proxy_protocol](proxy_protocol/README.md) (`#include <sgcl/net/proxy_protocol.h>`), an ICMP echo in [ping](ping.md) (`#include <sgcl/net/ping.h>`), tokens of an OAuth 2.0 server in [net::oauth2](oauth2/README.md) (`#include <sgcl/net/oauth2.h>`), sign-in by OpenID Connect in [net::oidc](oidc/README.md) (`#include <sgcl/net/oidc.h>`) and by SAML 2.0 in [net::saml](saml/README.md) (`#include <sgcl/net/saml.h>`), S3 both ways in [net::s3](s3/README.md) (`#include <sgcl/net/s3.h>`) on AWS Signature Version 4 in [net::sigv4](sigv4/README.md), and gRPC in [net::grpc](grpc/README.md) (`#include <sgcl/net/grpc.h>`). The module depends on [core](../core/README.md), on [async](../async/README.md), whose
reactor, timers, blocking pool, `select` and stop tokens carry it, and on [io](../io/README.md), whose errors and
streams it uses: a [connection](connection/README.md) is a stream of io as it is, so `io::copy`, a
[buffered_reader](../io/buffered_reader/README.md) and every function over a reader or a writer take it.

The idea it rests on is that a connection is a handle and an address is a value. A [connection](connection/README.md), a
[listener](listener/README.md) and a [udp::socket](udp-socket/README.md) are handles of one word, a `tracked_ptr` to the object
inside, as a [string](../core/string/README.md) is: a copy is the same connection, as a `*net.TCPConn` is in Go, and a
handle passed into a task by value keeps the connection alive for as long as the task runs. An
[ip_address](ip_address/README.md) is thirty-two bytes, trivially copyable: nothing is allocated to parse, copy or compare
one. The protocols that make the handles — [tcp](tcp/README.md), [udp](udp/README.md), [unix_domain](unix_domain/README.md) — and the
resolver, [dns](dns/README.md), are classes of static functions: `net::tcp::connect(...)`, `net::dns::lookup(...)`;
so is [socks5](socks5/README.md), a connection through a SOCKS5 proxy, `net::socks5::connect(proxy, target)`, and the proxy
itself, [socks5::server](socks5-server/README.md). A [simulated_network](simulated_network/README.md), installed by a test,
takes their place: the hosts, the latencies and the partitions of a network in memory, on the manual clock, with the
code under test unchanged.

Errors are values. Everything returns an `expected<T, io::error>` ([io::error](../io/error/README.md)): the value, or the
code, the operation and what it was on, so that `message()` reads
`read tcp 127.0.0.1:50000->127.0.0.1:8080: Operation timed out`. Nothing in the data path throws; an exception is a
broken contract only (a zone of more than fifteen bytes, a prefix length out of range), but for one fault, as crypto
throws it: [ssh::private_key::sign](ssh/private_key/sign.md)'s `std::runtime_error` for an RSA key whose signature does
not verify with its public key.

## The rules

1. The names of the module are qualified, `net::tcp::connect`, `net::ip_address`: `net` is a namespace of its own, as
   every module but core has.
2. Every call that may wait for the network has two forms, as every call of io has
   ([The rules](../io/README.md#the-rules)): `c.read(b)` on a thread, which blocks it, or `co_await c.async_read(b)`
   in a task, which gives the worker back while it waits. [tcp::connect](tcp/connect.md) of a name resolves it and
   races the addresses on the scheduler, so on a worker it is only awaited; `connect` of an endpoint and
   [unix_domain::connect](unix_domain/connect.md) have a blocking form with no race, for a thread as a read is. A
   thread's form over a socket waits for readiness when the socket is not ready; on a worker, where it would hold the
   worker from every task, a build with assertions says so at that wait (`a blocking call on a descriptor blocks the
   worker: co_await its async_ form from a task`). A call that finds the socket ready waits for nothing and is not
   asserted. [close_write](connection/close_write.md) over TLS is such a form: its `close_notify` waits for room in
   the socket, so a task writes `co_await c.async_close_write()`.
3. A handle holds a `tracked_ptr`, so it lives where one may: on a stack, in a task, in a managed object; in a global
   or a `std` container, a [box](../core/box/README.md) of it ([The rules](../core/README.md#the-rules), 1). A result
   reads `c->read(b)` on the `expected` and `c.read(b)` once unwrapped, never `(*c)->read(b)`.
4. The codes are `errno` values in the system category, the module's own in [category](category.md) ([errc](errc.md):
   `invalid_address`, `host_not_found`, `no_suitable_address`, the resolver's `no_data`, `server_failure` and
   `server_misbehaving`, and those of HTTP, SSH and SMTP), the resolver's `EAI_*` in
   [lookup_category](lookup_category.md), and io's `errc::closed` for an operation on a connection the program
   closed. A deadline that passed is `ETIMEDOUT`, so `e.is_timeout()` answers; a stop token's stop is `ECANCELED`.
5. A connection's descriptor is closed by `close()` or, failing that, by the object's destructor on the collector's
   thread after the sweep that finds it dead. `close()` from another task is the way to cancel: the reads, writes and
   accepts in progress end with `io::errc::closed`. It is safe against the race of a close with an operation in
   progress: every operation holds the descriptor while it runs, a wait while it registers the number with the kernel,
   and the `::close` is made by the last of them to let go, so neither an operation nor a registration lands on a
   number closed or given to another socket meanwhile, and a close never runs under a registration.
6. A write to a connection the peer closed is an error, `EPIPE`, never a `SIGPIPE` (`SO_NOSIGPIPE`, `MSG_NOSIGNAL`).
   Every socket is close-on-exec.
7. `sgcl/net/url.h` alone brings [url](url/README.md) and [query_params](query_params/README.md) without the reactor or the
   sockets.
8. The classes that do the same under different protocols form families ([the families of net](family/README.md)):
   a class declares its families in one line, `using families = sgcl::families<net::family::server>;`, and a
   function over any server, listener or field map takes the full class,
   `const req::declares<net::family::server> auto&`; membership is nominal, a type with the methods and no line is
   refused. Where the members share code, a provider in `sgcl/net/mixin/` carries it once
   ([the mixins](mixin/README.md)): the forms of `serve` for a thread, one deadline of both directions of a socket.
   The stores of mail are the one dynamic family: a server keeps its store, the library's or the program's, as the
   value [imap::backend](imap/backend/README.md). The errors of grpc, oauth2 and s3 declare
   [family::error](../core/family/error.md), the family of the library's errors. The streams of net are io's: a
   connection is a reader and a writer of io, a response being written a writer; a connection and an SFTP file
   declare io's [family::closer](../io/family/closer.md), the family of the streams that close, in their
   `families` line ([the families of io](../io/family/README.md)).
9. A protocol that signs takes a key of [crypto](../crypto/README.md) the program holds as a
   [crypto::family::signer](../crypto/family/signer.md) of the kinds it signs with, beside the key's PEM:
   [tls::identity::from_key](tls/identity/from_key.md), [dkim::signer::from_key](dkim/signer/from_key.md),
   [ssh::private_key::from_key](ssh/private_key/from_key.md), [acme::account_key::from_key](acme/account_key/from_key.md).
   A key of another kind does not compile there. The key is cloned into the handle's own unmanaged block, never into
   managed memory; the program's key stays the program's. `tls::identity::from_key` and `dkim::signer::from_key`
   also take a key on a PKCS #11 token ([crypto::pkcs11::private_key](../crypto/pkcs11-private_key/README.md)), which
   stays there: the handle holds the token's key, the token signs each handshake or signature on the thread that
   runs it, and an error of the token is the error of that handshake or signature.
10. A server whose access hooks are empty serves as its purpose asks. The stores a stranger could write to and the
    relays to other hosts — [webdav::server](webdav/server/README.md),
    [http::forward_proxy](http/forward_proxy/README.md), [socks5::server](socks5-server/README.md),
    [mqtt::broker](mqtt/broker/README.md) — refuse every client by their protocol's own answer unless their options'
    `allow_anonymous` names them open, as [s3::server](s3/server/README.md)'s does; [smtp::server](smtp/server/README.md),
    [grpc::server](grpc/server/README.md) and [dns::name_server](dns-name_server/README.md) serve every client, as a
    mail exchanger, an RPC service closed by its own checks and an authoritative name server do, and each page names
    the hook that refuses one.

## Functions

| Function | Header | Description |
|---|---|---|
| [category](category.md) | `error.h` | the error category of `errc`, named `"net"` |
| [interface_by_index](interface_by_index.md) | `interface.h` | the network interface of an index: Go's `net.InterfaceByIndex` |
| [interface_by_name](interface_by_name.md) | `interface.h` | the network interface of a name: Go's `net.InterfaceByName` |
| [interfaces](interfaces.md) | `interface.h` | the network interfaces of this machine with their addresses: Go's `net.Interfaces` |
| [lookup_category](lookup_category.md) | `error.h` | the error category of the resolver's `EAI_*` codes |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as an `error_code` |
| [ping, async_ping](ping.md) | `ping.h` | an ICMP echo (RFC 792, RFC 4443) and its reply: who answered, the round trip, over an unprivileged ICMP socket or a raw one |
| [to_string](to_string.md) | `dns_server.h` | the names of a DNS record's type, a response's code, a query's transport |

## Classes

| Class | Header | Description |
|---|---|---|
| [connection](connection/README.md) | `connection.h` | a stream connection, TCP, unix, TLS or in memory: Go's `net.Conn` |
| [dns](dns/README.md) | `dns.h` | names to addresses and back through the system's resolver; MX, TXT, SRV, NS, CNAME, HTTPS and SVCB, and addresses given options, through the module's own (RFC 1035), over UDP, TCP, TLS (RFC 7858) or HTTPS (RFC 8484) |
| [dns::answer](dns-answer.md) | `dns.h` | an answer as a name server's hooks see and give it and dns::ask gives it: the rcode, the records of the three sections, what DNSSEC said of it |
| [dns::blocklist](dns-blocklist/README.md) | `dns_server.h` | names a name server answers as blocked: hosts files, lists of names, AdBlock's DNS rules, their exceptions |
| [dns::blocklist::options](dns-blocklist-options.md) | `dns_server.h` | how a blocklist answers: its action and TTL |
| [dns::dnskey](dns-dnskey/README.md) | `dns.h` | the data of a DNSKEY record: a zone's key, its tag |
| [dns::ds](dns-ds/README.md) | `dns.h` | the data of a DS record: a key's digest at its parent, a trust anchor |
| [dns::mx](dns-mx.md) | `dns.h` | a mail exchanger: its host and preference, Go's `net.MX` |
| [dns::name_server](dns-name_server/README.md) | `dns_server.h` | a DNS server: authoritative zones, a caching resolver forwarding or from the root, hooks, a blocklist, policy zones; over UDP, TCP, TLS and HTTPS; zone transfers and secondaries |
| [dns::name_server::secondary_options](dns-name_server-secondary_options.md) | `dns_server.h` | a secondary zone's primaries, file, clients, notify list, whether it is a catalog |
| [dns::name_server::statistics](dns-name_server-statistics.md) | `dns_server.h` | a name server's counters |
| [dns::name_server::zone_options](dns-name_server-zone_options.md) | `dns_server.h` | a zone's place in a name server: the clients of its view, the secondaries to notify |
| [dns::options](dns-options.md) | `dns.h` | how a lookup goes through the module's resolver: the servers, the wait for one answer, the rounds, the profile of TLS |
| [dns::query](dns-query.md) | `dns_server.h` | a query as a name server's hooks see it: the question, the client, the transport |
| [dns::record](dns-record/README.md) | `dns.h` | a resource record in the words of a master file: name, type, TTL, data |
| [dns::server](dns-server.md) | `dns.h` | a server to ask: its address with the transport, UDP, TCP, TLS or HTTPS, the name checked, the pins |
| [dns::srv](dns-srv.md) | `dns.h` | a server of a service: its target, port, priority and weight, Go's `net.SRV` |
| [dns::svc_param](dns-svc_param.md) | `dns.h` | a SvcParam of an HTTPS or SVCB record of a key dns::svcb has no field for |
| [dns::svcb](dns-svcb.md) | `dns.h` | a service binding (RFC 9460), an HTTPS or SVCB record: priority, target, ALPN, port, hints, ECH |
| [dns::tlsa](dns-tlsa/README.md) | `dns.h` | a TLSA record (RFC 6698): what a server's certificate chain must match, DANE |
| [dns::tsig_key](dns-tsig_key/README.md) | `dns.h` | a TSIG key (RFC 8945): name, algorithm, shared secret, from BIND's clause or generated |
| [dns::tsig_key::fields](dns-tsig_key-fields.md) | `dns.h` | the name, the algorithm and the secret a TSIG key is made of |
| [dns::update](dns-update.md) | `dns.h` | a dynamic update (RFC 2136): the zone, the prerequisites, the changes |
| [dns::update_options](dns-update_options.md) | `dns.h` | where and how an update is sent: the primary, the TSIG key, the timeout, the resolver |
| [dns::validator](dns-validator/README.md) | `dns.h` | a DNSSEC validator: trust anchors, the keys validated so far, how it fetches the rest; validates a response message |
| [dns::validator::options](dns-validator-options.md) | `dns.h` | a validator's anchors, negative anchors, servers or fetch, cache size |
| [dns::validator::result](dns-validator-result.md) | `dns.h` | the verdict of one validation: security, reason, Extended DNS Error, TTL cap |
| [dns::zone](dns-zone/README.md) | `dns_server.h` | a zone: the records under one origin, read from a master file, immutable, its new versions by apply |
| [dns::zone::changes](dns-zone-changes.md) | `dns_server.h` | what a zone's apply changes: the records taken out and put in, the serial |
| [dns::zone::options](dns-zone-options.md) | `dns_server.h` | how a zone's master file is read: the records `$GENERATE` may make |
| [endpoint](endpoint/README.md) | `ip.h` | an IP address and a port, `[::1]:443`: Go's `netip.AddrPort` |
| [ip_address](ip_address/README.md) | `ip.h` | an IPv4 or IPv6 address with its zone, a 32-byte value: RFC 4291 in, RFC 5952 out, the predicates |
| [ip_network](ip_network/README.md) | `ip.h` | an address and a prefix length, `10.0.0.0/8`: Go's `netip.Prefix` |
| [ip_set](ip_set/README.md) | `ip_set.h` | a set of IP addresses held as networks, looked up in 32 or 128 steps: Go's `netipx.IPSet` |
| [listener](listener/README.md) | `connection.h` | what accepts connections: Go's `net.Listener` |
| [mdns](mdns/README.md) | `mdns.h` | multicast DNS (RFC 6762): the addresses of a host of the link, and the responder |
| [mdns::options](mdns-options.md) | `mdns.h` | the interfaces and families of multicast DNS, a lookup's wait, a responder's host name |
| [mdns::responder](mdns-responder/README.md) | `mdns.h` | a multicast DNS responder: this host's name and addresses, the services published on it |
| [network_interface](network_interface.md) | `interface.h` | a network interface: its name, index, addresses, flags; Go's `net.Interface` |
| [peer_credentials](peer_credentials.md) | `connection.h` | who is at the other end of a unix socket: the user, the group, the process |
| [ping_options](ping_options.md) | `ping.h` | the timeout, the payload's size, the TTL and the stop of an echo |
| [ping_reply](ping_reply.md) | `ping.h` | an echo's reply: who answered, the round trip, the size, the TTL |
| [prefix_map](prefix_map/README.md) | `ip_set.h` | a map from IP networks to values, looked up by the longest prefix: a routing table |
| [query_params](query_params/README.md) | `url.h` | `application/x-www-form-urlencoded`: name and value pairs in their order |
| [simulated_network](simulated_network/README.md) | `simulated_network.h` | a deterministic network in memory for tests: hosts, latency, bandwidth, loss, reordering, partitions, on the manual clock; tcp, udp and dns go to it while it is installed |
| [simulated_network::host](simulated_network-host/README.md) | `simulated_network.h` | a host of a simulated network, and the tasks that run on it |
| [simulated_network::link](simulated_network-link.md) | `simulated_network.h` | the conditions of a path of a simulated network: latency, jitter, bandwidth, loss, duplication, reordering |
| [simulated_network::options](simulated_network-options.md) | `simulated_network.h` | the seed, the default link, the buffer and the connect timeout of a simulated network |
| [simulated_network::statistics](simulated_network-statistics.md) | `simulated_network.h` | the counts of what went through a simulated network |
| [socks5](socks5/README.md) | `socks5.h` | SOCKS5 (RFC 1928, RFC 1929): a connection to a target through a proxy, the name resolved there |
| [socks5::options](socks5-options.md) | `socks5.h` | the credentials, the timeout and the stop of a connection through a SOCKS5 proxy |
| [socks5::server](socks5-server/README.md) | `socks5_server.h` (`socks5.h`) | a SOCKS5 proxy (RFC 1928, RFC 1929): CONNECT, BIND, UDP ASSOCIATE, username and password, the connections out made by the program's dial |
| [tcp](tcp/README.md) | `socket.h` | TCP: connect with happy eyeballs, listen |
| [udp](udp/README.md) | `socket.h` | UDP: bind, connect, listen to a multicast group |
| [udp::datagram](udp-datagram.md) | `socket.h` | what one receive of a UDP socket gives: the size, the sender, whether it was cut |
| [udp::socket](udp-socket/README.md) | `socket.h` | a UDP socket: Go's `net.UDPConn`, with its multicast memberships and settings |
| [unix_domain](unix_domain/README.md) | `socket.h` | unix stream sockets: connect, listen |
| [url](url/README.md) | `url.h` | a URL by the WHATWG URL Standard: parse, resolve, the parts, the setters as `with_*`, the origin |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [dns::blocklist::action](dns-blocklist-action.md) | `dns_server.h` | how a blocklist answers a blocked name: 0.0.0.0 and ::, NXDOMAIN, REFUSED |
| [dns::rcode](dns-rcode.md) | `dns.h` | a DNS response's code, by dig's names; drop for no response |
| [dns::security](dns-security.md) | `dns.h` | what DNSSEC validation says of an answer: unchecked, secure, insecure, bogus, indeterminate |
| [dns::tlsa_matching](dns-tlsa_matching.md) | `dns.h` | a TLSA record's matching type: the bytes, SHA-256, SHA-512 |
| [dns::tlsa_selector](dns-tlsa_selector.md) | `dns.h` | a TLSA record's selector: the certificate or its key |
| [dns::tlsa_usage](dns-tlsa_usage.md) | `dns.h` | a TLSA record's usage: PKIX-TA, PKIX-EE, DANE-TA, DANE-EE |
| [dns::transport](dns-transport.md) | `dns.h` | how a query came to a name server: UDP, TCP, TLS, HTTPS |
| [dns::tsig_algorithm](dns-tsig_algorithm.md) | `dns.h` | a TSIG key's MAC: HMAC-SHA256 and its kin |
| [dns::type](dns-type.md) | `dns.h` | a DNS record's type, by its number: the typed ones, AXFR, IXFR, ANY |
| [errc](errc.md) | `error.h` | the module's own error codes |

## Objects and types

| Name | Header | Description |
|---|---|---|
| `reuse_port` | `socket.h` | `inline constexpr reuse_port_t reuse_port{};`: the flag of a listener shared with other processes, `tcp::listen(":8080", net::reuse_port)` in each, `SO_REUSEPORT` ([tcp::listen](tcp/listen.md)) |
| `reuse_port_t` | `socket.h` | the type of `reuse_port`, a tag with an explicit default constructor |

## Namespaces

| Namespace | Header | Description |
|---|---|---|
| [acme](acme/README.md) | `acme.h` (`acme/acme.h`) | ACME (RFC 8555): a client of the whole protocol, a manager of certificates obtained at the first handshake and renewed by themselves for a TLS server, a test CA on the loopback |
| [amqp](amqp/README.md) | `amqp.h` (`amqp/amqp.h`) | AMQP 0-9-1 (RabbitMQ's protocol): a client of a broker's exchanges and queues, publisher confirms, consumers with prefetch, acknowledgements, field tables, heartbeats |
| [arc](arc/README.md) | `arc.h` | the Authenticated Received Chain (RFC 8617): a forwarder's results sealed with a DKIM key, a message's chain verified |
| [dkim](dkim/README.md) | `dkim.h` | DomainKeys Identified Mail (RFC 6376, RFC 8463): a message signed with a domain's key, its signatures verified against the keys in DNS |
| [dmarc](dmarc/README.md) | `dmarc.h` | DMARC (RFC 7489): a From domain's policy found, SPF's and DKIM's domains aligned with it, the disposition; aggregate reports read |
| [dns_sd](dns_sd/README.md) | `mdns.h` | DNS-based service discovery (RFC 6763): the services of the link browsed, resolved, listed and published |
| [dtls](dtls/README.md) | `dtls.h` | DTLS 1.2 and 1.3 (RFC 6347, RFC 9147) over UDP, both sides: whole messages protected, stateless cookies, retransmission, SRTP keys (RFC 5764), the config of tls |
| [grpc](grpc/README.md) | `grpc.h` (`grpc/grpc.h`) | gRPC on the module's HTTP/2 and gRPC-Web: a channel with the four kinds of call (streams as async channels), a server with handlers, deadlines, metadata, gzip, health and reflection; the stubs of `.proto` files by tools/sgcl_protoc.py |
| [http](http/README.md) | `http.h` (`http/http.h`) | HTTP/1.1 and HTTP/2: a client with a pool, a server with routes, the messages, headers, cookies, statuses; content negotiation and problem details, fingerprinted assets, resumable uploads, signed webhooks, CSP nonces, Idempotency-Key, load shedding |
| [imap](imap/README.md) | `imap.h` (`imap/imap.h`) | IMAP4rev2, both sides: a client of typed messages and searches, a server over a backend in memory or in Maildir directories; STARTTLS, IDLE, CONDSTORE and QRESYNC, MOVE, SORT, THREAD, COMPRESS |
| [jsonrpc](jsonrpc/README.md) | `jsonrpc.h` (`jsonrpc/jsonrpc.h`) | JSON-RPC 2.0 both ways: methods served over a stream (LSP's Content-Length framing, or lines), a WebSocket or HTTP; peers that call and serve at once, batches, notifications, cancellation |
| [ldap](ldap/README.md) | `ldap.h` (`ldap/ldap.h`) | LDAP (RFC 4511): a client that binds (simple, SASL PLAIN and EXTERNAL), searches with RFC 4515's filters and paged results, adds, modifies, renames, compares and removes entries; ldaps:// and StartTLS, operations at once on one connection |
| [mqtt](mqtt/README.md) | `mqtt.h` (`mqtt/mqtt.h`) | MQTT 5.0 and 3.1.1 both ways: a client over TCP, TLS or WebSocket (every QoS, sessions, wills, aliases, shared subscriptions), a broker with sessions and retained messages in memory |
| [mta_sts](mta_sts/README.md) | `mta_sts.h` | SMTP MTA Strict Transport Security (RFC 8461): a domain's policy fetched, kept and enforced by deliver, served by its owner |
| [nats](nats/README.md) | `nats.h` (`nats/nats.h`) | NATS: a client of a server's subjects with wildcards and queue groups, request and reply over one inbox, headers, nkeys and JWTs, TLS |
| [ntp](ntp/README.md) | `ntp.h` | SNTP (RFC 4330, RFC 5905) and NTS (RFC 8915): a time server asked, this clock's offset and the round trip's delay, the server's stratum and reference; a client that keeps NTS's keys and cookies, a server with NTS's key exchange |
| [oauth2](oauth2/README.md) | `oauth2.h` (`oauth2/oauth2.h`) | OAuth 2.0 from the client's side: the authorization code grant with PKCE, client credentials, the device flow, refresh, revocation, introspection; a token source that refreshes by itself and an http::client that sends its tokens |
| [oidc](oidc/README.md) | `oidc.h` (`oidc/oidc.h`) | OpenID Connect on oauth2: a provider found by its issuer, ID tokens verified with crypto::jose (signature, issuer, audience, expiry, nonce), userinfo |
| [pop3](pop3/README.md) | `pop3.h` (`pop3/pop3.h`) | POP3 both ways: a client of the maildrop (list, retrieve, top, remove; STLS, pop3s, AUTH PLAIN, APOP, PIPELINING), a server of the INBOX of an imap::backend |
| [proxy_protocol](proxy_protocol/README.md) | `proxy_protocol.h` | HAProxy's PROXY protocol, v1 and v2, both sides: a listener that reads each connection's header and gives the client's address as the connection's, from trusted sources; a connect that writes one |
| [s3](s3/README.md) | `s3.h` (`s3/s3.h`) | S3 both ways: a client of Amazon S3 and of what speaks it (MinIO, R2, B2, GCS) — objects whole, by range, as streams, in parts, versions, presigned URLs — and a server of the API on one node over a directory or memory, with versions, SSE-S3 and SSE-C, lifecycle and events |
| [saml](saml/README.md) | `saml.h` | SAML 2.0 for a Service Provider: sign-in through an organization's IdP (HTTP-Redirect and HTTP-POST), the Response verified on its signed nodes alone, Single Logout, metadata both ways |
| [sasl](sasl/README.md) | `sasl.h` | SASL's SCRAM-SHA-1 and SCRAM-SHA-256 both ways (RFC 5802, RFC 7677), with channel binding to TLS (the -PLUS mechanisms); the credentials a server stores |
| [sftp](sftp/README.md) | `sftp.h` (`sftp/sftp.h`) | SFTP version 3 both ways over [ssh](ssh/README.md): a client with remote files as io's streams, attributes, directories, renames and links, whole files in one line; a server of a directory, every path kept within it |
| [sigv4](sigv4/README.md) | `sigv4.h` | AWS Signature Version 4 both ways: a request signed, a URL presigned, a signature verified, a body signed chunk by chunk (aws-chunked) |
| [smtp](smtp/README.md) | `smtp.h` (`smtp/smtp.h`) | SMTP both ways on the messages of [encoding::email](../encoding/email/README.md): `send` in one line, a client session, delivery by MX, a server with a handler per message; STARTTLS, implicit TLS, AUTH, PIPELINING, 8BITMIME, SMTPUTF8, SIZE, DSN, CHUNKING |
| [snmp](snmp/README.md) | `snmp.h` (`snmp/snmp.h`) | SNMP (RFC 3411–3418): a manager's client of v3 and v2c (get, walk, set), an agent of the program's values, USM with SHA-2 and AES, traps and informs sent and received |
| [spf](spf/README.md) | `spf.h` | the Sender Policy Framework (RFC 7208): whether a domain lets a host send its mail, every mechanism, macro and limit |
| [ssh](ssh/README.md) | `ssh.h` (`ssh/ssh.h`) | SSH, both sides: a client with sessions, commands and forwarding both ways, a server with authentication by callbacks and a handler of sessions, keys, known_hosts, authorized_keys, the agent |
| [tls](tls/README.md) | `tls.h`, `tls/error.h` | TLS 1.3 over the module's connections, and TLS 1.2 for a peer without 1.3, both sides of each: connect, listen, the config, the identity, the state, client certificates, session resumption (the session cache, the ticket keys); the alerts and certificate failures as errors of the category `"tls"` |
| [tls_rpt](tls_rpt/README.md) | `tls_rpt.h` (`tls_rpt/tls_rpt.h`) | SMTP TLS Reporting (RFC 8460): a sender's sessions recorded, the daily reports made, sent by mail or HTTPS, and received |
| [webdav](webdav/README.md) | `webdav.h` (`webdav/webdav.h`) | WebDAV both ways (RFC 4918, classes 1 and 2): a server of a directory as an HTTP handler, every path kept within it, properties and locks; a client of a server's tree |

## Mixins

The providers of the shared code of a family, which a class of the module derives for the members each gives it
([the mixins](mixin/README.md), `namespace sgcl::net::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [datagram_socket](mixin/datagram_socket/README.md) | `mixin/datagram_socket.h` | a socket of whole messages: `set_deadline` of both directions over the class's own |
| [field_map](mixin/field_map/README.md) | `mixin/field_map.h` | the fields of a message, a name to its values: `empty()` over the class's `size()` |
| [jsonrpc_caller](mixin/jsonrpc_caller/README.md) | `mixin/jsonrpc_caller.h` | a caller of a JSON-RPC service: `notify` for a thread, the class's `async_notify` waited for |
| [message_body](mixin/message_body/README.md) | `mixin/message_body.h` | a message received with a body: `bytes()` and `text()`, the class's `async_` forms waited for |
| [server](mixin/server/README.md) | `mixin/server.h` | a server of a protocol: `serve`, `serve_tls` and `shutdown`, the class's `async_` forms waited for |

## Families

What a class of the module declares in its `families` line and what a function asks of it
([the families of net](family/README.md), `namespace sgcl::net::family`); a test checks a member with
`req::declares<T, net::family::x>`.

| Family | Header | Description |
|---|---|---|
| [datagram_socket](family/datagram_socket.md) | `family.h` | a socket of whole messages: `udp::socket`, `dtls::connection` |
| [event_stream_reader](family/event_stream_reader.md) | `family.h` | a reader of server-sent events: `http::event_reader`, `http::event_source` |
| [field_map](family/field_map.md) | `family.h` | the fields of a message, a name to its values: `http::headers`, `grpc::metadata`, `query_params` |
| [imap_backend](family/imap_backend.md) | `family.h` | a store of mail of a server: `imap::memory_backend`, `imap::maildir_backend`, the program's; the value `imap::backend` |
| [jsonrpc_caller](family/jsonrpc_caller.md) | `family.h` | a caller of a JSON-RPC service: `jsonrpc::client`, `jsonrpc::peer` |
| [listener](family/listener.md) | `family.h` | a listening endpoint that accepts connections: `net::listener`, `dtls::listener` |
| [message_body](family/message_body.md) | `family.h` | a message received with a body: `http::request`, `http::response`, `s3::object` |
| [server](family/server.md) | `family.h` | a server of a protocol: the eleven servers of the library |
| [transport](family/transport.md) | `family.h` | a kind of stream socket, static `connect` and `listen`: `tcp`, `unix_domain` |

## See also

- [Benchmarks](benchmarks.md): the single operations against Go
- [io](../io/README.md): the streams a connection is one of
- [async](../async/README.md): the reactor and the timers under the waits
- [The modules](../README.md)
