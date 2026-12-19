[sgcl](../../README.md) › [net](../README.md) › [tls](README.md)

# sgcl::net::tls::config

```cpp
#include <sgcl/net/tls.h>

namespace sgcl::net::tls {
    struct config {
        string server_name;
        optional<crypto::x509::certificate_pool> roots;
        vector<tls::identity> identities;
        vector<tls::group> groups = {group::x25519_mlkem768, group::x25519, group::secp256r1,
                                     group::secp384r1};
        vector<tls::cipher> ciphers = {cipher::aes_128_gcm_sha256, cipher::chacha20_poly1305_sha256,
                                       cipher::aes_256_gcm_sha384,
                                       cipher::ecdhe_ecdsa_aes_128_gcm_sha256,
                                       cipher::ecdhe_rsa_aes_128_gcm_sha256,
                                       cipher::ecdhe_ecdsa_chacha20_poly1305_sha256,
                                       cipher::ecdhe_rsa_chacha20_poly1305_sha256,
                                       cipher::ecdhe_ecdsa_aes_256_gcm_sha384,
                                       cipher::ecdhe_rsa_aes_256_gcm_sha384};
        tls::version min_version = version::tls12;
        tls::version max_version = version::tls13;
        vector<string> alpn;
        bool insecure_skip_verify = false;
        duration handshake_timeout = 10 * second;
        tls::client_auth client_auth = client_auth::none;
        optional<crypto::x509::certificate_pool> client_roots;
        optional<tls::session_cache> session_cache;
        bool session_tickets = true;
        duration ticket_lifetime = 24 * hour;
        tls::ticket_keys ticket_keys;
        tls::revocation_mode revocation = revocation_mode::off;
        duration revocation_timeout = 5 * second;
        vector<crypto::x509::revocation_list> crls;
        bool fetch_crls = true;
        optional<tls::revocation_cache> revocation_cache;
        bool ocsp_stapling = false;
        identity_function identity_for;
        vector<byte> ech_config_list;
        vector<tls::ech_key> ech_keys;
        bool ech_from_dns = false;
        net::dns::options ech_dns;
        optional<io::writer> key_log;
        vector<net::dns::tlsa> dane;
        uint32_t max_handshakes = 1000;
        uint32_t max_handshakes_per_address = 100;
        function<void(const string&)> on_error;
        optional<duration> identity_for_timeout;
    };

    using identity_function =
        function<async::task<expected<tls::identity, io::error>>(const client_hello&)>;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`net::tls::config` is the settings of a connection, Go's `tls.Config`: a plain value, copied into the connection, so
that a change after the call reaches none made before. One type serves both sides, each reading its own members: a
client the name, the roots, `insecure_skip_verify` and the session cache; a server the client certificate it asks
for and its roots, the tickets and the stapling of its OCSP responses; both the check of the peer's chain for
revocation, the identities (a server's, and a client's for a server that asks for one),
the groups, the cipher suites, the versions, the ALPN protocols and the timeout, a server's lists being its
preferences, in order. A listener alone, [listen](listen.md) or [dtls::listen](../dtls/listen.md), reads the bounds
of its handshakes in progress, `max_handshakes` and `max_handshakes_per_address`, which take OpenSSH's `MaxStartups`
as their model: [server, async_server](server.md), [connect](connect.md) and [client](client.md) read neither.
The other defaults are Go's and the
browsers' ([the rules](README.md#the-rules)); a default config is a client that verifies the server against the
system's roots for the host it dials. A designated initializer names what differs:
`net::tls::connect(a, {.alpn = {"h2"}})`.

## Rules

- A config the handshake cannot start with is refused with `EINVAL` before a record is sent: one without a group or
  a cipher suite; one whose `min_version` is above its `max_version` or either no [version](version.md); a client's
  with no version of the range that has a suite of its own in `ciphers`, or of 1.2 alone without X25519, X448,
  P-256, P-384 or P-521; a server's whose range has no 1.3 or whose list has no 1.3 suite (a server takes 1.3, and 1.2
  beside it); a client's without a name to verify (no `server_name`, no `insecure_skip_verify`, and an address
  without a host, or [client](client.md), which has no address), or with a `server_name` over 253 bytes, a trailing
  dot apart (RFC 1035's longest host name); a server's without an identity or an `identity_for`, with a
  `client_auth` of no value of its enumeration, or with tickets on and a `ticket_lifetime` under a second or past
  seven days; one with an ALPN protocol of 0 or more than 255 bytes; one with a `revocation` of no value of its
  enumeration.
- An identity `identity_for` gives is used by the handshake from its choice to the handshake's end, done or failed,
  and counted so on the identity: one atomic add and one subtract a handshake. One that its
  [acme::manager](../acme/manager/README.md) replaced and closed between the answer and the handshake's taking it is
  not served: the function is asked again, at most four answers a hello, after which the handshake ends as on the
  function's error. A function of the program's, whose identities no manager closes, is asked once. An answer that
  comes after `identity_for_timeout` gives its use back as it comes, and is not asked for again.
- A choice of `identity_for` that passed `identity_for_timeout` ends its handshake, and runs on: under a listener it
  holds the handshake's place in `max_handshakes` and in its address's `max_handshakes_per_address` until the
  function's task ends, whatever became of the handshake, so that the choices running at once stay within those
  bounds; a connection that comes while a slow function holds them all is closed as past them. Outside a listener
  ([server, async_server](server.md), the STARTTLS of the mail servers) nothing holds a place for it: the connection
  is closed at the bound, and the call returns only once the function's task has ended, so the caller keeps the place
  its own caps gave the connection (a session's `max_connections`, its address's share) for as long as the choice
  runs; a choice that never ends holds the caller.
- Copies of a config share the identities and their keys, which are never copied, the session cache, the ticket keys
  and the revocation cache. A copy of a server's config resumes the tickets of the original only under the same trust
  of its clients: the same certificates in `client_roots`, the same `client_auth` and the same `revocation` (a ticket
  holds the trust it was made under; a resumed handshake checks no client certificate), else the client makes a full
  handshake. A copy of a client's config resumes the sessions of the original only under the same trust: the same
  `insecure_skip_verify`, the same certificates in `roots`, the same `identities` and the same `revocation`
  ([session_cache](session_cache/README.md)).
- The check of revocation runs after the handshake verified the chain and before [connect](connect.md),
  [client](client.md) or a listener's `accept` gives the connection out, within `handshake_timeout` and
  `revocation_timeout` both; a chain it refuses ends the connection with the check's alert
  ([revocation_mode](revocation_mode.md)). A resumed session is not checked again, nor a chain taken with
  `insecure_skip_verify`. Its fetches are plain HTTP (the `http` URIs of the certificates; RFC 5280 and RFC 6960 name
  no other), each over a connection of its own.

## Member objects

| Member | Description |
|---|---|
| `server_name` | the client's: the name sent as SNI (never an IP address, and without its trailing dots, RFC 6066 §3, as Go sends it) and checked against the leaf's names, a trailing dot apart, or its IP addresses for an address (Go's `ServerName`); at most 253 bytes, a trailing dot apart; empty, the default, is the host of the address [connect](connect.md) was given |
| `roots` | the client's: the certificates the server's chain must lead to, a [crypto::x509::certificate_pool](../../crypto/x509.md) (Go's `RootCAs`); `nullopt`, the default, is the system's |
| `identities` | the certificate chains with their keys ([identity](identity/README.md), Go's `Certificates`). A server's, at least one: the first whose leaf is for the name the client sent is chosen, else the first. A client's, sent when the server asks for a certificate: the first whose key signs a scheme the server takes and whose chain one of the authorities it names issued, else none; empty by default |
| `groups` | the key exchange groups, in order of preference ([group](group.md), Go's `CurvePreferences`); a client sends a key share of the first, and of X25519 beside the hybrid when the list has it; a server answers a client of 1.2 with the first curve of its list the client supports (X25519MLKEM768 is 1.3's alone: a list of it alone takes no client of 1.2); by default X25519MLKEM768, X25519, P-256, P-384 (P-521, `secp521r1`, when listed) |
| `ciphers` | the cipher suites, in order of preference ([cipher](cipher.md)); Go's TLS 1.3 suites are not configurable; by default AES-128-GCM, ChaCha20-Poly1305, AES-256-GCM of 1.3, then the six ECDHE suites of 1.2 in the same order of AEADs; a client offers those of the versions it offers, a server takes the 1.3 ones from a client of 1.3 and the 1.2 ones from a client of 1.2 (a list without a 1.2 suite takes no 1.2). ChaCha20-Poly1305 is not a FIPS algorithm: a deployment held to NIST SP 800-52r2 or FIPS takes `ecdhe_*_chacha20_poly1305_sha256` out of a server's list |
| `min_version` | the oldest version a client offers and a server takes ([version](version.md), Go's `MinVersion`): `tls12` by default on both sides, for peers without 1.3 (a server's 1.2 is the restricted profile of NIST SP 800-52r2); `tls13` requires 1.3: a server of 1.2 alone then fails a client with `protocol_version`, and a server of 1.3 alone refuses a client of 1.2 with `protocol_version` |
| `max_version` | the newest version a client offers (Go's `MaxVersion`): `tls13` by default; `tls12` keeps a client to 1.2. A server's must be `tls13` |
| `alpn` | the application protocols (RFC 7301), in order of preference (Go's `NextProtos`): a client offers them, a server takes the first of its list the client offers and refuses a client that offers some and none of them; empty by default, none offered and none answered |
| `insecure_skip_verify` | the client's: the server's chain taken unchecked (Go's `InsecureSkipVerify`); for tests only: with it, any machine in the path can read and change the traffic. The sessions of such handshakes are resumed only by a config with it set too; `false` by default |
| `client_auth` | the server's: whether it asks the client for a certificate ([client_auth](client_auth.md), Go's `ClientAuth`): `none` by default, `request`, `require` (a client of 1.2 without one is refused with `handshake_failure`, 1.3's with `certificate_required`) |
| `client_roots` | the server's: the certificates a client's chain must lead to, for client authentication (Go's `ClientCAs`); their subjects are the authorities the `CertificateRequest` names; `nullopt`, the default, is the system's roots, and names none |
| `session_cache` | the client's: where the sessions of its servers' tickets are kept and taken from, a 1.2 server's ticket or session id among them ([session_cache](session_cache/README.md), Go's `ClientSessionCache`), each under the server's name, port and ALPN protocols and the trust the config checks the server under (`insecure_skip_verify`, `roots`, `identities`, `revocation`); a config that verifies the chain offers only a session whose chain was verified and whose leaf is still valid, as Go; `nullopt`, the default, keeps none and resumes nothing. An [http::client](../http/client/README.md)'s config has one of its own |
| `session_tickets` | the server's: whether it issues a session ticket after each handshake and resumes the sessions of its tickets (Go's `SessionTicketsDisabled`, the other way round), the ticket only to a client whose `psk_key_exchange_modes` lists `psk_dhe_ke`, the one mode it resumes (RFC 8446 §4.2.9, as Go), and, in 1.2, after a full handshake to a client that sent the SessionTicket extension (RFC 5077; no session-id cache); a client's with a `session_cache`: whether it asks a server of 1.2 for a ticket (RFC 5077) and offers its tickets, else 1.2 sessions resume by their session ids alone; `true` by default |
| `ticket_lifetime` | the server's: how long a ticket resumes, from its issue (the `ticket_lifetime` of its NewSessionTicket, 1.2's lifetime hint; a 1.2 session is not renewed by its resumption, so it ends this long after its full handshake), and the age past which the current ticket key is replaced; a second to seven days, a day by default |
| `ticket_keys` | the server's: the keys its tickets are sealed under ([ticket_keys](ticket_keys/README.md)), made at random with the config and shared by its copies |
| `revocation` | whether and how the peer's chain is checked for revocation once it has verified ([revocation_mode](revocation_mode.md)): the server's chain by a client, which then asks for a staple (`status_request`), a client's by a server that asks for one; `off` by default, as in Go; `staple_only`, `soft_fail`, `hard_fail` |
| `revocation_timeout` | how long the online checks of one handshake may take together, every responder and every CRL; a status not had by then is unknown (`soft_fail` takes it, `hard_fail` refuses); 5 seconds by default. `duration::max()` gives the checks no bound of their own: the handshake's deadline (`handshake_timeout`) is theirs |
| `crls` | CRLs of the program's ([crypto::x509::revocation_list](../../crypto/x509-revocation_list/README.md)), checked before anything online, in every mode but `off`: a complete list of a certificate's issuer that covers it, with a delta of it from the same vector when there is one; none by default |
| `fetch_crls` | `soft_fail` and `hard_fail`: whether the CRLs of a certificate's distribution points are fetched when OCSP gives no status (a certificate without a responder, a responder down); `true` by default |
| `revocation_cache` | where the online checks keep what they fetched, until its `nextUpdate` ([revocation_cache](revocation_cache/README.md)); `nullopt`, the default, is the process's own |
| `ocsp_stapling` | the server's: whether it fetches the OCSP response of each identity's leaf from the responders of the leaf's authority information access, verified under the issuer the chain holds, staples it, and fetches the next halfway through its validity (a failed fetch tried again a minute later, the response there kept until its `nextUpdate`); the fetches run in tasks of their own, the first when the listener is made; `false` by default: an identity staples what [set_ocsp_staple](identity/set_ocsp_staple.md) gave it |
| `identity_for` | the server's: its identity chosen for each connection (Go's `GetCertificate`), a [function](../../core/function/README.md) given the [client_hello](client_hello.md) (the name and the protocols the client asked for) and returning a task of the identity or of an error. The handshake waits for it once the first ClientHello is in, at most for `identity_for_timeout`, and serves the identity it gives; an error, or an exception of the function, ends the handshake with `internal_error`, as Go's server answers a `GetCertificate` that fails; the exception is told to `on_error`, the listener going on. A choice still running at `identity_for_timeout` ends the handshake with `ETIMEDOUT` and is told to `on_error`; nothing stops the function's task, which takes no stop token: it runs on to its end, holding meanwhile the listener's places of its handshake or, outside a listener, the call of [server, async_server](server.md) (the rules above), and an identity it gives then is not served. The function returns fast and never blocks a thread: a task that waits (a lookup, a fetch) is bounded by `identity_for_timeout`, a thread blocked inside it is not. In place of `identities`, which it is not combined with; empty by default. What [acme::manager](../acme/manager/README.md)'s [tls_config](../acme/manager/tls_config.md) sets |
| `ech_config_list` | the client's: the server's ECHConfigList (RFC 9849), the `ech` of its DNS HTTPS record (RFC 9848) or its [ech_config_list](ech_config_list.md): the client then offers TLS 1.3 alone, seals its hello, with the name, the protocols and the rest, to the first config of the list it has a KEM and a suite of, and sends it inside an outer hello that names the config's public name; a server that does not open it answers the outer hello, the client checks its chain for the public name, sends `ech_required` and ends the handshake with that alert, and [connect](connect.md) dials once more with the `retry_configs` the server sent ([ech_retry_configs](ech_retry_configs.md) gives them from [client](client.md)'s error). No session is resumed with it. A list that does not read is refused with `crypto::errc::malformed`, one of no config the client can use with `crypto::errc::unsupported`; empty, the default: no ECH, Go's `EncryptedClientHelloConfigList` |
| `ech_keys` | the server's: its keys of Encrypted Client Hello ([ech_key](ech_key/README.md), Go's `EncryptedClientHelloKeys`): a hello sealed to one of them is opened and answered; any other is answered as it came, with the configs of the keys whose `retry` is set as `retry_configs`; an `encrypted_client_hello` extension that does not read ends the handshake with `decode_error`, one of a type neither outer nor inner with `illegal_parameter` (RFC 9849 §7). [state](state.md)'s `ech_accepted` says which; empty by default |
| `ech_from_dns` | the client's: with `ech_config_list` empty, the list taken from the server name's DNS HTTPS record (RFC 9460, the record's `ech`, RFC 9848; [dns::lookup_https](../dns/lookup_https.md)), asked for `"name."` for port 443 and `"_port._https.name."` for another. [connect](connect.md) asks beside the TCP connect, [client](client.md) before the handshake, both giving up at half the time left to `handshake_timeout`. The list is the first record's, by priority, whose `ech` holds a config the client can use and whose `mandatory` keys are all ones dns reads; a lookup that fails, a name without such a record and a server name that is an address go on without ECH, as without a record (RFC 9849 §6.1), and a config that cannot offer TLS 1.3 asks nothing. `false` by default: Go does nothing of the kind, a lookup costs a round trip, and one in clear text shows the very name ECH hides |
| `ech_dns` | the client's: how that record is looked up ([dns::options](../dns-options.md)); a server over TLS or HTTPS keeps the name out of clear text; empty by default: `/etc/resolv.conf`'s servers |
| `key_log` | both sides: every connection's secrets written in the NSS key log format (`SSLKEYLOGFILE`, Go's `KeyLogWriter`) for Wireshark to read the traffic by: a line `LABEL <client random> <secret>` per secret, in lowercase hex — TLS 1.3's `CLIENT_HANDSHAKE_TRAFFIC_SECRET`, `SERVER_HANDSHAKE_TRAFFIC_SECRET`, `CLIENT_TRAFFIC_SECRET_0`, `SERVER_TRAFFIC_SECRET_0` and `EXPORTER_SECRET`, TLS 1.2's `CLIENT_RANDOM` with the master secret; the random of the ClientHelloInner under ECH. Each line written whole, by one write; the library keeps no copy of a line (it is written from a buffer zeroed when the write returns), and the writer holds what it chooses to hold; anyone with the log reads the traffic: for debugging only. None by default |
| `dane` | the client's: the server's TLSA records ([dns::tlsa](../dns-tlsa/README.md)), as [dns::lookup_tlsa](../dns/lookup_tlsa.md) gives them validated (DANE, RFC 6698, RFC 7671): the chain must match one of them. A DANE-EE record ("3 1 1") matches the leaf whatever its names, issuer and dates; a DANE-TA record a certificate of the chain the server sent (or a full "2 0 0" record's certificate) as the only anchor the chain must lead to, the name checked; PKIX-TA and PKIX-EE records are checked beside the usual verification against the roots. `insecure_skip_verify` skips none of it; [state](state.md)'s `dane` names the record matched, and a chain that matches none fails the handshake with the reason, `"DANE: …"`, in the error's path. Empty by default: no DANE |
| `handshake_timeout` | how long the handshake may take: for [connect](connect.md), the lookup, the TCP connect and the handshake together; for [listen](listen.md), [server, async_server](server.md), each connection's handshake, the wait for `identity_for` not included: that wait has `identity_for_timeout` for its bound, and the handshake's deadline moves on by the wait's length. It ends them with `ETIMEDOUT`: zero or less at once, before anything is sent; `duration::max()` is no limit; 10 seconds by default |
| `max_handshakes` | a listener's ([listen](listen.md), [dtls::listen](../dtls/listen.md)): the handshakes in progress it holds at once, not its open connections, OpenSSH's `MaxStartups` taken as a hard limit. A connection takes its place when it is accepted, before its handshake starts, and holds it until the connection is in `accept`'s queue or is dropped (its handshake failed or timed out, the listener closed), or, for a handshake whose `identity_for` passed `identity_for_timeout`, until the function's task ends; a connection accepted past them is closed at once, nothing read from it or sent to it. Under dtls::listen a peer takes its place once its hello's cookie checks and holds it to its handshake's end, not to `accept`'s queue; a hello past them is dropped unanswered, before the server's flight is made (over UDP the client sends it again). Zero: no limit; 1000 by default |
| `max_handshakes_per_address` | a listener's: the same of one peer address, checked after `max_handshakes` (a connection the total refuses takes no place of its address). It counts the address's handshakes in progress, not its open connections: a client that opens more connections at once (a load generator, an http client's pool on a burst of requests) has those past it closed before their handshake, and needs it raised or zero. The address is the connection's remote one without its port, an IPv4-mapped IPv6 address taken as its IPv4 one, over a PROXY-protocol listener the header's source; a connection without an IP address (a unix socket's) counts in none. Under dtls::listen the address is the datagrams' source without its port, and a hello past it is dropped unanswered as past `max_handshakes`. Clients behind one NAT or balancer share an address: a server behind a balancer without the PROXY protocol raises it or sets zero. Zero: no limit; 100 by default |
| `on_error` | a server's: an exception of `identity_for`, told with the exception's `what()` (a constant text for an exception that is no `std::exception`), its handshake then ended with `internal_error`; an `identity_for` that gave no answer within `identity_for_timeout`, told with a constant text, its handshake ended with `ETIMEDOUT`; empty by default: a line on stderr |
| `identity_for_timeout` | the server's: how long the handshake waits for `identity_for`'s answer, from the first ClientHello in. `handshake_timeout` does not run meanwhile: it counts the peer's bytes and the handshake's own work, its deadline moved on by the wait. A choice past it ends the handshake with `ETIMEDOUT`, told to `on_error`; its task runs on and, under a listener, holds its handshake's places until it ends; outside one, the connection is closed at the bound and [server, async_server](server.md) return when the task has ended (the rules above). Zero or less ends the handshake as the choice starts; `duration::max()` is no limit; `nullopt`, the default, is `handshake_timeout`. What [acme::manager](../acme/manager/README.md)'s [tls_config](../acme/manager/tls_config.md) sets: 3 × its client's `poll_timeout` a challenge type, the waits of a name's orders (18 minutes by default) |

## Example

A client that narrows the lists to a group and a cipher suite the server does not prefer: the server asks for the
group with a HelloRetryRequest, and both settle on them. A config without a group is refused.

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener incoming = net::tls::listen("127.0.0.1:0", server_cfg);
    string address = incoming.local_endpoint().to_string();

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.groups = {net::tls::group::secp384r1};
    cfg.ciphers = {net::tls::cipher::chacha20_poly1305_sha256};
    auto c = net::tls::connect(address, cfg);
    auto s = net::tls::state_of(*c);
    println("{} {}", s->group == net::tls::group::secp384r1,
            s->cipher == net::tls::cipher::chacha20_poly1305_sha256);
    if (auto done = c->close(); !done) println("{}", done.error().message());

    cfg.groups = {};
    println("{}", net::tls::connect(address, cfg).error().message());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true true
tls a config without cipher suites or groups: Invalid argument
```

The secrets of a handshake, for Wireshark (Preferences › Protocols › TLS › (Pre)-Master-Secret log filename):

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", server_cfg);
    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.server_name = "localhost";
    io::buffer keys;  // a file of SSLKEYLOGFILE's in practice: io::writer(io::create(path))
    cfg.key_log = io::writer(keys);
    net::connection c = net::tls::connect(l.local_endpoint().to_string(), cfg);
    for (auto& line : keys.text().split("\n")) {
        if (!line.empty()) {
            println("{}", line.substr(0, line.find(" ")));
        }
    }
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
CLIENT_HANDSHAKE_TRAFFIC_SECRET
SERVER_HANDSHAKE_TRAFFIC_SECRET
CLIENT_TRAFFIC_SECRET_0
SERVER_TRAFFIC_SECRET_0
EXPORTER_SECRET
```

A server of 1.3 alone is one line, `min_version = tls13`; the default server answers the same client in 1.2:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::tls::config server_cfg;
    server_cfg.identities = {
        net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                           crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::tls::config only13 = server_cfg;
    only13.min_version = net::tls::version::tls13;
    net::listener both = net::tls::listen("127.0.0.1:0", server_cfg);
    net::listener strict = net::tls::listen("127.0.0.1:0", only13);

    net::tls::config cfg;
    cfg.roots = crypto::x509::certificate_pool::from_pem(
        io::read_text("tests/net/tls_testdata/ca.pem"));
    cfg.max_version = net::tls::version::tls12;
    auto c = net::tls::connect(both.local_endpoint().to_string(), cfg);
    println("{}", net::tls::state_of(*c)->version == net::tls::version::tls12);
    if (auto done = c->close(); !done) println("{}", done.error().message());
    auto refused = net::tls::connect(strict.local_endpoint().to_string(), cfg);
    println("{}", net::tls::alert_of(refused.error()) == net::tls::alert::protocol_version);
    if (auto done = both.close(); !done) println("{}", done.error().message());
    if (auto done = strict.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
true
```

## See also

- [connect](connect.md), [client](client.md), [listen](listen.md), [server](server.md): the functions that take it
- [identity](identity/README.md): a certificate and its key
- [client_auth](client_auth.md), [session_cache](session_cache/README.md), [ticket_keys](ticket_keys/README.md): client certificates and resumption
- [state](state.md): what the handshake settled of it
- [net::tls](README.md)
