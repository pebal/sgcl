[sgcl](../../README.md) › [net](../README.md) › tls

# sgcl::net::tls

```cpp
#include <sgcl/net/tls.h>   // namespace sgcl::net::tls
```

TLS 1.3 ([RFC 8446](https://www.rfc-editor.org/rfc/rfc8446)) over the module's [connections](../connection/README.md), both
sides, as Go's `crypto/tls` gives it, and TLS 1.2 ([RFC 5246](https://www.rfc-editor.org/rfc/rfc5246)) for a peer
without 1.3, both sides too, in the restricted profile of NIST SP 800-52r2 (ECDHE and an AEAD alone, the extended
master secret, no renegotiation). [connect](connect.md) dials TCP, completes the handshake and only then gives the
connection out: a [net::connection](../connection/README.md) like any other, with `read`, `read_line`, `write`, deadlines,
`close` and the `async_` forms, so that [http](../http/README.md) and every stream of [io](../../io/README.md)
take it as they take a TCP one. The server's chain is verified by [crypto::x509](../../crypto/x509.md) against the
system's roots (on macOS the Keychain's) or a pool of the program's, for the name dialed, and checked for revocation
when the config asks: the OCSP response the server staples, CRLs, OCSP online ([revocation_mode](revocation_mode.md)). [listen](listen.md) is a
[net::listener](../listener/README.md) whose `accept` gives connections whose handshake is done, with the certificate and
the key of an [identity](identity/README.md); [http::server](../http/server/README.md) serves it as it serves a TCP one
(https). [client](client.md) and [server](server.md) are the two handshakes over a connection the program already
has. A server may ask the client for a certificate of its own ([client_auth](client_auth.md), mTLS), and the
client answers with an identity of its config; a server issues session tickets under its
[ticket_keys](ticket_keys/README.md), which a client with a [session_cache](session_cache/README.md) resumes on its next
connection without the certificates and their signatures, as it resumes the tickets and the session ids of a server
of 1.2. A server staples the OCSP response of its leaf to its
chain (RFC 6066, RFC 8446 §4.4.2.1), given by the program or fetched and refreshed by itself.

TLS 1.3 and TLS 1.2 both ways ([version](version.md)): the groups X25519MLKEM768 (the post-quantum
hybrid, first by default, 1.3's alone), X25519, P-256, P-384, and P-521 and X448 when a config lists them
([group](group.md)); the cipher suites AES-128-GCM, ChaCha20-Poly1305 and AES-256-GCM, over 1.2 with ECDHE signed by
an ECDSA or an RSA certificate ([cipher](cipher.md));
certificates of Ed25519, Ed448, ECDSA P-256, P-384 and P-521, and RSA (PSS), the server's and the client's; resumption by
session tickets with a fresh key exchange (`psk_dhe_ke`), no 0-RTT, and the client's resumption of 1.2 by tickets
(RFC 5077) and session ids, the server's by its tickets alone. Interoperability was tested against OpenSSL
(`s_server`, `s_client`) and Go's `crypto/tls`, each as client and as server: every cipher suite × every group ×
three kinds of certificate on each side, HelloRetryRequest, ALPN, KeyUpdate and `close_notify`, client
certificates and resumed sessions both ways; the client's 1.2 against Go's server of 1.2 and `s_server -tls1_2`,
every suite × every curve × every kind of certificate, the signature schemes of 1.2, ALPN `h2`, client
certificates, sessions resumed by ticket and by session id; the server's 1.2 against Go's client of 1.2 (`net/http`
too, HTTP/2 and HTTP/1.1) and `s_client -tls1_2`, every suite × every curve × every kind of certificate, ALPN
`h2`, client certificates, resumption, and the refusals of the profile; Ed448 certificates and X448 against OpenSSL's
`s_server` and `s_client` in 1.3 and 1.2, client certificates both ways, chains of an Ed448 CA. **The
implementation has not been through an independent cryptographic audit.**

The settings of a connection are one value, a [config](config.md), Go's `tls.Config`; what the handshake settled
is another, a [state](state.md), read back by [state_of](state_of.md). A failure is an
[io::error](../../io/error/README.md) like every other of the module, in a category of its own, `"tls"`
([category](category.md)), which [alert_of](alert_of.md), [is_remote](is_remote.md) and
[certificate_reason](certificate_reason.md) take apart.

## The rules

1. The handshake comes before the connection. [connect](connect.md) and [client](client.md) return once the
   handshake is complete and the server's chain verified, [server](server.md) once the client's `Finished` is
   verified, and a listener's `accept` gives only connections whose handshake is done. A failure is an `io::error`
   and no connection. A connection the program handed to `client` or `server` is closed when its handshake fails.
2. A timeout bounds the whole of it. [config::handshake_timeout](config.md) (10 s) covers the TCP connect and the
   handshake together, the lookup of the name included, and ends them with `ETIMEDOUT` (`is_timeout()`). While the
   handshake runs it sets the transport's deadlines, and it removes them afterwards: deadlines set on the TLS
   connection later are the connection's own, as for TCP. A listener also bounds how many handshakes it holds at
   once, in all and from one address ([config](config.md)'s `max_handshakes` and `max_handshakes_per_address`, 1000
   and 100 by default, OpenSSH's `MaxStartups` their model, where Go has no bound): a connection past either is
   closed before its handshake starts ([listen](listen.md)).
3. Full duplex, as every connection. One read and one write may run at once, from two tasks or two threads. They
   share only the keys of the writing direction, taken for one record at a time, so the two interleave by whole
   records. A read that must answer something (a `KeyUpdate` that asks for one, a fatal alert) takes the writing
   keys for that one record. A write is cut into records of at most 16 KB, or of the server's `record_size_limit`
   ([RFC 8449](https://www.rfc-editor.org/rfc/rfc8449)). The keys of a direction are updated (RFC 8446 §5.5)
   before they reach their limit. A failure belongs to its direction. A write the transport refuses (the peer
   gone, a write deadline, the `close_notify` of `close_write()`) fails, and so does every write after it, while
   the reads go on with what the transport gives: the records already received, then its end or its error. A
   read that fails on what it received fails, and so do every read and every write after it, with the read's
   error: a record that does not open is answered with this side's alert, the peer's fatal alert with nothing.
4. `close()` does not wait; `async_close()` waits at most 100 ms. Both send `close_notify`, as Go's `Conn.Close`
   does, and then close the transport. `close()` sends it only when no write holds the record and the socket takes
   it at once; otherwise it closes without it, as a close from another task has to, since it is how a stuck read
   or write is cancelled. `async_close()` waits for the record a write holds and for `close_notify` to go out,
   100 ms for the two together. `close_write()`, Go's `Conn.CloseWrite`, sends `close_notify` after the write in
   progress, then ends the transport's writing half: the peer reads the end, and this side still reads. A write
   after `close_notify` is `io::errc::closed`. `close_write()` holds the calling thread while the socket has no room
   for `close_notify`, as a write does; `async_close_write()`, its form for a task, awaits the record and
   `close_notify` with no worker held, bounded by the write deadline in effect, or by 5 s from the call when the
   program set none, then awaits the transport's half ([close_write](../connection/close_write.md)).
5. The end of the stream is the peer's `close_notify`: `read` returns 0 and `read_line` returns `nullopt`. The
   transport's end at a record's boundary without `close_notify` is also taken as the end, as the TCP connection's
   end is: a protocol whose messages carry their own lengths (HTTP) sees a cut message as such. The transport's end
   in the middle of a record is `io::errc::unexpected_eof`.
6. What the server chooses, from the client's first ClientHello: the first cipher suite of its list the client
   offers; the first group of its list the client supports and sent a share of, else the first of its list the
   client supports, asked for with a HelloRetryRequest (Go's rule); the first identity whose certificate is for the
   name the client sent (SNI), else the first — or the one `config::identity_for` gives for the hello, which the
   handshake waits for, at most for `identity_for_timeout`, which `handshake_timeout` leaves out ([client_hello](client_hello.md)) — and of it the first signature scheme of its key the client offers;
   the first ALPN protocol of its list the client offers (a client that offers some and none of them is refused with
   `no_application_protocol`; a server with no list answers none). No common suite, group or scheme is
   `handshake_failure`. To a client of 1.2 (rule 14) it chooses the suite and the identity together: the first
   suite of its list that is a 1.2 suite the client offers, with an identity of the suite's kind (RSA, or ECDSA, Ed25519 and
   Ed448) whose ECDSA curve the client supports and one of whose schemes it offers, the identities for the SNI
   first; then the first curve of its groups the client supports.
7. The defaults are Go's and the browsers'. A client offers 1.3 and 1.2 in one ClientHello (`config::min_version`
   and `max_version`, [version](version.md)); a server without 1.3 answers in 1.2, and `min_version = tls13` refuses
   it. A server takes 1.3, and 1.2 from a client without 1.3; `min_version = tls13` makes it a server of 1.3
   alone. Groups in the order X25519MLKEM768, X25519, P-256, P-384; P-521 and X448 only when listed. The first
   ClientHello carries a key share of the hybrid and one of X25519, so a server of either answers in one round
   trip, and a server of P-256 or P-384 alone costs a HelloRetryRequest. Cipher suites in the order AES-128-GCM,
   ChaCha20-Poly1305, AES-256-GCM. A [config](config.md) narrows both lists and reorders them; the first group given
   is the one shared first.
8. The middlebox compatibility mode is on (RFC 8446 §D.4): a session id of 32 random bytes and a
   `change_cipher_spec` record after the first flight, as Go, OpenSSL and the browsers send them. It is not a
   setting.
9. The server's name is `config::server_name`, or the host of the address given to [connect](connect.md). It is
   sent as SNI (never for an IP address) and checked against the leaf's names, or its IP addresses for an address.
   `insecure_skip_verify` takes the chain unchecked. It is for tests: with it, any machine in the path can read and
   change the traffic.
10. A private key never lies in managed memory. An [identity](identity/README.md) keeps its key in an unmanaged block of
    its own, never copied, and zeroed by its [close](identity/close.md), for every copy; its PEM is read where it lies, from a
    [secret_bytes](../../crypto/secret_bytes/README.md) of [crypto::read_secret](../../crypto/secret/README.md). The same
    holds for the secrets of resumption: a session's key in a client's cache and the keys a server seals its tickets
    under lie in unmanaged blocks, zeroed when a session is used, dropped or cleared, when a key is replaced and at
    [ticket_keys::close](ticket_keys/close.md).
11. The values of the namespace hold tracked pointers: an [identity](identity/README.md), a [revocation_cache](revocation_cache/README.md), a
    [session_cache](session_cache/README.md) and [ticket_keys](ticket_keys/README.md) are handles of one word, and a
    [config](config.md) and a [state](state.md) hold vectors, strings and certificates. They live where a
    `tracked_ptr` may: on a stack, in a task, in a managed object; in a global, in a
    [box](../../core/box/README.md).
12. A client certificate is the server's to ask for: `config::client_auth` `request` or `require`
    ([client_auth](client_auth.md)), the chain verified for client authentication against `config::client_roots`
    (the system's by default), whose authorities the server names; a client answers with the first of its
    `identities` whose key signs a scheme the server takes and whose chain one of those authorities issued, or with
    none. In TLS 1.3 the client's handshake is done before the server has read its certificate, so a client the
    server refuses learns it at its first read: `remote error: tls: certificate required` (or `unknown certificate
    authority`, `bad certificate`); the server's `accept` never gives such a connection.
13. A resumed session skips the certificates, never the key exchange. A server with `config::session_tickets` (on
    by default) sends one ticket with its first write after the handshake, before that write's data, sealed under
    its [ticket_keys](ticket_keys/README.md) and good for `config::ticket_lifetime` (a day by default, seven at
    most). RFC 8446 §4.6.1 lets it come "at any time after the server has received the client Finished": a client
    that waits for a ticket before it writes gets none until the server writes, and a client whose
    `psk_key_exchange_modes` lack `psk_dhe_ke` gets none (§4.2.9: no ticket "not compatible with the advertised
    modes"). It is not a setting. A client with a [session_cache](session_cache/README.md) keeps it, by the server's
    name, port and ALPN protocols, and offers it once on its next connection there. The server takes it when its key
    still opens it, its lifetime is not over, its suite is of the hash the server chose and, where a client
    certificate is required, the session has one; anything else is a full handshake, and a ticket whose binder does not verify ends the handshake with
    `decrypt_error`. The [state](state.md) says `resumed` on both sides, and keeps the certificates of the handshake
    that made the session. Not here: 0-RTT early data (the server refuses it and skips the client's early records,
    RFC 8446 §4.2.10) and session ids and stateful caches on the server (a client of 1.2 that resumes by session id
    alone gets a full handshake).
14. TLS 1.2 is the restricted profile of NIST SP 800-52r2 on both sides, for peers without 1.3. A client offers it
    beside 1.3; a server takes it from a client whose hello lacks 1.3 (supported_versions, or its legacy_version
    alone), and answers in 1.2 with RFC 8446 §4.1.3's downgrade sentinel in its random, so that a client of 1.3
    whose offer was stripped by something between refuses the answer; a client that offered 1.3 and reads the
    sentinel refuses it with `illegal_parameter`. A server of 1.3 refuses TLS_FALLBACK_SCSV (RFC 7507) with
    `inappropriate_fallback`, and any peer of 1.1 or older with `protocol_version`. ECDHE alone (X25519, X448,
    P-256, P-384, P-521) and the six AEAD suites of [cipher](cipher.md): no RSA key transport, no DHE, no CBC (a client
    offering only those is refused with `handshake_failure`); the ServerKeyExchange signed by the leaf (PKCS #1
    v1.5 or PSS for RSA, ECDSA, Ed25519, Ed448) and checked under the verified leaf, whose key must be the suite's kind;
    signature_algorithms required of a client (RFC 9155: its absence means SHA-1); the extended master secret of
    RFC 7627 required both ways (a peer without it is refused with `handshake_failure`: without it a connection's
    keys can be made the same as another's); the null compression; RFC 5746's renegotiation_info, empty, and no
    renegotiation: a client passes a server's HelloRequest over, a server answers a ClientHello after the
    handshake with `no_renegotiation` (a warning) and ends the connection, its reads and writes failing with
    that alert. Client certificates as in 1.3, the CertificateVerify over the handshake's messages; a server
    that requires one refuses an empty Certificate with `handshake_failure` (1.2 has no
    `certificate_required`). ALPN, `h2` included (RFC 9113 §9.2.2 asks for ECDHE and an AEAD, which every suite
    has); OCSP stapling by the `CertificateStatus` message (RFC 6066 §8). Resumption: a client with a
    [session_cache](session_cache/README.md) resumes 1.2 sessions (RFC 5246 §7.3), the server's ticket (RFC 5077,
    asked for while `config::session_tickets` is on) or, without one, the session id it named, kept in the same
    cache as 1.3's and offered on the next connection, a ticket with a fresh random session id beside it; a
    server issues a ticket after a full handshake to a client that asks, sealed under its
    [ticket_keys](ticket_keys/README.md) (a content of its own: a 1.3 ticket never resumes 1.2, nor the
    reverse) and takes it back while its lifetime runs, for the same name (SNI), suite and trust, and, where a
    client certificate is required, with the client's chain in it. A server that echoes the session id makes the
    abbreviated handshake: no certificates and no key exchange, the keys made of the session's master secret and
    the new randoms, the server's Finished first; the session's suite, else `illegal_parameter`, and the extended
    master secret, else `handshake_failure` (RFC 7627 §5.3); the [state](state.md) says `resumed` on both sides
    and keeps the session's chain and curve. Anything else is a full handshake. A client keeps a 1.2 session again
    after each resumption, a renewed ticket in place of the old (RFC 5077 §3.3), for the ticket's lifetime hint,
    seven days at most, or a day where the server names none (RFC 5246 §F.1.4), counted from the full handshake
    that made it; a server issues no new ticket in a resumed handshake, so its session ends `ticket_lifetime`
    after the full one. Not here: AES-CCM, a key update of 1.2's (none exists: the AES-GCM record limit, about
    380 GB on one connection, is not enforced, as in Go and OpenSSL), a server's session-id cache.
15. Revocation is the config's to ask for, `off` by default as in Go ([revocation_mode](revocation_mode.md)). With
    `config::revocation` set, a client asks for a staple (`status_request`, RFC 6066) in TLS 1.3 and 1.2 (the
    `CertificateStatus` message), and once the chain verified checks it, before the connection is given out: the
    leaf by the staple, verified under its issuer, every certificate but the root by the config's CRLs, and with
    `soft_fail` and `hard_fail` by the OCSP responders and CRL distribution points the certificates name, fetched
    over plain HTTP within `revocation_timeout` and kept in a [revocation_cache](revocation_cache/README.md). A
    revoked certificate ends the connection with `certificate_revoked`, a staple that does not verify and a leaf of
    OCSP Must-Staple (RFC 7633) without one with `bad_certificate_status_response`, a status `hard_fail` cannot have
    with `certificate_unknown`; the error's [certificate_reason](certificate_reason.md) is `revoked` or
    `revocation_unknown`. The [state](state.md) says the leaf's status and its source. A server with
    `client_auth` checks a client's chain the same way, but for the staple; it staples the response of its
    identity's leaf (an [identity](identity/README.md)'s, or fetched with `config::ocsp_stapling`) to a client that
    asks. Not here: the stapling of several responses (RFC 6961), a client's staple of its own certificate, OCSP
    over https and indirect CRLs.
16. The system's roots are, on macOS, the Keychain's trust settings: the system's anchors less those an
    administrator or the user distrusted, with those they trusted for TLS added
    ([certificate_pool::system](../../crypto/x509-certificate_pool/system.md)), read once through Security.framework,
    which the library links there (CMake's target does it); elsewhere, and where `SSL_CERT_FILE` or `SSL_CERT_DIR` is
    set, the bundle files of the system.
17. Errors are `io::error`s in the category `"tls"`, worded as Go words them. An alert this side sent reads
    `tls: bad certificate`; the code is the alert's number, so `e.code() == net::tls::alert::decode_error` asks
    for it ([alert](alert.md)). An alert the peer sent reads `remote error: tls: handshake failure`; one a server
    sends before its hello, in the clear, reads `remote error: tls: no application protocol, before the server's
    hello`, and a `close_notify` or a `protocol_version` there — how a server without TLS 1.3 answers a hello of 1.3
    alone — adds `(no TLS 1.3?)`; `alert_of` and `is_remote` give the alert. A chain that did not verify reads
    `tls: certificate signed by unknown authority`, and [certificate_reason](certificate_reason.md) gives the
    [x509::reason](../../crypto/x509-reason.md); the client's alert for it goes under the handshake keys, so the
    server reads `remote error: tls: bad certificate` (or `unknown certificate authority`). A
    [config](config.md) the handshake cannot
    start with is `EINVAL`, before a record is sent. The transport's own failures (`ETIMEDOUT`, `ECONNRESET`) stay
    what they are.
18. Encrypted Client Hello is RFC 9849, the version Go 1.27 speaks (0xfe0d), between this library and Go both ways.
    A client with `config::ech_config_list` seals its ClientHelloInner with [crypto::hpke](../../crypto/hpke.md) to
    the first config it has a KEM (X25519, P-256, P-384, P-521) and a suite of, the inner hello padded to the config's
    longest name and to a multiple of 32, and sends it inside an outer ClientHello of the config's public name with
    the same key shares; it speaks 1.3 alone and resumes no session. Its inner hello compresses no extension; a
    server reads the `ech_outer_extensions` of other clients (§5.1). A server with `config::ech_keys` opens the hello sealed to one of its keys,
    answers the inner one and marks its ServerHello (and a HelloRetryRequest) with the acceptance confirmation of
    §7.2; any other hello it answers as it came, with the `retry_configs` of its keys. A client whose hello was not
    taken verifies the server's chain for the public name, sends `ech_required` and fails with it; the error's
    connection is never given out, and [connect](connect.md) dials once more with the `retry_configs`
    ([ech_retry_configs](ech_retry_configs.md) reads them from the error of [client](client.md)). The
    [state](state.md) says `ech_accepted`. With `config::ech_from_dns` the client takes the list from the server
    name's DNS HTTPS record ([dns::lookup_https](../dns/lookup_https.md)) when it has none, and goes on without ECH
    when the record has no list it can use. Not here: GREASE ECH from clients without a config, and the split mode
    of a client-facing server forwarding to a backend.
19. A connection keeps what its records need, not its handshake. The handshake's state — the key shares, the ML-KEM
    key of the hybrid among them (7 KB), the transcript, the secrets of the key schedule, the buffers of its flights
    — is let go when the handshake ends, done or failed, its secrets zeroed first, in TLS 1.3 and 1.2 alike. What
    stays is the keys of the two directions, the buffers of the records, the chain and the choices of the
    [state](state.md), the little that a ticket or a key update after the handshake needs, and, on a client with a
    [session_cache](session_cache/README.md), the secret of TLS 1.3 its later tickets are made from, in an unmanaged
    block of its own, zeroed when the connection's reading ends (`close()`, a failure, the peer's `close_notify`). A
    connection of TLS 1.3 held by a client, established and idle, so takes about 20 to 25 KB of the process; one a
    server holds, with a task waiting to read it, about 20 KB.
20. A connection zeroes its secrets when its work ends, not when the collector takes it. The keys of each direction —
    the AEAD's key and IV, and the traffic secret a key update is made from — lie in an unmanaged block of the
    connection. The writing direction's are zeroed at `close()` and `async_close()` (after `close_notify`), at the
    `close_notify` of `close_write()`, when a write to the transport fails, when this side sends a fatal alert and
    when the peer's is read; the reading direction's at `close()`, when a read fails (on this side's alert or the
    peer's) and when the peer's `close_notify` or the transport's end is read. A client's secret of TLS 1.3 for later
    tickets (rule 19) goes with the reading keys: a ticket comes only while the connection reads, so no resumption is
    lost by it. The exporter's secret, on both sides (TLS 1.3's exporter master secret, 1.2's master secret), is
    zeroed at `close()` and `async_close()` and at a failure in either direction, but neither at the peer's
    `close_notify` nor at `close_write()`: [export_keying_material](export_keying_material.md) answers until then
    (NTS-KE, RFC 8915, exports after the server's `close_notify`), and with `io::errc::closed` after. A handshake
    that fails — an alert, the transport's error, the deadline — zeroes every key it installed and every secret of
    its own before [client](client.md), [server](server.md) or [connect](connect.md) returns the error. A record
    written, a record opened or an export in progress when `close()` runs on another thread finishes under its keys,
    and that operation zeroes them as it ends; nothing is sealed, opened or exported under them afterwards. The cost:
    two uncontended atomic operations on one word each time the writing keys are taken for a record, for each record
    opened and for each export, and no allocation; the zeroing adds 24 bytes to the connection's object. The secrets
    of the program's handles — an [identity](identity/README.md)'s key, the keys of [ticket_keys](ticket_keys/README.md),
    the sessions of a [session_cache](session_cache/README.md) — are zeroed as rule 10 says.
21. A server answers a peer that breaks the protocol as RFC 8446 and RFC 5246 say; where they leave a choice, or
    where the library chose otherwise, it answers as follows. The server is run against tlsfuzzer's scripts, TLS 1.3
    and 1.2, by the ctest entry `tls_tlsfuzzer` (`tests/net/tlsfuzzer`), which holds every conversation whose
    answer differs from the script's with its reason.
    - A handshake message is at most 64 KiB, a `Certificate` 256 KiB (Go's limits), its length checked as soon as
      its header arrives: beyond, the handshake ends with `illegal_parameter`. The RFCs allow 2^24 − 1 bytes, so a
      legal ClientHello is refused when it is larger (a padding extension of 64 KiB, some 16 000 extensions, 32 000
      signature schemes), and so is a legal chain of more than 256 KiB, the client's included. Chains of the Web
      PKI and of ML-DSA stay far below it (three certificates of ML-DSA-87 take about 23 KB); chains of SLH-DSA's
      fast variants, about 50 KB a certificate at the highest level, would pass it at six. Lifting it is a larger
      constant, and with it the memory a peer may make a handshake hold before anything is verified.
    - A ClientHello whose `legacy_version` is 0x0300 or less is refused with `protocol_version` (RFC 8446
      Appendix D.5), whatever `supported_versions` says; one that offers 1.3 with any other value than 0x0303 there
      with `illegal_parameter` (§4.1.2: it "MUST be set to 0x0303"). An SSL 2.0 compatible ClientHello is refused
      with `unexpected_message` (Appendix D.5: accepting one is "NOT RECOMMENDED").
    - A `change_cipher_spec` record of the byte 1 is dropped, any number of them, from the first ClientHello to the
      client's `Finished` (§5: "MUST simply drop it"); what bounds them is `handshake_timeout`, and each is dropped
      without an allocation.
    - A client's alert in the clear after the server's hello (Appendix A.1: "clients may send alerts that derive
      from post-ServerHello messages in the clear") is read: one record of type alert and two bytes, from the
      moment the server reads under the handshake keys to the first record that opens under them. It ends the
      handshake whatever its level, a `close_notify` and a warning too, nothing is sent back, and the error says
      `the alert came in the clear, unauthenticated`: no key vouches for it, and a machine on the path that wrote
      it could have ended the handshake anyway. Any other record in the clear there but the `change_cipher_spec`
      above, and any after the first record that opened, is `unexpected_message`.
    - The second ClientHello after a HelloRetryRequest must keep the suite, the session id and the cookie, carry
      the share asked for and no early data, else `illegal_parameter`; its other extensions are not compared with
      the first's (an extension added, removed, changed or moved is taken): §4.1.2 binds the client to send the
      same, and both hellos enter the transcript that the `Finished` messages cover.
    - An empty key share of X25519 or X448 is `decode_error` (the share's `key_exchange` is `<1..2^16-1>`); one of
      the wrong length `illegal_parameter`.
    - A server does not negotiate `record_size_limit` (RFC 8449): it reads a client's, refusing a value under 64
      with `illegal_parameter`, and answers none, so each side writes records of up to 16 KB (§4: "If this
      extension is not negotiated, endpoints can send records of any size permitted by the protocol").
    - Not here: the AES-CCM suites of 1.3 (`TLS_AES_128_CCM_SHA256` and `_8_SHA256`), the finite-field groups of
      RFC 7919, the brainpool curves (RFC 8734), RSASSA-PSS keys (`rsa_pss_pss_*`), DSA, certificate compression
      (RFC 8879), the heartbeat extension (RFC 6520), post-handshake client authentication (§4.6.2), external PSKs
      and `psk_ke`, renegotiation (rule 14), and a server's session-id cache. A client that offers only suites,
      groups or signature schemes of these is refused with `handshake_failure`; a hello without `supported_groups`,
      `key_share` or `signature_algorithms`, as one of an external PSK or of `psk_ke` alone is, with
      `missing_extension`; the extensions of certificate compression, heartbeat and post-handshake authentication
      are ignored; renegotiation and a session id are answered as rules 14 and 13 say.
    - A server that ends a handshake with an alert closes the connection after it; when the peer's records are
      still unread on the socket, the system answers the close with a reset, which may reach the peer before the
      alert does, so the peer sees the connection reset rather than the alert.

## Functions

| Function | Header | Description |
|---|---|---|
| [alert_of](alert_of.md) | `tls/error.h` | the alert of a TLS error, this side's or the peer's |
| [category](category.md) | `tls/error.h` | the error category of TLS, `"tls"` |
| [certificate_reason](certificate_reason.md) | `tls/error.h` | why the server's chain did not verify |
| [client, async_client](client.md) | `tls.h` | the client's handshake over a connection there is |
| [connect, async_connect](connect.md) | `tls.h` | a TCP connection to an address and the client's handshake over it |
| [ech_config_list](ech_config_list.md) | `tls.h` | the ECHConfigList of a server's keys, for its DNS HTTPS record |
| [ech_retry_configs](ech_retry_configs.md) | `tls.h` | the retry_configs of a server that rejected a client's ECH, from the error |
| [export_keying_material](export_keying_material.md) | `tls.h` | keying material of a connection, the same at both ends (RFC 8446 §7.5, RFC 5705) |
| [is_remote](is_remote.md) | `tls/error.h` | checks whether the peer sent the alert of an error |
| [listen, async_listen](listen.md) | `tls.h` | a listener whose `accept` gives connections after their handshake: on an address, or over a listener |
| [make_error_code](make_error_code.md) | `tls/error.h` | an alert as a `std::error_code` |
| [server, async_server](server.md) | `tls.h` | the server's handshake over a connection there is |
| [state_of](state_of.md) | `tls.h` | what the handshake of a connection settled |

## Classes

| Class | Header | Description |
|---|---|---|
| [client_hello](client_hello.md) | `tls.h` | what a client's hello asks a server for: the name and the protocols, given to `config::identity_for` |
| [config](config.md) | `tls.h` | the settings of a connection, a value: Go's `tls.Config` |
| [ech_key](ech_key/README.md) | `tls.h` | a server's key of Encrypted Client Hello: its ECHConfig and HPKE private key |
| [identity](identity/README.md) | `tls.h` | a certificate chain with its private key, in PEM or a key of crypto, a server's or a client's, a handle of one word; its OCSP staple |
| [revocation_cache](revocation_cache/README.md) | `tls.h` | what the online checks of revocation fetched, OCSP answers and CRLs, until their `nextUpdate` |
| [session_cache](session_cache/README.md) | `tls.h` | the sessions a client resumes, by server: Go's `ClientSessionCache` |
| [state](state.md) | `tls.h` | what the handshake settled: the suite, the group, the name, the protocol, the chain, the resumption |
| [ticket_keys](ticket_keys/README.md) | `tls.h` | the keys a server seals its session tickets under, rotated |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [alert](alert.md) | `tls/error.h` | the alerts of TLS 1.3 and 1.2's `no_renegotiation`, by their numbers on the wire |
| [cipher](cipher.md) | `tls.h` | the cipher suites: TLS 1.3's, and TLS 1.2's (ECDHE with an AEAD) |
| [client_auth](client_auth.md) | `tls.h` | whether a server asks the client for a certificate |
| [group](group.md) | `tls.h` | the key exchange groups: X25519MLKEM768, X25519, P-256, P-384, P-521, X448 |
| [revocation_mode](revocation_mode.md) | `tls.h` | whether and how the peer's chain is checked for revocation: off, staple_only, soft_fail, hard_fail |
| [revocation_source](revocation_source.md) | `tls.h` | where a connection's revocation status came from: the staple, OCSP, a CRL |
| [version](version.md) | `tls.h` | the versions: TLS 1.2 and 1.3, both sides |

## Objects and types

| Name | Header | Description |
|---|---|---|
| `identity_function` | `tls.h` | `function<async::task<expected<identity, io::error>>(const client_hello&)>`: a server's identity for a hello, the type of `config::identity_for` ([client_hello](client_hello.md)) |

## See also

- [net](../README.md): the [connection](../connection/README.md) a handshake gives and the [listener](../listener/README.md)
  `listen` makes; [tcp::connect](../tcp/connect.md) and [tcp::listen](../tcp/listen.md) under them
- [http](../http/README.md): https over this namespace, [client](../http/client/README.md) and
  [server](../http/server/README.md)
- [crypto::x509](../../crypto/x509.md): the verification of the chain; [mlkem](../../crypto/mlkem.md),
  [x25519](../../crypto/x25519.md): the key shares
- RFC 8446 (TLS 1.3), RFC 5246 (TLS 1.2), RFC 7627 (the extended master secret), RFC 8422 (ECDHE and ECDSA in
  1.2), RFC 5746 (renegotiation_info), RFC 5077 (the session tickets of 1.2), RFC 7507 (TLS_FALLBACK_SCSV),
  RFC 9155 (no SHA-1 in 1.2's signatures), NIST SP 800-52r2 (the profile of 1.2), RFC 8448 (the traces the handshake and the PSK binder are tested against byte for byte), RFC 7301 (ALPN),
  RFC 8449 (record size limit), draft-ietf-tls-ecdhe-mlkem (X25519MLKEM768), RFC 6066 (status_request), RFC 6960
  (OCSP), RFC 5280 (CRLs), RFC 7633 (Must-Staple)
- `tests/net/tls_revocation.cpp`: revocation and stapling against OpenSSL's responder and `s_server -status_file`
  and Go's crypto/tls
- `tests/net/tls_*.cpp`: the record layer, the key schedule, the messages, both handshake machines against RFC 8448,
  client certificates and resumption (`tls_auth.cpp`, `tls_resumption.cpp`), and interoperability with OpenSSL and
  Go (`tests/net/tls_interop.cpp`); `tests/net/fuzz/tls_*_fuzz.cpp`
