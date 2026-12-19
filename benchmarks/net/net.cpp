//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The net module, stage 1a: sockets on the loopback and addresses. One case
// per run; prints one line, ns per operation, for compare.sh (CASES=net;
// benchmarks/go/net/main.go has the Go side, the same cases).
//
//   net pingpong sgcl [n]   64 B there and back over one TCP connection, both ends tasks: per round trip
//   net pingpongmany sgcl [n] [k]  pingpong over k connections at once (2 x the cores: more tasks than workers),
//                           both ends tasks: per round trip of all (RULES 7, DESIGN 1122)
//   net pingpong_deadline sgcl [n]  pingpong whose client sets its read deadline before each round trip, each one
//                           earlier than the one before (an hour from the start less a millisecond a round): the
//                           descriptor's armed timer moved earlier in place per round (DESIGN 1085 C), the cost of
//                           a deadline per request (Go: SetReadDeadline the same)
//   net pingpong_thread sgcl [n]  64 B there and back over one TCP connection (no delay), the client a plain thread
//                           (connection::write, read_full) and the server a plain thread (read, write): a net
//                           client's blocking loop, each end's wait a thread's descriptor wait (DESIGN 1443): per
//                           round trip, with the median and the 90th and 99th percentile of the client's round
//                           trips and the processor time a round trip (Go: goroutines, blocking Read and Write)
//   net pingpong_thread_tasks sgcl [n]  the same client against a server of tasks (async_copy_to): the client's
//                           wait alone is a thread's (Go: pingpong_thread)
//   net pingpong_threadmany sgcl [n] [k]  k such pairs of threads at once (2 x the cores), n round trips in all:
//                           per round trip of all
//   net stream sgcl [mb]    mb megabytes (1024 by default) one way over one connection, 32 KB writes: per byte, and GB/s
//   net duplex sgcl [mb]    mb megabytes (64 by default) each way over one connection at once, both ends a writing
//                           task and a reading task on the one connection, 1 KB writes and reads of up to 1 KB:
//                           per byte moved (both ways counted), and GB/s
//   net connect sgcl [n]    tcp::async_connect and async_accept on the loopback, the server's side closed, the
//                           client's read of its end, the client's close: per connection
//   net parse sgcl [n]      ip_address::parse of a mix of IPv4 and IPv6 text: per address
//   net format sgcl [n]     ip_address::to_string of the same mix: per address
//   net format_endpoint sgcl [n]  endpoint::to_string of the same mix, each with a port: per endpoint
//   net url sgcl [n]        url::parse of a mix of absolute URLs: per URL (Go's url.Parse
//                           reads RFC 3986, not the WHATWG standard: a different amount of work)
//   net url_ctext sgcl [n]  url::parse of four short absolute URLs given as C text: per URL (DESIGN 971)
//   net url_kept sgcl [n]   the same given as kept strings
//   net query_get_ctext sgcl [n]  query_params::get of four names (one missing) in a query of four pairs, each
//                           name C text: per lookup (Go: url.Values.Get)
//   net query_get_kept sgcl [n]   the same, each name a kept string
//   net dns_ip_ctext sgcl [n]  dns::lookup of "127.0.0.1" as C text, an address the system's resolver is not
//                           asked for: per lookup (Go: net.LookupIP of the same)
//   net dns_ip_kept sgcl [n]   the same of a kept string
//   net http_parse sgcl [n] a request head of twelve fields checked by the server's parser: per head
//                           (Go: http.ReadRequest over a bufio.Reader of the same bytes)
//   net http_hello sgcl [n] GET of a 13-byte body, the module's client and server on the loopback,
//                           one kept connection, one request after another: per request
//   net http_accept sgcl [n]  GET of a 13-byte body on a connection of its own (2000 by default): a TCP
//                           connection, the request with Connection: close, the answer read to the
//                           server's close, the close: per connection, the server's accept path each
//                           time (Go: the same over net.Dial against net/http's server)
//   net http_accept_share sgcl [n]  the same with max_connections_per_address 100 (DESIGN 1102): one
//                           lookup of the peer's address and its row made and dropped per connection
//                           (Go has no such share: compared with http_accept's Go line)
//   net http_dial sgcl [n]  GET of a 13-byte body through the module's client, the server answering with
//                           Connection: close (2000 by default): the client dials a connection for every
//                           request, under its pool's stop token (DESIGN 1351): per request (Go: the same
//                           over http.Client)
//   net http_dial_fn sgcl [n]  the same with a dial function of the program (tcp::async_connect under the token
//                           given): each dial under a stop source of its own (Go: Transport.DialContext)
//   net h2_upload sgcl [n] [k]  a POST of a k-byte body (32768 by default) over HTTP/2 by prior knowledge, one
//                           kept connection, the handler reading it whole: per request (DESIGN 1388)
//   net h2_download sgcl [n] [k]  a GET of a k-byte body the same way, the client reading it whole: per request
//   net h2_swing sgcl [n] [c]  h2_upload of 32 KB bodies over c live connections (500 by default), each its own
//                           client, taken in turn: each upload grows that connection's read buffer for its 16 KB
//                           frames and the buffer comes back to its block at rest, while the other connections
//                           hold theirs; per request, with the collector's line (SGCL_BENCH_GC=1) for the cycles
//                           and the collector's CPU (DESIGN 1412: the blocks counted); no Go side
//   net h2_swing_at_once sgcl [n] [c]  the same uploads in rounds of c at once, one a connection, each round
//                           awaited whole (16 rounds by default): the buffers of all c connections grow and come
//                           back together, the swing summed over the holders; no Go side
//   net serve_range sgcl [n]  GET of bytes 1000-1999 of a file of 1 MB served by http::file_server (a weak ETag of
//                           its size and time), the module's client and server on the loopback, one kept
//                           connection: per request (Go: http.ServeContent with the same ETag set first)
//   net serve_ranges sgcl [n] the same with two ranges of 100 bytes: a multipart/byteranges body
//   net serve_etag sgcl [n] the same with If-None-Match the file's tag: a 304
//   net serve_handler_range sgcl [n]  the handler alone, no network: file_server answering a test_request into a
//                           response_recorder, bytes 1000-1999 of the file of 1 MB: per request (Go: httptest's
//                           NewRequest and NewRecorder around the same http.ServeContent)
//   net serve_handler_etag sgcl [n]   the same with If-None-Match the file's tag: a 304
//   net mw_none sgcl [n]    a GET of a handler writing "hello" through the server's routing alone, into a
//                           response_recorder, no network: per request (Go: the handler into httptest's recorder)
//   net mw_chain_filter sgcl [n]  the same through ten filters of use(), (request, response_writer) -> bool
//                           (Go: ten func(http.Handler) http.Handler that call the next)
//   net mw_chain_around sgcl [n]  the same through ten arounds of use(), a task awaiting next(r, w)
//   net mw_csrf sgcl [n]    a POST of Sec-Fetch-Site same-origin through csrf's origin check (Go:
//                           http.CrossOriginProtection's Handler)
//   net auth_basic sgcl [n] a GET with Authorization: Basic let in by basic_auth, into a recorder (Go:
//                           r.BasicAuth and the same comparison before the handler)
//   net auth_digest_int sgcl [n]  a POST of 64 bytes with Authorization: Digest (SHA-256, qop auth-int, a
//                           count a request) let in by digest_auth, into a recorder: the credentials
//                           checked before the body and again after it, the body hashed (DESIGN 1429);
//                           no Go side (Go's standard library has no Digest)
//   net http_post sgcl [n]  a token endpoint's exchange over one kept connection: a form of 166 bytes POSTed
//                           and read whole by the handler, a JSON answer of 143 bytes read whole (text())
//   net http_post_secret sgcl [n]  the same as secrets: set_secret_body, set_secret_response, secret_text()
//                           (DESIGN 1608; Go: http_post, which has no secret form)
//   net h2_post, h2_post_secret sgcl [n]  the same two over HTTP/2 by prior knowledge
//   net oauth2_token sgcl [n]  a token of the client credentials grant, client_secret_post, from an endpoint
//                           on the loopback (Go: the form POSTed with net/http, the answer through encoding/json)
//   net oauth2_get sgcl [n] http_hello through a token source's client (oauth2::token_source::client): the
//                           token taken under the source's lock and sent as Authorization: Bearer, which
//                           the handler checks (Go: x/oauth2's Transport written with the standard library,
//                           a mutex around the token and the request cloned with the header)
//   net oidc_verify sgcl [n] an ID token of ES256 verified by a discovered provider, its keys fetched once:
//                           the signature, iss, aud, exp, iat and the nonce (Go: the compact JWS split, ecdsa.Verify
//                           and the claims of encoding/json checked by hand, the standard library alone)
//   net compress_json sgcl [n]  a JSON body of 64 KB through the compression middleware, gzip at the standard level,
//                           into a recorder: per response, and its bytes (Go: compress/gzip.NewWriter in the handler)
//   net compress_stream sgcl [n]  the same body in 16 flushes of 4 KB, each a sync flush
//   net dns_parse sgcl [n]  a DNS response read as the resolver reads it (the id and the question
//                           checked, every section walked, the records of the type decoded into
//                           strings), MX of five, TXT of three, SRV of three in turn: per message
//   net dns_https_parse sgcl [n]  a DNS response of two HTTPS records (RFC 9460: alpn, ipv4hint, ech,
//                           ipv6hint; alpn, port) read as the resolver reads it and each record typed as
//                           dns::lookup_https gives it: per message (Go: a decoder written by hand, the
//                           standard library having no HTTPS records)
//   net dns_lookup sgcl [n] dns::async_lookup_mx of five records against a server on the loopback
//                           that answers from memory, one lookup after another: per lookup
//   net dns_forward sgcl [n] dns_lookup through the module's name server: a dns::name_server on the loopback
//                           forwarding to dns_lookup's server, its cache off (cache_size 0), so every
//                           question takes the recursion path (a place of the 1000 and of its address's
//                           share, max_pending_per_address, DESIGN 1248), one lookup after another: per
//                           lookup (no Go side: Go's standard library has no DNS server)
//   net socks5_connect sgcl [n]  net::socks5::async_connect to an IPv4 target through a minimal SOCKS5
//                           server on the loopback (no authentication; the server dials the target and
//                           replies), then closed: per connection (Go: the same server and a minimal
//                           client by hand, the standard library having no SOCKS dialer of its own)
//   net socks5_server sgcl [n]  socks5_connect through the module's own server (net::socks5::server,
//                           CONNECT, the relay both ways) instead of the minimal one: per connection
//                           (Go: its socks5_connect, the standard library having no SOCKS5 server)
//   net proxy_get sgcl [n]  GET of a 13-byte body as http_hello, through a minimal HTTP forward proxy on
//                           the loopback (the request in absolute-form rewritten to origin-form, one kept
//                           connection to the origin; the same proxy on both sides): per request
//   net multipart_parse sgcl [n]  a multipart/form-data body of 20 fields and one file part of 1 MB, in
//                           memory, read part by part by http::multipart_reader, the contents read 32 KB
//                           at a time: per body, and MB/s (Go: mime/multipart.Reader)
//   net multipart_write sgcl [n]  the same form written by http::form, its file of 1 MB read from a file in
//                           $TMPDIR, the body read 32 KB at a time and dropped: per body, and MB/s
//                           (Go: mime/multipart.Writer to io.Discard, the file copied in)
//   net udp_multicast sgcl [n] 64 B sent to a group of 239.255/16 on the loopback interface and
//                           received by a socket that joined it (listen_multicast), one after
//                           the other in one task: per datagram
//   net tls_handshake sgcl [n]  a TCP connection and a full TLS 1.3 handshake on the loopback (X25519, the ECDSA P-256
//                           leaf of tests/net/tls_testdata, tickets on, none kept by the client), one byte read, both
//                           closed: per connection (run from the root of the tree: the certificates' paths)
//   net tls_resume sgcl [n] the same, every handshake resuming the session of the one before (the client's cache)
//   net tls_mtls sgcl [n]   tls_handshake with a client certificate (ECDSA P-256), required and verified
//   net tls_identity_for sgcl [n]  tls_handshake with the server's identity given by config::identity_for (a task
//                           answering at once; Go's GetCertificate): the choice's race against the handshake's deadline
//   net tls_ech sgcl [n]    tls_handshake with Encrypted Client Hello (RFC 9849): the server's key DHKEM(X25519) with
//                           HKDF-SHA256 and AES-128-GCM, the public name public.example, the client given its list
//   net tls_stream sgcl [mb]  stream over one TLS 1.3 connection (the configs of tls_handshake, AES-128-GCM): mb
//                           megabytes (1024 by default) from the client to the server, 32 KB writes and reads,
//                           records sealed and opened in the one process: per byte, and GB/s
//   net tls_stream_chacha sgcl [mb]  tls_stream with the client offering TLS_CHACHA20_POLY1305_SHA256 alone: per
//                           byte, and GB/s (no Go side: Go's TLS 1.3 suites are not configurable)
//   net tls12_server_handshake sgcl [n]  tls_handshake of TLS 1.2: the client kept to 1.2 (max_version) against the
//                           module's server of the same config (1.2 on by default): per connection
//   net tls12_server_resume sgcl [n]  the same, every handshake resuming the session of the one before by the
//                           server's ticket (the abbreviated handshake of RFC 5246 §7.3)
//   net tls12_stream sgcl [mb]  tls_stream over TLS 1.2 (ECDHE-ECDSA-AES128-GCM-SHA256: the record's explicit nonce
//                           and the 1.2 additional data): per byte, and GB/s
//   net tls_duplex sgcl [mb]  duplex over one TLS 1.3 connection (the configs of tls_stream), 64 MB each way by
//                           default: per byte moved, and GB/s
//   net ws_echo sgcl [n]    a WebSocket text message of 64 B there and back, the module's client and
//                           server over one connection: per round trip (Go: a minimal peer written by
//                           hand from RFC 6455 with the standard library alone, both sides)
//   net ws_throughput sgcl [n]  binary messages of 1 MB from the client to the server, one way over one
//                           connection, masked: per message, and MB/s
//   net sse_events sgcl [n] Server-Sent Events of about 30 B through one stream, the module's event_stream
//                           (each flushed as it is sent) to its event_reader: per event, and events/s
//                           (Go: http.Flusher and a reader of bufio lines written by hand)
//   net ocsp_verify sgcl [n]  ocsp_response::parse and verify of tests/crypto/data/revocation's good response (a
//                           delegated responder: its certificate checked under the issuer, the response under it,
//                           the CertID and the times): per response (Go: x/crypto/ocsp ParseResponseForCert,
//                           benchmarks/go/ocsp, a module of its own)
//   net crl_1k sgcl [n]     revocation_list::parse of $SGCL_CRL_DIR/crl_1000.der (1000 entries, made by Go's
//                           `ocsp crl_make`), check_signature_from the intermediate, lookup of its last serial: per
//                           list (Go: x509.ParseRevocationList, CheckSignatureFrom, the entries scanned)
//   net crl_100k sgcl [n]   the same of crl_100000.der
//   net tls_staple sgcl [n] a TCP connection and a full TLS 1.3 handshake (X25519, the fixtures' good leaf and its
//                           intermediate), the server stapling the good response, the client verifying it
//                           (revocation_mode::staple_only), one byte read, both closed: per connection
//   net tls_nostaple sgcl [n]  the same without a staple and without revocation
//   net tls12_handshake sgcl [n]  a TCP connection and a full TLS 1.2 handshake (the client's default config:
//                           1.3 and 1.2 offered) to Go's `net tls12_server` at $SGCL_TLS12_SERVER, one byte
//                           read, closed: per connection (tls12_server_handshake is against the module's server)
//   net tls12_resume sgcl [n]  the same, every handshake resuming the session of the one before (the client's
//                           cache: the abbreviated handshake of TLS 1.2 by the ticket of Go's server)
//   net cookie_jar sgcl [n] a response's two Set-Cookie (parsed once, before the loop) put in a jar of 20
//                           cookies of 5 sites, then the Cookie field of the request to the same URL (6
//                           cookies: path, then creation), on one thread: per request (Go: net/http/cookiejar
//                           with a nil PublicSuffixList, x/net/publicsuffix not being in the standard library;
//                           this jar looks every host up in its embedded list)
//   net public_suffix sgcl [n]  http::registrable_domain of a mix of eight hosts (wildcards, exceptions,
//                           the private section, a punycode name): per host. No Go side: x/net/publicsuffix
//                           is not in the module cache
//   net reverse_proxy_get sgcl [n]  GET of a 13-byte body as http_hello, through http::reverse_proxy (a server's
//                           handler) to the backend, all three on the loopback, the client's connection to
//                           the proxy and the proxy's to the backend kept: per request (Go:
//                           httputil.NewSingleHostReverseProxy as the handler of a net/http server)
//   net reverse_proxy_stream sgcl [n]  GET of 1 MB through the same proxy, the backend writing it in 16 flushed
//                           pieces of 64 KB (chunked, no length: copied by the proxy as it comes): per
//                           request, and MB/s
//   net acme_server sgcl    an acme::test_server on the loopback (challenges valid as answered, certificates
//                           issued at once): prints "directory URL", serves until stdin ends or it is killed;
//                           both sides' clients run against this one server
//   net acme_order sgcl [n] a full order of one name against the acme_server at $SGCL_ACME_DIRECTORY, the account
//                           registered once before the loop: newOrder, the authorization, its http-01 challenge
//                           answered, the order polled ready, a P-256 key and its CSR made, finalize, the chain
//                           downloaded: per order (Go: golang.org/x/crypto/acme v0.31.0, benchmarks/go/acme, a
//                           module of its own)
//   net acme_jws sgcl [n]   one request's JWS as the client signs it: the protected header (alg, kid, nonce,
//                           url) as JSON, the payload {"csr":...} of 410 bytes, both base64url, ECDSA P-256 over
//                           SHA-256, the flattened JSON: per request
//   net acme_keyauth_ctext sgcl [n]  account_key::key_authorization of RFC 8555's token (43 characters) given as
//                           a literal: token "." thumbprint, per call (Go: x/crypto/acme's
//                           Client.HTTP01ChallengeResponse, which computes the thumbprint each call)
//   net acme_keyauth_kept sgcl [n]   the same, the token a string the program keeps
//   net dot_lookup sgcl [n] dns::async_lookup_mx of five records over DNS over TLS (RFC 7858) against a server
//                           on the loopback answering from memory (dns_lookup's answer, framed by its length),
//                           one kept connection, one lookup after another: per lookup (Go: a client written by
//                           hand with crypto/tls, a reader goroutine handing the answers out by id, the same
//                           padded query, dns_parse's decoder)
//   net doh_lookup sgcl [n] the same over DNS over HTTPS (RFC 8484): POST of application/dns-message to the
//                           module's http::server over TLS, HTTP/2 by ALPN, one kept connection: per lookup
//                           (Go: net/http's client and server, HTTP/2, the same decoder)
//   net mdns_parse sgcl [n] a multicast DNS response (a PTR, its SRV, TXT, A and AAAA, the names compressed) read
//                           whole, the names inside the rdata made canonical: per message (Go: a reader written
//                           by hand from RFC 1035 and RFC 6762, the standard library having no DNS codec)
//   net mdns_build sgcl [n] the same response written from its records, the names compressed: per message
//   net mdns_roundtrip sgcl [n]  a legacy unicast query (RFC 6762 §6.7) of a PTR to the loopback's group, answered
//                           by the module's responder (dns_sd::publish on the loopback) with the PTR, SRV, TXT and
//                           addresses: per round trip (Go: a responder written by hand over
//                           net.ListenMulticastUDP, the same messages)
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <benchmarks/placement.h>   // SGCL_BENCH_PAD_PAGES: the scheduler's objects moved on purpose, for A/B runs
#include <src/net/detail/dns_resolver.h>
#include <src/net/http/request_state.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/detail/parser.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/mdns_message.h>
#include <benchmarks/placement.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/time.h>
#include <sgcl/net/net.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/dns_server/name_server.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/tls.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/url.h>
#include <sgcl/net/http/http.h>
#include <sgcl/slog.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/io.h>

using namespace sgcl::net;
using namespace sgcl::async;

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    const char* const Addresses[] = {"127.0.0.1", "10.1.2.3", "192.168.100.200", "8.8.8.8", "::1", "2001:db8::1", "fe80::1:2:3:4", "2001:db8:85a3::8a2e:370:7334", "::ffff:192.0.2.128", "2606:4700:4700::1111"};

    // The short URLs, query names and host of url_ctext/url_kept, query_get_ctext/query_get_kept and
    // dns_ip_ctext/dns_ip_kept (DESIGN 971): the cost of the text parameter, C text against a kept string
    const char* const ShortUrls[] = {"https://example.com/a", "http://example.org/b?q=1", "https://api.example.net/v1", "http://host.example/x#y"};

    const char* const QueryNames[] = {"name", "lang", "b", "zz"};

    // url_scheme and url_userinfo: the same URLs without and with a userinfo
    const char* const SchemeUrls[] = {"amqp://broker.example.com:5672/vhost", "nats://nats.example.com:4222", "mqtt://mqtt.example.com:1883/t",
                                      "ldap://ldap.example.com:389/dc=example,dc=com"};
    const char* const UserinfoUrls[] = {"amqp://guest:s3cret-pass-0123456789@broker.example.com:5672/vhost",
                                        "nats://alice:s3cret-pass-0123456789@nats.example.com:4222",
                                        "mqtt://bob:s3cret-pass-0123456789@mqtt.example.com:1883/t",
                                        "ldap://admin:s3cret-pass-0123456789@ldap.example.com:389/dc=example,dc=com"};

    const char* const Urls[] = {"http://example.com/", "https://user:pass@example.com:8443/a/b/c?x=1&y=2#top", "http://10.0.0.1/index.html", "https://[2001:db8::1]:443/", "http://example.com/a/../b/./c/d?q=hello%20world", "ftp://ftp.example.org/pub/file.tar.gz", "https://api.example.com/v1/users/12345/orders?limit=50&offset=100", "ws://chat.example.com/socket"};

    // The responses of dns_parse, the same bytes as the Go side's
    const char* const DnsResponses[] = {
        "123481800001000500000001076578616d706c6503636f6d00000f0001c00c000f000100000e10001b00050d676d61696c2d736d74702d696e016c06676f6f676c65c014c00c000f000100000e100009000f04616c7431c02bc00c000f000100000e100009001904616c7432c02bc00c000f000100000e100009002304616c7433c02bc00c000f000100000e100009002d04616c7434c02b00002904d0000000000000",
        "123481800001000300000001076578616d706c6503636f6d0000100001c00c001000010000012c002524763d7370663120696e636c7564653a5f7370662e6578616d706c652e636f6d207e616c6cc00c001000010000012c004544676f6f676c652d736974652d766572696669636174696f6e3d7744384e3769314a544e546b657a4a34397377765757343866385f39787665524556346f422d304866356fc00c001000010000012c002c2b4d533d4534413638423941423242423936373042434531353431324636323931363136344330423230424200002904d0000000000000",
        "1234818000010003000000010c5f786d70702d736572766572045f746370076578616d706c6503636f6d0000210001c00c002100010000012c001900050032149505786d707031076578616d706c6503636f6d00c00c002100010000012c001900050032149505786d707032076578616d706c6503636f6d00c00c002100010000012c001f000a000014950b786d70702d6261636b7570076578616d706c65036e65740000002904d0000000000000"};

    // The response of dns_https_parse, the same bytes as the Go side's
    const char* const DnsHttpsResponse = "1234818000010002000000010663727970746f0a636c6f7564666c61726503636f6d0000410001c00c004100010000012c00880001000001000602683302683200040008a29f874fa29f884f000500470045fe0d0041c100200020c063bcfdd11a9f78e21166c33d757f678ed09e7326ed43ad107274a5c45cc53a0004000100010012636c6f7564666c6172652d6563682e636f6d000000060020260647000007000000000000a29f874f260647000007000000000000a29f884fc00c004100010000012c0020000203616c74076578616d706c6503636f6d00000100030268320003000220fb00002904d0000000000000";

    std::string unhex(const char* h) {
        std::string out;
        for (size_t i = 0; h[i] && h[i + 1]; i += 2) {
            auto v = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            out += char(v(h[i]) * 16 + v(h[i + 1]));
        }
        return out;
    }

    // The server of dns_lookup: each query answered from memory, its header
    // and question echoed, five MX records after them whose owner points to
    // the question's name (the same bytes as the Go side's server)
    task<> dns_serve(net::udp::socket s) {
        tracked_ptr<array<byte, 2048>> in = make_tracked<array<byte, 2048>>();
        tracked_ptr<array<byte, 2048>> out = make_tracked<array<byte, 2048>>();
        static const uint8_t record[] = {0xc0, 0x0c, 0, 15, 0, 1, 0, 0, 0x0e, 0x10, 0, 8, 0, 10, 3, 'm', 'x', '0', 0xc0, 0x0c};
        for (;;) {
            auto d = co_await s.async_receive_from(slice<byte>(in, in->data(), in->size()));
            if (!d) {
                co_return;
            }
            auto* q = reinterpret_cast<uint8_t*>(in->data());
            auto* a = reinterpret_cast<uint8_t*>(out->data());
            size_t end = 12;
            while (end < d->size && q[end] != 0) {
                end += size_t(q[end]) + 1;
            }
            end += 5;   // the root's zero, the type, the class
            if (d->size < end) {
                continue;
            }
            sgcl::detail::copy_bytes(a, q, end);
            a[2] = 0x81;
            a[3] = 0x80;
            a[6] = 0;
            a[7] = 5;
            a[8] = a[9] = a[10] = a[11] = 0;
            size_t n = end;
            for (int i = 0; i < 5; ++i) {
                sgcl::detail::copy_bytes(a + n, record, sizeof(record));
                a[n + 13] = uint8_t(10 * (i + 1));
                a[n + 17] = uint8_t('1' + i);
                n += sizeof(record);
            }
            (void)co_await s.async_send_to(slice<const byte>(out, out->data(), n), d->from);
        }
    }

    task<long> multicast_rounds(net::udp::socket out, net::udp::socket in, net::endpoint to, long n) {
        tracked_ptr<array<byte, 64>> block = make_tracked<array<byte, 64>>();
        tracked_ptr<array<byte, 2048>> room = make_tracked<array<byte, 2048>>();
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto w = co_await out.async_send_to(slice<const byte>(block, block->data(), block->size()), to);
            if (!w) {
                break;
            }
            auto r = co_await in.async_receive_from(slice<byte>(room, room->data(), room->size()));
            if (!r) {
                break;   // a datagram lost: the deadline ends the wait
            }
            ok += r->size == 64;
        }
        co_return ok;
    }

    // A case's figure lines, printed at the end of main only when the case's
    // check passed: a loop that broke early (a connect refused, a request
    // that failed) reports a failure and no figure, which the work left
    // undone would make look fast (DESIGN 808, 1146)
    std::string figures;

    // The secret forms of a request and a response (DESIGN 1608), or, in a
    // library without them (side A of an A/B), the plain forms oauth2 used
    // before: a body joined into a string, the answer read by text()
    template<class R>
    void post_secret_body(R& r, std::string_view form) {
        if constexpr (requires { r.set_secret_body(form); r.set_secret_response(); }) {
            r.set_secret_body(form);
            r.set_secret_response();
        } else {
            r.set_body(sgcl::string(form));
        }
    }

    template<class R>
    void forget_secret_body(R& r) {
        if constexpr (requires { r.set_secret_body(std::string_view()); }) {
            r.set_secret_body(std::string_view());
        }
    }

    template<class S>
    task<size_t> secret_answer_size(S res) {
        if constexpr (requires { res.async_secret_text(); }) {
            auto t = co_await res.async_secret_text();
            co_return t ? t->size() : 0;
        } else {
            auto t = co_await res.async_text();
            co_return t ? t->size() : 0;
        }
    }

    void report(const char* what, double wall, double ops, const char* extra = "") {
        char line[512];
        std::snprintf(line, sizeof line, "net %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), extra);
        figures += line;
    }

    // One upload of h2_swing_at_once: its own client's connection, the
    // answer checked into the round's count
    task<> swing_upload(net::http::client c, sgcl::string url, sgcl::string blob, sgcl::string count, tracked_ptr<std::atomic<size_t>> ok) {
        net::http::request r("POST", url);
        r.set_body(blob);
        auto res = co_await c.async_send(r);
        if (res) {
            auto text = co_await res->async_text();
            if (text && *text == count) {
                ok->fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    task<> echo(net::connection c) {
        (void)co_await c.async_copy_to(c);
        (void)c.close();
    }

    task<> serve(net::listener l, long connections) {
        for (long i = 0; i < connections; ++i) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            go(echo(*c));
        }
    }

    task<long> ping(net::connection c, long n) {
        tracked_ptr<array<byte, 64>> block = make_tracked<array<byte, 64>>();
        slice<byte> buf(block, block->data(), block->size());
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto w = co_await c.async_write(buf);
            if (!w) {
                break;
            }
            auto r = co_await c.async_read_full(buf);
            if (!r || *r == 0) {
                break;
            }
            ++ok;
        }
        (void)c.close();
        co_return ok;
    }

    // The server of pingpong_thread: one connection on a plain thread, every
    // read's bytes written back
    void serve_on_thread(const net::connection& c) {
        std::array<byte, 64> b;
        for (;;) {
            auto r = c.read(span<byte>(b.data(), b.size()));
            if (!r || *r == 0) {
                break;
            }
            if (!c.write(span<const byte>(b.data(), *r))) {
                break;
            }
        }
        (void)c.close();
    }

    // The client of pingpong_thread on a plain thread: n round trips, each
    // one's time kept in times
    long ping_on_thread(const net::connection& c, long n, uint32_t* times) {
        std::array<byte, 64> b = {};
        long ok = 0;
        auto last = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            if (!c.write(span<const byte>(b.data(), b.size()))) {
                break;
            }
            auto r = c.read_full(span<byte>(b.data(), b.size()));
            if (!r || *r == 0) {
                break;
            }
            auto now = bench::Clock::now();
            times[i] = uint32_t(std::min<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count(), 0xffffffffll));
            last = now;
            ++ok;
        }
        return ok;
    }

    // pingpong_thread, pingpong_thread_tasks and pingpong_threadmany: k
    // clients on plain threads, the servers plain threads or tasks; a warm-up
    // of 1000 round trips a client first (each thread's queue made, the first
    // waits done); false when a round trip failed
    bool pingpong_on_threads(const char* what, long n, unsigned k, bool server_tasks) {
        auto l = tcp::listen("127.0.0.1:0");
        if (!l) {
            return false;
        }
        // the connections live on this stack; the threads reach them by reference
        std::vector<std::thread> servers;
        sgcl::vector<net::connection> clients;
        sgcl::vector<net::connection> accepted;
        task<> served;
        if (server_tasks) {
            served = spawn(serve(*l, long(k)));
        }
        for (unsigned i = 0; i < k; ++i) {
            auto c = tcp::connect(l->local_endpoint());
            if (!c) {
                return false;
            }
            (void)c->set_no_delay(true);
            clients.push_back(*c);
            if (!server_tasks) {
                auto a = l->accept();
                if (!a) {
                    return false;
                }
                (void)a->set_no_delay(true);
                accepted.push_back(*a);
            }
        }
        for (unsigned i = 0; i < accepted.size(); ++i) {
            servers.emplace_back([&accepted, i] { serve_on_thread(accepted[i]); });
        }
        const long each = n / long(k);
        const long warm = 1000;
        std::vector<uint32_t> warm_times(size_t(warm) * k, 0);
        std::vector<uint32_t> times(size_t(each) * k, 0);
        std::atomic<long> done = {0};
        auto run = [&](long rounds, uint32_t* into) {
            std::vector<std::thread> ts;
            for (unsigned i = 1; i < k; ++i) {
                ts.emplace_back([&, i] { done.fetch_add(ping_on_thread(clients[i], rounds, into + size_t(rounds) * i), std::memory_order_relaxed); });
            }
            done.fetch_add(ping_on_thread(clients[0], rounds, into), std::memory_order_relaxed);
            for (auto& t : ts) {
                t.join();
            }
        };
        run(warm, warm_times.data());
        done.store(0);
        const double cpu0 = bench::cpu_seconds();
        auto t0 = bench::Clock::now();
        run(each, times.data());
        const double wall = bench::seconds_since(t0);
        const double cpu = bench::cpu_seconds() - cpu0;
        for (auto& c : clients) {
            (void)c.close();
        }
        for (auto& t : servers) {
            t.join();
        }
        if (server_tasks) {
            served.wait();
        }
        (void)l->close();
        const long all = each * long(k);
        std::sort(times.begin(), times.end());
        auto at = [&](double q) { return double(times[std::min(size_t(double(times.size()) * q), times.size() - 1)]); };
        char extra[160];
        std::snprintf(extra, sizeof extra, " threads=%u p50=%.0f p90=%.0f p99=%.0f cpu-per-round=%.1f", k, at(0.5), at(0.9), at(0.99), cpu * 1e9 / double(all));
        report(what, wall, double(all), extra);
        return done.load() == all;
    }

    // ping with a read deadline set before each round trip, earlier each time
    task<long> ping_deadline(net::connection c, long n) {
        tracked_ptr<array<byte, 64>> block = make_tracked<array<byte, 64>>();
        slice<byte> buf(block, block->data(), block->size());
        const time_point end = sgcl::clock::now() + std::chrono::hours(1);
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            c.set_read_deadline(end - std::chrono::milliseconds(i));
            auto w = co_await c.async_write(buf);
            if (!w) {
                break;
            }
            auto r = co_await c.async_read_full(buf);
            if (!r || *r == 0) {
                break;
            }
            ++ok;
        }
        (void)c.close();
        co_return ok;
    }

    task<size_t> sink(net::listener l) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return 0;
        }
        tracked_ptr<array<byte, 32768>> block = make_tracked<array<byte, 32768>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t total = 0;
        for (;;) {
            auto r = co_await c->async_read(buf);
            if (!r || *r == 0) {
                break;
            }
            total += *r;
        }
        (void)c->close();
        co_return total;
    }

    task<size_t> source(net::connection c, size_t bytes) {
        tracked_ptr<array<byte, 32768>> block = make_tracked<array<byte, 32768>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t sent = 0;
        while (sent < bytes) {
            auto w = co_await c.async_write(buf);
            if (!w) {
                break;
            }
            sent += *w;
        }
        (void)c.close();
        co_return sent;
    }

    // duplex: one end's writer, `bytes` in writes of 1 KB
    task<size_t> duplex_write(net::connection c, size_t bytes) {
        tracked_ptr<array<byte, 1024>> block = make_tracked<array<byte, 1024>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t sent = 0;
        while (sent < bytes) {
            auto w = co_await c.async_write(buf);
            if (!w) {
                break;
            }
            sent += *w;
        }
        co_return sent;
    }

    // duplex: one end's reader, until `bytes` came, reads of up to 1 KB
    task<size_t> duplex_read(net::connection c, size_t bytes) {
        tracked_ptr<array<byte, 1024>> block = make_tracked<array<byte, 1024>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t got = 0;
        while (got < bytes) {
            auto r = co_await c.async_read(buf);
            if (!r || *r == 0) {
                break;
            }
            got += *r;
        }
        co_return got;
    }

    // duplex: one end, its writer a task of its own beside its reader; the
    // bytes moved (sent and received), closed once both are done
    task<size_t> duplex_end(net::connection c, size_t bytes) {
        task<size_t> writer = spawn(duplex_write(c, bytes));
        size_t got = co_await duplex_read(c, bytes);
        size_t sent = co_await writer;
        (void)c.close();
        co_return got + sent;
    }

    task<size_t> duplex_serve(net::listener l, size_t bytes) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return 0;
        }
        co_return co_await duplex_end(*c, bytes);
    }

    // A failed accept (an error that will not pass: the accept waits out a
    // lack of descriptors, EMFILE, itself) closes the listener: the
    // connections its queue holds are reset, so that a client waiting on
    // one (connect's read of the server's end) ends at once with a failure
    // rather than at the run's deadline (DESIGN 1146)
    task<long> accept_all(net::listener l, long n) {
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await l.async_accept();
            if (!c) {
                (void)l.close();
                break;
            }
            (void)c->close();
            ++ok;
        }
        co_return ok;
    }

    // A minimal SOCKS5 server (RFC 1928): no authentication, CONNECT to an
    // IPv4 address; the target dialed, the reply sent, the client's close
    // awaited, both closed
    task<> socks5_one(net::connection c) {
        tracked_ptr<array<byte, 16>> block = make_tracked<array<byte, 16>>();
        auto b = [&](size_t i) { return uint8_t((*block)[i]); };
        if (!co_await c.async_read_full(slice<byte>(block, block->data(), 3))) {
            (void)c.close();
            co_return;
        }
        (void)co_await c.async_write(sgcl::string(std::string_view("\x05\x00", 2)));
        auto r = co_await c.async_read_full(slice<byte>(block, block->data(), 10));
        if (!r || *r != 10 || b(3) != 1) {
            (void)c.close();
            co_return;
        }
        net::endpoint to(ip_address::v4(b(4), b(5), b(6), b(7)), uint16_t((b(8) << 8) | b(9)));
        auto t = co_await tcp::async_connect(to);
        if (!t) {
            (void)c.close();
            co_return;
        }
        (void)co_await c.async_write(sgcl::string(std::string_view("\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00", 10)));
        (void)co_await c.async_read(slice<byte>(block, block->data(), 16));   // the client's close
        (void)c.close();
        (void)t->close();
    }

    task<> socks5_server(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            go(socks5_one(*c));
        }
    }

    task<long> socks5_all(sgcl::string proxy, sgcl::string target, long n) {
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::socks5::async_connect(proxy, target);
            if (!c) {
                break;
            }
            (void)c->close();
            ++ok;
        }
        co_return ok;
    }

    // A minimal HTTP forward proxy: a connection to the origin per client
    // connection, kept; each request head's absolute-form target cut to
    // origin-form and written there, the response read by its
    // Content-Length and written back (GETs without bodies)
    task<> proxy_one(net::connection c, net::endpoint origin) {
        auto up = co_await tcp::async_connect(origin);
        if (!up) {
            (void)c.close();
            co_return;
        }
        tracked_ptr<array<byte, 16384>> block = make_tracked<array<byte, 16384>>();
        slice<byte> buf(block, block->data(), block->size());
        std::string in, out;
        for (;;) {
            size_t e;
            while ((e = in.find("\r\n\r\n")) == std::string::npos) {
                auto n = co_await c.async_read(buf);
                if (!n || *n == 0) {
                    (void)c.close();
                    (void)up->close();
                    co_return;
                }
                in.append(reinterpret_cast<const char*>(block->data()), *n);
            }
            std::string head = in.substr(0, e + 4);
            in.erase(0, e + 4);
            size_t sp = head.find(' ');
            size_t scheme = head.find("://", sp);
            size_t path = head.find('/', scheme + 3);
            head.erase(sp + 1, path - sp - 1);
            if (!co_await up->async_write(sgcl::string(std::string_view(head)))) {
                break;
            }
            while ((e = out.find("\r\n\r\n")) == std::string::npos) {
                auto n = co_await up->async_read(buf);
                if (!n || *n == 0) {
                    (void)c.close();
                    (void)up->close();
                    co_return;
                }
                out.append(reinterpret_cast<const char*>(block->data()), *n);
            }
            size_t length = 0;
            size_t cl = out.find("Content-Length: ");
            if (cl != std::string::npos && cl < e) {
                length = std::strtoul(out.c_str() + cl + 16, nullptr, 10);
            }
            while (out.size() < e + 4 + length) {
                auto n = co_await up->async_read(buf);
                if (!n || *n == 0) {
                    (void)c.close();
                    (void)up->close();
                    co_return;
                }
                out.append(reinterpret_cast<const char*>(block->data()), *n);
            }
            if (!co_await c.async_write(sgcl::string(std::string_view(out.data(), e + 4 + length)))) {
                break;
            }
            out.erase(0, e + 4 + length);
        }
        (void)c.close();
        (void)up->close();
    }

    task<> proxy_server(net::listener l, net::endpoint origin) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            go(proxy_one(*c, origin));
        }
    }

    // A reader over a text, as Go's bytes.Reader: the text not copied
    struct TextReader : io::mixin::reader<TextReader> {
        using families = sgcl::families<io::family::reader>;   // a reader by declaration (DESIGN 734)

        sgcl::string text;
        size_t at = 0;

        explicit TextReader(const sgcl::string& t) noexcept
        : text(t) {
        }

        expected<size_t, io::error> read(span<byte> out) noexcept {
            size_t n = std::min(out.size(), text.size() - at);
            sgcl::detail::copy_bytes(out.data(), text.data() + at, n);
            at += n;
            return n;
        }

        task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            co_return read(out);
        }
    };

    // The multipart cases' file part: 1 MB of bytes from a generator
    std::string multipart_file() {
        std::string s(1 << 20, '\0');
        uint32_t x = 12345;
        for (auto& c : s) {
            x = x * 1103515245 + 12345;
            c = char(x >> 23);
        }
        return s;
    }

    // The same body both sides parse: 20 fields "fieldN" = "value N ..."
    // and the file, the boundary of Go's length
    std::string multipart_body(const std::string& boundary) {
        std::string b;
        for (int i = 0; i < 20; ++i) {
            b += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"field" + std::to_string(i) + "\"\r\n\r\nvalue " + std::to_string(i) +
                 " of the form, some text\r\n";
        }
        b += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"upload\"; filename=\"data.bin\"\r\nContent-Type: application/octet-stream\r\n\r\n";
        b += multipart_file();
        b += "\r\n--" + boundary + "--\r\n";
        return b;
    }

    // http_accept's client: n connections one after another, each a GET of
    // its own closed by the server (Connection: close); the body's bytes
    task<size_t> get_each_on_its_own(net::endpoint to, long n) {
        static constexpr std::string_view Request = "GET /hello HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
        tracked_ptr<array<byte, 512>> block = make_tracked<array<byte, 512>>();
        tracked_ptr<array<byte, Request.size()>> request = make_tracked<array<byte, Request.size()>>();
        std::memcpy(request->data(), Request.data(), Request.size());
        const slice<const byte> out(request, request->data(), request->size());
        size_t body = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await tcp::async_connect(to);
            if (!c) {
                break;
            }
            if (!co_await c->async_write(out)) {
                (void)c->close();
                break;
            }
            std::string got;
            for (;;) {
                auto r = co_await c->async_read(slice<byte>(block, block->data(), block->size()));
                if (!r || *r == 0) {
                    break;
                }
                got.append(reinterpret_cast<const char*>(block->data()), *r);
            }
            (void)c->close();
            const size_t at = got.find("\r\n\r\n");
            body += at == std::string::npos ? 0 : got.size() - at - 4;
        }
        co_return body;
    }

    // connect's client: each connection closed once the server has closed
    // its side (the read of the end of the stream), so that the side that
    // closes first, which keeps the connection in TIME_WAIT, is the server's
    // and the client's ephemeral port is free again at once: the case's runs
    // back to back no longer use up the ports (16384, a TIME_WAIT of 30 s),
    // after which every connect failed and the case reported ~1 us/op
    // (DESIGN 1146)
    task<long> connect_all(net::endpoint to, long n) {
        tracked_ptr<array<byte, 16>> block = make_tracked<array<byte, 16>>();
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await tcp::async_connect(to);
            if (!c) {
                break;
            }
            auto r = co_await c->async_read(slice<byte>(block, block->data(), block->size()));
            (void)c->close();
            if (!r || *r != 0) {
                break;   // the server sent bytes or the read failed: not the end it closes with
            }
            ++ok;
        }
        co_return ok;
    }
    // The TLS cases: the server writes one byte on each connection (the
    // ticket goes with it) and closes it; the client reads it and closes
    task<long> tls_serve(net::listener l, long n) {
        tracked_ptr<array<byte, 1>> block = make_tracked<array<byte, 1>>();
        slice<byte> buf(block, block->data(), block->size());
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await l.async_accept();
            if (!c) {
                break;
            }
            if (co_await c->async_write(buf)) {
                ++ok;
            }
            (void)c->close();
        }
        co_return ok;
    }

    task<long> tls_dial(sgcl::string address, net::tls::config cfg, long n) {
        tracked_ptr<array<byte, 1>> block = make_tracked<array<byte, 1>>();
        slice<byte> buf(block, block->data(), block->size());
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::tls::async_connect(address, cfg);
            if (!c) {
                std::fprintf(stderr, "%s\n", std::string(c.error().message().as_string_view()).c_str());
                break;
            }
            auto r = co_await c->async_read_full(buf);
            if (r && *r == 1) {
                ++ok;
            }
            (void)c->close();
        }
        co_return ok;
    }

    std::string slurp(const char* path) {
        std::FILE* f = std::fopen(path, "rb");
        std::string s;
        if (!f) {
            return s;
        }
        char b[4096];
        size_t n;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0) {
            s.append(b, n);
        }
        std::fclose(f);
        return s;
    }

    net::tls::identity identity_of(const char* name) {
        std::string dir = "tests/net/tls_testdata/";
        return net::tls::identity(sgcl::string(slurp((dir + name + ".pem").c_str())), sgcl::string(slurp((dir + name + ".key").c_str())).as_span());
    }

    // tls_identity_for's choice: the identity it is given, at once
    task<sgcl::expected<net::tls::identity, sgcl::io::error>> chosen(net::tls::identity id) {
        co_return id;
    }

    // The WebSocket cases' server: an echo, or a sink that counts the bytes
    // it receives and answers the last message with its count
    net::http::server ws_server(bool echo) {
        net::http::server s;
        s.route("/ws", [echo](net::http::request req, net::http::response_writer w) -> task<> {
            auto c = co_await net::http::websocket::async_accept(req, w);
            if (!c) {
                co_return;
            }
            uint64_t total = 0;
            for (;;) {
                auto m = co_await c->async_receive();
                if (!m) {
                    co_return;
                }
                if (echo) {
                    if (!co_await c->async_send(m->text())) {
                        co_return;
                    }
                    continue;
                }
                if (!m->binary) {   // the end: the count back
                    (void)co_await c->async_send(sgcl::string(std::to_string(total)));
                    continue;
                }
                total += m->data.size();
            }
        });
        return s;
    }

    // dns_lookup's answer to a query: its header and question echoed, five
    // MX records after them; its size, 0 for a query that does not read
    size_t dns_answer_of(const uint8_t* q, size_t size, uint8_t* a) {
        static const uint8_t record[] = {0xc0, 0x0c, 0, 15, 0, 1, 0, 0, 0x0e, 0x10, 0, 8, 0, 10, 3, 'm', 'x', '0', 0xc0, 0x0c};
        size_t end = 12;
        while (end < size && q[end] != 0) {
            end += size_t(q[end]) + 1;
        }
        end += 5;
        if (size < end) {
            return 0;
        }
        sgcl::detail::copy_bytes(a, q, end);
        a[2] = 0x81;
        a[3] = 0x80;
        a[6] = 0;
        a[7] = 5;
        a[8] = a[9] = a[10] = a[11] = 0;
        size_t n = end;
        for (int i = 0; i < 5; ++i) {
            sgcl::detail::copy_bytes(a + n, record, sizeof(record));
            a[n + 13] = uint8_t(10 * (i + 1));
            a[n + 17] = uint8_t('1' + i);
            n += sizeof(record);
        }
        return n;
    }

    // dot_lookup's server: each connection's queries read by their length,
    // answered one after another
    task<> dot_connection(net::connection c) {
        tracked_ptr<array<byte, 4096>> in = make_tracked<array<byte, 4096>>();
        tracked_ptr<array<byte, 4096>> out = make_tracked<array<byte, 4096>>();
        for (;;) {
            auto r = co_await c.async_read_full(slice<byte>(in, in->data(), 2));
            if (!r || *r != 2) {
                break;
            }
            size_t len = size_t((*in)[0]) << 8 | size_t((*in)[1]);
            r = co_await c.async_read_full(slice<byte>(in, in->data(), len));
            if (!r) {
                break;
            }
            auto* a = reinterpret_cast<uint8_t*>(out->data());
            size_t n = dns_answer_of(reinterpret_cast<const uint8_t*>(in->data()), len, a + 2);
            a[0] = uint8_t(n >> 8);
            a[1] = uint8_t(n);
            if (!co_await c.async_write(slice<const byte>(out, out->data(), n + 2))) {
                break;
            }
        }
        (void)c.close();
    }

    task<> dot_serve(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            go(dot_connection(*c));
        }
    }

    // The mDNS cases' response: a PTR of _bench._tcp.local., its SRV, TXT,
    // A and AAAA (the same records as the Go side's)
    std::vector<sgcl::net::detail::MdnsRecord> mdns_records() {
        namespace nd = sgcl::net::detail;
        auto name = [](const char* t) {
            nd::DnsName n;
            nd::dns_name_from_text(t, n);
            return n;
        };
        std::vector<nd::MdnsRecord> out(5);
        out[0].name = name("_bench._tcp.local.");
        out[0].type = nd::dns_type::ptr;
        out[0].ttl = 4500;
        nd::mdns_append_name(out[0].rdata, name("Bench Service._bench._tcp.local."));
        out[1].name = name("Bench Service._bench._tcp.local.");
        out[1].type = nd::dns_type::srv;
        out[1].unique = true;
        out[1].ttl = 120;
        nd::mdns_append_u16(out[1].rdata, 0);
        nd::mdns_append_u16(out[1].rdata, 0);
        nd::mdns_append_u16(out[1].rdata, 8080);
        nd::mdns_append_name(out[1].rdata, name("benchhost.local."));
        out[2].name = out[1].name;
        out[2].type = nd::dns_type::txt;
        out[2].unique = true;
        out[2].ttl = 4500;
        out[2].rdata = nd::mdns_txt_rdata({"path=/api", "version=1", "secure"});
        out[3].name = name("benchhost.local.");
        out[3].type = nd::dns_type::a;
        out[3].unique = true;
        out[3].ttl = 120;
        out[3].rdata = std::string("\xc0\xa8\x01\x0a", 4);
        out[4].name = out[3].name;
        out[4].type = nd::dns_type::aaaa;
        out[4].unique = true;
        out[4].ttl = 120;
        out[4].rdata = std::string("\xfe\x80\0\0\0\0\0\0\x02\x11\x22\xff\xfe\x33\x44\x55", 16);
        return out;
    }

    size_t mdns_write(const std::vector<sgcl::net::detail::MdnsRecord>& records, uint8_t* buf, size_t cap) {
        namespace nd = sgcl::net::detail;
        nd::MdnsWriter w(buf, cap, 0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative);
        w.record(0, records[0], records[0].ttl, false);
        for (size_t i = 1; i < records.size(); ++i) {
            w.record(2, records[i], records[i].ttl, true);
        }
        return w.finish();
    }

}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: net <pingpong|pingpongmany|pingpong_deadline|pingpong_thread|pingpong_thread_tasks|pingpong_threadmany|stream|duplex|connect|parse|format|format_endpoint|url|url_ctext|url_kept|url_scheme|url_userinfo|http_get|http_bearer|h2_get|h2_bearer|http_post|http_post_secret|h2_post|h2_post_secret|oauth2_token|h2_timeouts|h2_upload|h2_download|h2_swing|h2_swing_at_once|http_logged|h2_logged|query_get_ctext|query_get_kept|dns_ip_ctext|dns_ip_kept|http_parse|http_hello|http_accept|http_accept_share|serve_range|serve_ranges|serve_etag|serve_handler_range|serve_handler_etag|mw_none|mw_chain_filter|mw_chain_around|mw_csrf|auth_basic|auth_digest_int|oauth2_get|oidc_verify|compress_json|compress_stream|dns_parse|dns_https_parse|dns_lookup|dns_forward|socks5_connect|socks5_server|proxy_get|multipart_parse|multipart_write|udp_multicast|tls_handshake|tls_resume|tls_mtls|tls_identity_for|tls_ech|ws_echo|ws_throughput|sse_events|tls12_handshake|tls12_resume|cookie_jar|public_suffix|ocsp_verify|crl_1k|crl_100k|tls_staple|tls_nostaple|reverse_proxy_get|reverse_proxy_stream|acme_server|acme_order|acme_jws|acme_keyauth_ctext|acme_keyauth_kept|tls_stream|tls_stream_chacha|tls12_server_handshake|tls12_server_resume|tls12_stream|tls_duplex|dot_lookup|doh_lookup|mdns_parse|mdns_build|mdns_roundtrip> sgcl [n] [k]\n");
        return 2;
    }
    std::string what = argv[1];
    std::optional<bench::Deadline> deadline;   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808); the server waits for its clients
    if (what != "acme_server") {
        deadline.emplace(what);
    }
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    bool ok = true;
    std::string failure;   // what a case that failed its check says beside its FAILED line
    if (what == "pingpong") {
        n = n ? n : 50000;
        auto l = tcp::listen("127.0.0.1:0");
        auto server = spawn(serve(*l, 1));
        auto c = tcp::connect(l->local_endpoint());
        auto t0 = bench::Clock::now();
        long done = spawn(ping(*c, n)).wait();
        report("pingpong", bench::seconds_since(t0), double(n));
        server.wait();
        l->close();
        ok = done == n;
    } else if (what == "pingpongmany") {
        n = n ? n : 200000;
        const unsigned k = argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : 2 * std::max(1u, std::thread::hardware_concurrency());
        n -= n % k;
        auto l = tcp::listen("127.0.0.1:0");
        auto server = spawn(serve(*l, long(k)));
        sgcl::vector<sgcl::net::connection> clients;
        for (unsigned t = 0; t < k; ++t) {
            clients.push_back(*tcp::connect(l->local_endpoint()));
        }
        sgcl::vector<sgcl::async::task<long>> pings;
        auto t0 = bench::Clock::now();
        for (auto& c : clients) {
            pings.push_back(spawn(ping(c, n / long(k))));
        }
        long done = 0;
        for (auto& p : pings) {
            done += p.wait();
        }
        char extra[32];
        std::snprintf(extra, sizeof extra, " pairs=%u", k);
        report("pingpongmany", bench::seconds_since(t0), double(n), extra);
        server.wait();
        l->close();
        ok = done == n;
    } else if (what == "pingpong_deadline") {
        n = n ? n : 50000;
        auto l = tcp::listen("127.0.0.1:0");
        auto server = spawn(serve(*l, 1));
        auto c = tcp::connect(l->local_endpoint());
        auto t0 = bench::Clock::now();
        long done = spawn(ping_deadline(*c, n)).wait();
        report("pingpong_deadline", bench::seconds_since(t0), double(n));
        server.wait();
        l->close();
        ok = done == n;
    } else if (what == "pingpong_thread" || what == "pingpong_thread_tasks" || what == "pingpong_threadmany") {
        n = n ? n : 100000;
        const bool many = what == "pingpong_threadmany";
        const unsigned k = !many ? 1 : argc > 4 && std::atol(argv[4]) > 0 ? unsigned(std::atol(argv[4])) : 2 * std::max(1u, std::thread::hardware_concurrency());
        n -= n % k;
        ok = n > 0 && pingpong_on_threads(what.c_str(), n, k, what == "pingpong_thread_tasks");
    } else if (what == "stream") {
        size_t mb = n ? size_t(n) : 1024;
        size_t bytes = mb << 20;
        auto l = tcp::listen("127.0.0.1:0");
        auto receiver = spawn(sink(*l));
        auto c = tcp::connect(l->local_endpoint());
        auto t0 = bench::Clock::now();
        size_t sent = spawn(source(*c, bytes)).wait();
        size_t received = receiver.wait();
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " GB/s=%.2f", double(received) / wall / 1e9);
        report("stream", wall, double(received), extra);
        l->close();
        ok = sent >= bytes && received == sent;
    } else if (what == "duplex") {
        size_t mb = n ? size_t(n) : 64;
        size_t bytes = mb << 20;
        auto l = tcp::listen("127.0.0.1:0");
        auto server = spawn(duplex_serve(*l, bytes));
        auto c = tcp::connect(l->local_endpoint());
        auto t0 = bench::Clock::now();
        size_t client = spawn(duplex_end(*c, bytes)).wait();
        size_t served = server.wait();
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " GB/s=%.2f", double(client + served) / 2 / wall / 1e9);
        report("duplex", wall, double(client + served) / 2, extra);
        l->close();
        ok = client == 2 * bytes && served == 2 * bytes;
    } else if (what == "connect") {
        n = n ? n : 2000;
        auto l = tcp::listen("127.0.0.1:0");
        auto acceptor = spawn(accept_all(*l, n));
        auto t0 = bench::Clock::now();
        long made = spawn(connect_all(l->local_endpoint(), n)).wait();
        if (made < n) {
            l->close();   // a connect failed: the accepts end rather than wait for connections that will not come
        }
        long taken = acceptor.wait();
        report("connect", bench::seconds_since(t0), double(n));
        l->close();
        ok = made == n && taken == n;
        failure = " (" + std::to_string(made) + " of " + std::to_string(n) + " connections made, " + std::to_string(taken) + " accepted)";
    } else if (what == "parse" || what == "format" || what == "format_endpoint") {
        n = n ? n : 20000000;
        const size_t k = std::size(Addresses);
        sgcl::string texts[k];
        ip_address parsed[k];
        for (size_t i = 0; i < k; ++i) {
            texts[i] = Addresses[i];
            parsed[i] = *ip_address::parse(texts[i]);
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "parse") {
            for (long i = 0; i < n; ++i) {
                auto a = ip_address::parse(texts[size_t(i) % k]);
                check += a->is_v4();
            }
        } else if (what == "format") {
            for (long i = 0; i < n; ++i) {
                check += parsed[size_t(i) % k].to_string().size();
            }
        } else {
            endpoint ends[k];
            for (size_t i = 0; i < k; ++i) {
                ends[i] = endpoint(parsed[i], uint16_t(443 + 1000 * i));
            }
            t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                check += ends[size_t(i) % k].to_string().size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check > 0;
    } else if (what == "url") {
        n = n ? n : 2000000;
        const size_t k = std::size(Urls);
        sgcl::string texts[k];
        for (size_t i = 0; i < k; ++i) {
            texts[i] = Urls[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto u = url::parse(texts[size_t(i) % k]);
            check += u->path().size();
        }
        report("url", bench::seconds_since(t0), double(n));
        ok = check > 0;
    } else if (what == "url_scheme" || what == "url_userinfo") {
        // url::parse of URLs of schemes that are not special (the general
        // parser: amqp, nats, mqtt, ldap), without and with a userinfo
        // (DESIGN 1033: the parser's working copies of a userinfo zeroed;
        // a URL without one pays nothing for it)
        n = n ? n : 2000000;
        const bool userinfo = what == "url_userinfo";
        const size_t k = std::size(SchemeUrls);
        sgcl::string texts[k];
        for (size_t i = 0; i < k; ++i) {
            texts[i] = userinfo ? UserinfoUrls[i] : SchemeUrls[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto u = url::parse(texts[size_t(i) % k]);
            check += u->host().size() + u->password().size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check > 0 && (!userinfo || check > size_t(n) * 20);
    } else if (what == "url_ctext" || what == "url_kept") {
        // url::parse of a short absolute URL (DESIGN 971): from C text, which the parameter reads where it lies,
        // and from a kept string; the port read from the URL made, nothing allocated past the parse
        n = n ? n : 5000000;
        const size_t k = std::size(ShortUrls);
        sgcl::string texts[k];
        for (size_t i = 0; i < k; ++i) {
            texts[i] = ShortUrls[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "url_ctext") {
            for (long i = 0; i < n; ++i) {
                auto u = url::parse(ShortUrls[size_t(i) % k]);
                check += u->effective_port();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                auto u = url::parse(texts[size_t(i) % k]);
                check += u->effective_port();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n / 4) * (443 + 80 + 443 + 80) + (n % 4 > 0 ? 443 : 0) + (n % 4 > 1 ? 80 : 0) + (n % 4 > 2 ? 443 : 0);
    } else if (what == "query_get_ctext" || what == "query_get_kept") {
        // query_params::get of four names (three there, one not) in a query of four pairs: the name from C text
        // and from a kept string (DESIGN 971)
        n = n ? n : 10000000;
        const query_params q("a=1&b=2&name=alice&lang=en");
        const size_t k = std::size(QueryNames);
        sgcl::string names[k];
        for (size_t i = 0; i < k; ++i) {
            names[i] = QueryNames[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "query_get_ctext") {
            for (long i = 0; i < n; ++i) {
                check += q.get(QueryNames[size_t(i) % k]).size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += q.get(names[size_t(i) % k]).size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n / 4) * 8 + (n % 4 > 0 ? 5 : 0) + (n % 4 > 1 ? 2 : 0) + (n % 4 > 2 ? 1 : 0);
    } else if (what == "dns_ip_ctext" || what == "dns_ip_kept") {
        // dns::lookup, the thread's form, of a host that is an address: answered without the system's resolver,
        // so what is measured is the entry and its text parameter, C text against a kept string (DESIGN 971)
        n = n ? n : 5000000;
        const char* const host = "127.0.0.1";
        const sgcl::string kept(host);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "dns_ip_ctext") {
            for (long i = 0; i < n; ++i) {
                check += dns::lookup(host)->size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += dns::lookup(kept)->size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n);
    } else if (what == "http_parse") {
        n = n ? n : 2000000;
        const std::string text = "GET /api/v1/users/12345?fields=name,email HTTP/1.1\r\nHost: api.example.com\r\nUser-Agent: bench/1.0\r\n"
                                 "Accept: application/json\r\nAccept-Encoding: gzip, deflate\r\nAccept-Language: en-US,en;q=0.9\r\n"
                                 "Connection: keep-alive\r\nCookie: session=abc123; theme=dark\r\nReferer: https://example.com/page\r\n"
                                 "Cache-Control: no-cache\r\nX-Request-Id: 7f3c9a2e-1b4d-4e6f-8a9b-0c1d2e3f4a5b\r\n"
                                 "Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.e30.x\r\nX-Forwarded-For: 203.0.113.7\r\n\r\n";
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::string head(text);
            net::http::detail::RequestLine line;
            net::http::headers h;
            net::http::detail::BodyFraming framing;
            check += net::http::detail::check_request_head(head, line, h, framing) == 0 ? h.size() : 0;
        }
        report("http_parse", bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 12;
    } else if (what == "http_accept" || what == "http_accept_share") {
        n = n ? n : 2000;   // inside the ephemeral ports a TIME_WAIT leaves, as connect
        net::http::server server;
        if (what == "http_accept_share") {
            server.max_connections_per_address = 100;   // one connection at a time: never reached
        }
        server.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello, world\n"); });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412: the connections' blocks counted)
        auto t0 = bench::Clock::now();
        size_t check = spawn(get_each_on_its_own(l->local_endpoint(), n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        gc.print(what.c_str(), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
        failure = " (" + std::to_string(check / 13) + " of " + std::to_string(n) + " bodies received)";
    } else if (what == "http_hello") {
        n = n ? n : 50000;
        net::http::server server;
        server.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello, world\n"); });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/hello");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run()).wait();
        report("http_hello", bench::seconds_since(t0), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "http_get" || what == "http_bearer" || what == "h2_get" || what == "h2_bearer" || what == "h2_timeouts" || what == "http_logged" ||
               what == "h2_logged") {
        // a GET and its response over one kept connection, HTTP/1.1 or HTTP/2
        // by prior knowledge (h2c), without and with an Authorization: Bearer
        // set as the request's secret (DESIGN 1033: the head or the HEADERS
        // block that carries it built at its size and zeroed once written;
        // a request without one pays nothing for it); h2_timeouts: h2_get on
        // a server with read_timeout and write_timeout of 30 s, each stream's
        // deadlines set from its head (DESIGN 1091); http_logged, h2_logged:
        // http_get and h2_get with the server's access log and a request_log
        // around the route, both into a logger whose handler drops the record
        // (the end of an exchange's logs and hooks, DESIGN 1244)
        n = n ? n : 50000;
        const bool h2 = what == "h2_get" || what == "h2_bearer" || what == "h2_timeouts" || what == "h2_logged";
        const bool bearer = what == "http_bearer" || what == "h2_bearer";
        net::http::server server;
        server.h2c = h2;
        if (what == "h2_timeouts") {
            server.read_timeout = 30 * second;
            server.write_timeout = 30 * second;
        }
        if (what == "http_logged" || what == "h2_logged") {
            const slog::logger dropped(slog::handler([](const slog::record&) {}));
            server.access_log(dropped);
            server.use(net::http::request_log(dropped));
        }
        server.route("GET /hello", [](net::http::request r, net::http::response_writer w) {
            w.write(r.header("Authorization").empty() ? "hello, world\n" : "hello, token\n");
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        client.h2c = h2;
        const crypto::secret_text token("eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiJiZW5jaCJ9.c2lnbmF0dXJlLWJ5dGVzLTAxMjM0NTY3ODk");
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/hello");
        size_t check = 0;
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412)
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                net::http::request r("GET", url);
                if (bearer) {
                    r.set_bearer_token(token);
                }
                auto res = co_await client.async_send(r);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        gc.print(what.c_str(), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "http_post" || what == "http_post_secret" || what == "h2_post" || what == "h2_post_secret") {
        // a token endpoint's exchange over one kept connection, HTTP/1.1 or
        // HTTP/2 by prior knowledge (h2c): a form of 166 bytes POSTed, read
        // whole by the handler, and a JSON answer of 143 bytes read whole by
        // the client; http_post, h2_post as plain text (set_body, text());
        // http_post_secret, h2_post_secret as secrets (set_secret_body,
        // set_secret_response, secret_text(); DESIGN 1608: the body's head
        // and body in wiping storage, the answer zeroed where it leaves a
        // buffer). A library without the secret forms (side A of an A/B)
        // runs the plain ones in their place, the road oauth2 took before
        n = n ? n : 50000;
        const bool h2 = what == "h2_post" || what == "h2_post_secret";
        const bool secret = what == "http_post_secret" || what == "h2_post_secret";
        static constexpr std::string_view Form = "grant_type=refresh_token&refresh_token=rt-0123456789abcdef0123456789abcdef0123456789abcdef0123456789ab"
                                                 "&client_id=bench&client_secret=cs-0123456789abcdef0123456789abcd";
        static constexpr std::string_view Answer = R"({"access_token":"at-0123456789abcdef0123456789abcdef0123456789abcdef0123456789ab",)"
                                                   R"("token_type":"Bearer","expires_in":3600,"scope":"read write"})";
        net::http::server server;
        server.h2c = h2;
        server.route("POST /token", [](net::http::request r, net::http::response_writer w) -> task<> {
            auto body = co_await r.async_text();
            w.set_header("Content-Type", "application/json");
            w.write(body && body->size() == Form.size() ? sgcl::string(Answer) : sgcl::string("{}"));
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        client.h2c = h2;
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/token");
        size_t check = 0;
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                net::http::request r("POST", url);
                r.set_header("Content-Type", "application/x-www-form-urlencoded");
                if (secret) {
                    post_secret_body(r, Form);
                } else {
                    r.set_body(sgcl::string(Form));
                }
                auto res = co_await client.async_send(r);
                if (res) {
                    check += secret ? co_await secret_answer_size(*res) : (co_await res->async_text())->size();
                }
                if (secret) {
                    forget_secret_body(r);
                }
            }
        };
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        gc.print(what.c_str(), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * Answer.size();
    } else if (what == "oauth2_token") {
        // a token request of the client credentials grant (RFC 6749 §4.4)
        // to a token endpoint on the loopback, client_secret_post, its
        // answer of 158 bytes read into a token: oauth2's whole road, per
        // token (DESIGN 1608: the form a secret body, the answer read as a
        // secret and its token cut out of it before the rest is parsed).
        // Go: the same POST of a form with net/http and the answer through
        // encoding/json into a struct, the standard library alone
        n = n ? n : 50000;
        static constexpr std::string_view Answer = R"({"access_token":"at-0123456789abcdef0123456789abcdef0123456789abcdef0123456789ab",)"
                                                   R"("token_type":"Bearer","expires_in":3600,"scope":"read write"})";
        net::http::server server;
        server.route("POST /token", [](net::http::request r, net::http::response_writer w) -> task<> {
            auto body = co_await r.async_text();
            w.set_header("Content-Type", "application/json");
            w.write(body && !body->empty() ? sgcl::string(Answer) : sgcl::string("{}"));
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::oauth2::config cfg;
        cfg.client_id = "bench";
        cfg.client_secret = "cs-0123456789abcdef0123456789abcd";
        cfg.auth = net::oauth2::client_auth::post;
        cfg.endpoints.token = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/token");
        size_t check = 0;
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto t = co_await cfg.async_client_credentials();
                if (t) {
                    check += t->access_token.size();
                }
            }
        };
        spawn(run()).wait();
        report("oauth2_token", bench::seconds_since(t0), double(n));
        gc.print("oauth2_token", double(n));
        cfg.http.close();
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 63;
    } else if (what == "http_dial" || what == "http_dial_fn") {
        // a GET whose answer closes its connection (Connection: close), so
        // that the client dials for every request: the cost of a new
        // connection, the pool's stop token and the hold of the dialed
        // connection included (DESIGN 1351); http_dial_fn through a dial
        // function of the program, each dial under a stop source of its own
        n = n ? n : 2000;
        net::http::server server;
        server.route("GET /hello", [](net::http::request, net::http::response_writer w) {
            w.set_header("Connection", "close");
            w.write("hello, world\n");
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        const sgcl::string at = sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port()));
        if (what == "http_dial_fn") {
            client.dial = [at](const net::url&, async::stop_token stop) {
                return tcp::async_connect(at, stop);
            };
        }
        auto url = sgcl::string("http://" + std::string(at.as_string_view()) + "/hello");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "h2_upload" || what == "h2_download") {
        // a body past the read buffer's 8 KB over HTTP/2 by prior knowledge
        // (h2c), one kept connection: h2_upload a POST of k bytes (32 KB by
        // default) the handler reads whole, its answer the count it read;
        // h2_download a GET of a body of k bytes the client reads whole. Its
        // frames of 16 KB grow the connection's read buffer past its block,
        // the server's for an upload, the client's for a download (DESIGN
        // 1388). SGCL_BENCH_GC=1 adds the collector's line over the loop
        n = n ? n : 8000;
        const size_t k = argc > 4 && std::atol(argv[4]) > 0 ? size_t(std::atol(argv[4])) : 32768;
        const bool up = what == "h2_upload";
        std::string bytes(k, '\0');
        for (size_t i = 0; i < k; ++i) {
            bytes[i] = char('a' + i % 26);
        }
        const sgcl::string blob(bytes);
        const sgcl::string count(std::to_string(k));
        net::http::server server;
        server.h2c = true;
        server.route("POST /up", [](net::http::request r, net::http::response_writer w) -> task<> {
            auto got = co_await r.async_bytes();
            w.write(got ? std::to_string(got->size()) : std::string("failed"));
        });
        server.route("GET /down", [blob](net::http::request, net::http::response_writer w) {
            w.write(blob.as_string_view());
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        client.h2c = true;
        const std::string base = "http://127.0.0.1:" + std::to_string(l->local_endpoint().port());
        auto url = sgcl::string(base + (up ? "/up" : "/down"));
        size_t check = 0;
        auto once = [&]() -> task<> {
            net::http::request r(up ? "POST" : "GET", url);
            if (up) {
                r.set_body(blob);
            }
            auto res = co_await client.async_send(r);
            if (res) {
                auto text = co_await res->async_text();
                if (text && (up ? *text == count : text->size() == k)) {
                    ++check;
                }
            }
        };
        auto loop = [&](long times) -> task<> {
            for (long i = 0; i < times; ++i) {
                co_await once();
            }
        };
        spawn(loop(20)).wait();   // warm-up: the connection made, the paths warm
        check = 0;
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        spawn(loop(n)).wait();
        const std::string extra = " bytes=" + std::to_string(k);
        report(what.c_str(), bench::seconds_since(t0), double(n), extra.c_str());
        gc.print(what.c_str(), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n);
    } else if (what == "h2_swing" || what == "h2_swing_at_once") {
        // h2_upload over c live connections at once, each its own client's
        // one connection, the uploads taken in turn: a buffer grows and
        // comes back on one connection while the others hold their blocks
        // h2_swing_at_once: the same uploads in rounds of c at once, one on
        // each connection, the round awaited whole: every connection's
        // buffer grows in the round and comes back after it, so the level
        // summed over the holders swings by c blocks a round (DESIGN 1412,
        // the review's F2)
        const bool at_once = what == "h2_swing_at_once";
        const long c = argc > 4 && std::atol(argv[4]) > 0 ? std::atol(argv[4]) : 500;
        n = n ? n : (at_once ? 16 * c : 8000);
        const size_t k = 32768;
        std::string bytes(k, '\0');
        for (size_t i = 0; i < k; ++i) {
            bytes[i] = char('a' + i % 26);
        }
        const sgcl::string blob(bytes);
        const sgcl::string count(std::to_string(k));
        net::http::server server;
        server.h2c = true;
        server.route("POST /up", [](net::http::request r, net::http::response_writer w) -> task<> {
            auto got = co_await r.async_bytes();
            w.write(got ? std::to_string(got->size()) : std::string("failed"));
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/up");
        sgcl::vector<net::http::client> clients;
        for (long i = 0; i < c; ++i) {
            net::http::client one;
            one.h2c = true;
            clients.push_back(one);
        }
        size_t check = 0;
        auto loop = [&](long times) -> task<> {
            for (long i = 0; i < times; ++i) {
                net::http::request r("POST", url);
                r.set_body(blob);
                auto res = co_await clients[size_t(i % c)].async_send(r);
                if (res) {
                    auto text = co_await res->async_text();
                    if (text && *text == count) {
                        ++check;
                    }
                }
            }
        };
        spawn(loop(c)).wait();   // warm-up: every connection made and used once
        check = 0;
        tracked_ptr<std::atomic<size_t>> at_once_ok = make_tracked<std::atomic<size_t>>(0);
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        if (at_once) {
            for (long done = 0; done < n;) {
                sgcl::vector<task<>> round;
                for (long j = 0; j < c && done < n; ++j, ++done) {
                    round.push_back(spawn(swing_upload(clients[size_t(j)], url, blob, count, at_once_ok)));
                }
                for (auto& t : round) {
                    t.wait();
                }
            }
            check = at_once_ok->load();
        } else {
            spawn(loop(n)).wait();
        }
        const std::string extra = " connections=" + std::to_string(c);
        report(what.c_str(), bench::seconds_since(t0), double(n), extra.c_str());
        gc.print(what.c_str(), double(n));
        for (auto& one : clients) {
            one.close_idle_connections();
        }
        server.close();
        (void)serving.wait();
        ok = check == size_t(n);
    } else if (what == "oauth2_get") {
        n = n ? n : 50000;
        net::http::server server;
        server.route("GET /hello", [](net::http::request r, net::http::response_writer w) {
            if (r.header("Authorization") != "Bearer at-1") {
                w.set_status(401);
                return;
            }
            w.write("hello, world\n");
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::oauth2::config cfg;
        cfg.endpoints.token = "http://127.0.0.1:1/token";   // never asked: the token does not expire
        net::oauth2::token t;
        t.access_token = "at-1";
        net::http::client client = cfg.source(t).client();
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/hello");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run()).wait();
        report("oauth2_get", bench::seconds_since(t0), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "oidc_verify") {
        n = n ? n : 20000;
        auto key = sgcl::crypto::jose::jwk::generate(sgcl::crypto::jose::algorithm::es256, {.kid = "k1"});
        auto jwks = sgcl::crypto::jose::jwk_set{key.public_key()}.to_json();
        net::http::server server;
        auto l = tcp::listen("127.0.0.1:0");
        const auto issuer = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()));
        server.route("GET /.well-known/openid-configuration", [issuer](net::http::request, net::http::response_writer w) {
            w.write(sgcl::string::concat(R"({"issuer":")", issuer, R"(","jwks_uri":")", issuer, R"(/keys"})"));
        });
        server.route("GET /keys", [jwks](net::http::request, net::http::response_writer w) { w.write(jwks); });
        auto serving = spawn(server.async_serve(*l));
        auto provider = net::oidc::provider::discover(issuer);
        auto claims = encoding::json::object({{"iss", issuer}, {"sub", "ann"}, {"aud", "web"}, {"nonce", "n-1"},
                                              {"exp", time::now().unix_seconds() + 3600}, {"iat", time::now().unix_seconds()}});
        auto token = sgcl::crypto::jose::jwt::sign(claims, key);
        size_t check = 0;
        (void)provider->verify(token, {.client_id = "web", .nonce = "n-1"});   // the keys fetched
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto id = co_await provider->async_verify(token, {.client_id = "web", .nonce = "n-1"});
                check += id && id->subject == "ann";
            }
        };
        spawn(run()).wait();
        report("oidc_verify", bench::seconds_since(t0), double(n));
        server.close();
        (void)serving.wait();
        ok = check == size_t(n);
    } else if (what == "mw_none" || what == "mw_chain_filter" || what == "mw_chain_around" || what == "mw_csrf") {
        // the middleware chain alone, no network: a GET (mw_csrf: a POST of the same origin)
        // of a handler writing "hello" through the server's use() chain, composed once,
        // into a response_recorder; none, ten filters of the program's ((request,
        // response_writer) -> bool), ten arounds (a task awaiting next), or csrf's origin
        // check (Go: ten func(http.Handler) http.Handler; http.CrossOriginProtection)
        n = n ? n : 1000000;
        net::http::server srv;
        if (what == "mw_chain_filter") {
            for (int k = 0; k < 10; ++k) {
                srv.use([](net::http::request&, net::http::response_writer&) { return true; });
            }
        } else if (what == "mw_chain_around") {
            for (int k = 0; k < 10; ++k) {
                srv.use([](net::http::request r, net::http::response_writer w, const net::http::handler& next) -> task<> { co_await next(r, w); });
            }
        } else if (what == "mw_csrf") {
            srv.use(net::http::csrf());
        }
        srv.route("/hello", [](net::http::request, net::http::response_writer w) { w.write("hello"); });
        auto& impl = net::http::detail::ServerAccess::impl(srv);
        auto chain = net::http::detail::compose_chain(impl);
        const bool post = what == "mw_csrf";
        size_t check = 0;
        const sgcl::string dispatch_host("example.com"), dispatch_path("/hello");   // the router's host and path, owned slices of them (DESIGN 1002)
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto req = net::http::test_request(post ? "POST" : "GET", "/hello");
                if (post) {
                    req.set_header("Sec-Fetch-Site", "same-origin");
                }
                net::http::response_recorder rec;
                auto w = rec.writer();
                auto& ri = net::http::detail::RequestAccess::impl(req);
                ri->dispatch_host = dispatch_host.as_slice();
                ri->dispatch_path = dispatch_path.as_slice();
                if (auto t = chain ? chain(req, w) : net::http::detail::dispatch(*impl, ri, req, w, ri->method.as_string_view(), "example.com", "/hello")) {
                    co_await *t;
                }
                check += rec.status() == 200;
            }
        };
        auto t0 = bench::Clock::now();
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n);
    } else if (what == "compress_json" || what == "compress_stream") {
        // the compression middleware alone, no network: a JSON body of 64 KB (compress_json)
        // or 16 flushes of 4 KB (compress_stream) gzipped at the standard level into a
        // response_recorder (Go: the same handler writing through compress/gzip.NewWriter,
        // its default level, the same flushes, through httptest)
        n = n ? n : 3000;
        std::string body = "[";
        for (size_t i = 0; body.size() < 65536; ++i) {
            body += "{\"id\":" + std::to_string(i) + ",\"name\":\"item " + std::to_string(i) + "\",\"ok\":true},";
        }
        body.resize(65536);
        const sgcl::string json(body);
        net::http::server srv;
        srv.use(net::http::compression());
        if (what == "compress_json") {
            srv.route("/data", [json](net::http::request, net::http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(json);
            });
        } else {
            srv.route("/data", [json](net::http::request, net::http::response_writer w) -> task<> {
                w.set_header("Content-Type", "application/json");
                for (int k = 0; k < 16; ++k) {
                    w.write(json.as_string_view().substr(size_t(k) * 4096, 4096));
                    (void)co_await w.async_flush();
                }
            });
        }
        auto& impl = net::http::detail::ServerAccess::impl(srv);
        auto chain = net::http::detail::compose_chain(impl);
        size_t check = 0, out = 0;
        const sgcl::string dispatch_host("example.com"), dispatch_path("/data");   // the router's host and path, owned slices of them (DESIGN 1002)
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto req = net::http::test_request("GET", "/data");
                req.set_header("Accept-Encoding", "gzip");
                net::http::response_recorder rec;
                auto w = rec.writer();
                auto& ri = net::http::detail::RequestAccess::impl(req);
                ri->dispatch_host = dispatch_host.as_slice();
                ri->dispatch_path = dispatch_path.as_slice();
                if (auto t = chain(req, w)) {
                    co_await *t;
                }
                auto& wi = *net::http::detail::WriterAccess::impl(w);
                wi.finishing = true;
                wi.head_coming();
                out += rec.body().size();
                check += rec.header("Content-Encoding") == "gzip";
            }
        };
        auto t0 = bench::Clock::now();
        spawn(run()).wait();
        char extra[64];
        std::snprintf(extra, sizeof(extra), " bytes=%zu", out / size_t(n));
        report(what.c_str(), bench::seconds_since(t0), double(n), extra);
        ok = check == size_t(n);
    } else if (what == "auth_basic") {
        // the handler alone, no network: a GET with Authorization: Basic let in by basic_auth
        // (its verify comparing the user and the password) into a response_recorder (Go:
        // r.BasicAuth and the same comparison before the handler, through httptest)
        n = n ? n : 1000000;
        net::http::server srv;
        srv.use(net::http::basic_auth("bench", [](const sgcl::string& u, string_view p) { return u == "ann" && p == "s3cret"; }));
        srv.route("/hello", [](net::http::request, net::http::response_writer w) { w.write("hello"); });
        auto& impl = net::http::detail::ServerAccess::impl(srv);
        auto chain = net::http::detail::compose_chain(impl);
        size_t check = 0;
        const sgcl::string dispatch_host("example.com"), dispatch_path("/hello");   // the router's host and path, owned slices of them (DESIGN 1002)
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto req = net::http::test_request("GET", "/hello");
                req.set_header("Authorization", "Basic YW5uOnMzY3JldA==");
                net::http::response_recorder rec;
                auto w = rec.writer();
                auto& ri = net::http::detail::RequestAccess::impl(req);
                ri->dispatch_host = dispatch_host.as_slice();
                ri->dispatch_path = dispatch_path.as_slice();
                if (auto t = chain(req, w)) {
                    co_await *t;
                }
                check += rec.status() == 200;
            }
        };
        auto t0 = bench::Clock::now();
        spawn(run()).wait();
        report("auth_basic", bench::seconds_since(t0), double(n));
        ok = check == size_t(n);
    } else if (what == "auth_digest_int") {
        n = n ? n : 100000;
        namespace hd = net::http::detail;
        net::http::server srv;
        net::http::digest_auth::options o;
        o.algorithms = {net::http::digest_auth::algorithm::sha256};
        o.auth_int = true;
        srv.use(net::http::digest_auth("bench", [](const sgcl::string& u) -> optional<crypto::secret_text> {
            return u == "ann" ? optional<crypto::secret_text>(crypto::secret_text("s3cret")) : nullopt;
        }, o));
        srv.route("/hello", [](net::http::request, net::http::response_writer w) { w.write("hello"); });
        // the nonce and the opaque of a 401
        net::http::response_recorder first;
        first.serve(srv, net::http::test_request("POST", "/hello", sgcl::string()));
        auto ch = hd::parse_challenges(first.header("WWW-Authenticate").as_string_view());
        if (ch.size() != 1 || !ch[0].param("nonce") || !ch[0].param("opaque")) {
            std::fprintf(stderr, "auth_digest_int: no challenge\n");
            return 1;
        }
        const std::string nonce = *ch[0].param("nonce"), opaque = *ch[0].param("opaque");
        const std::string body(64, 'b');
        const std::string body_hash = hd::digest_hex(hd::DigestHash::sha256, body);
        // every request's Authorization made before the loop: a count a request (a replay is refused)
        sgcl::vector<sgcl::string> fields;
        fields.reserve(size_t(n) + 1000);
        for (long i = 0; i < n + 1000; ++i) {
            char nc[16];
            std::snprintf(nc, sizeof nc, "%08lx", i + 1);
            hd::DigestInput in;
            in.algorithm = hd::DigestAlgorithm{hd::DigestHash::sha256, false};
            in.user = "ann";
            in.realm = "bench";
            in.password = "s3cret";
            in.method = "POST";
            in.uri = "/hello";
            in.nonce = nonce;
            in.cnonce = "c0";
            in.nc = nc;
            in.qop = "auth-int";
            in.body_hash = body_hash;
            fields.push_back(sgcl::string("Digest username=\"ann\", realm=\"bench\", nonce=\"" + nonce + "\", uri=\"/hello\", algorithm=SHA-256, qop=auth-int, nc=" +
                                          nc + ", cnonce=\"c0\", opaque=\"" + opaque + "\", response=\"" + hd::digest_response(in) + "\""));
        }
        const sgcl::string payload(body);
        size_t check = 0;
        auto loop = [&](long from, long count) {
            for (long i = from; i < from + count; ++i) {
                auto req = net::http::test_request("POST", "/hello", payload);
                req.set_header("Authorization", fields[size_t(i)]);
                net::http::response_recorder rec;
                rec.serve(srv, req);
                check += rec.status() == 200;
            }
        };
        loop(0, 1000);   // warmed up first
        check = 0;
        auto t0 = bench::Clock::now();
        loop(1000, n);
        report("auth_digest_int", bench::seconds_since(t0), double(n));
        ok = check == size_t(n);
    } else if (what == "serve_handler_range" || what == "serve_handler_etag") {
        // the handler alone, no network: http::file_server answering test_request into a
        // response_recorder, a range of 1000 bytes of a file of 1 MB or its 304 (Go:
        // httptest's NewRequest and NewRecorder around http.ServeContent with the same tag)
        n = n ? n : 200000;
        const char* tmp = std::getenv("TMPDIR");
        std::string dir = std::string(tmp ? tmp : "/tmp") + "/sgcl_bench_serveh_" + std::to_string(::getpid());
        (void)io::mkdir_all(sgcl::string(dir));
        {
            std::string data(1 << 20, '\0');
            for (size_t i = 0; i < data.size(); ++i) {
                data[i] = char('a' + i % 26);
            }
            (void)io::write_file(sgcl::string(dir + "/f.bin"), sgcl::string(data));
        }
        net::http::file_server files{sgcl::string(dir)};
        net::http::response_recorder first;
        files(net::http::test_request("GET", "/f.bin"), first.writer());
        const sgcl::string tag = first.header("ETag");
        const bool etag = what == "serve_handler_etag";
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto req = net::http::test_request("GET", "/f.bin");
            if (etag) {
                req.set_header("If-None-Match", tag);
            } else {
                req.set_header("Range", "bytes=1000-1999");
            }
            net::http::response_recorder rec;
            files(req, rec.writer());
            check += rec.status() == (etag ? 304 : 206);
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)io::remove_all(sgcl::string(dir));
        ok = check == size_t(n);
    } else if (what == "serve_range" || what == "serve_ranges" || what == "serve_etag") {
        // a file of 1 MB in $TMPDIR served by http::file_server (a weak ETag of its size
        // and time): a range of 1000 bytes (206), two ranges of 100 (multipart/byteranges),
        // or a conditional GET whose If-None-Match is the file's tag (304); one kept connection
        n = n ? n : 50000;
        const char* tmp = std::getenv("TMPDIR");
        std::string dir = std::string(tmp ? tmp : "/tmp") + "/sgcl_bench_serve_" + std::to_string(::getpid());
        std::string file = dir + "/f.bin";
        (void)io::mkdir_all(sgcl::string(dir));
        {
            std::string data(1 << 20, '\0');
            for (size_t i = 0; i < data.size(); ++i) {
                data[i] = char('a' + i % 26);
            }
            (void)io::write_file(sgcl::string(file), sgcl::string(data));
        }
        net::http::server server;
        server.route("GET /{path...}", net::http::file_server(sgcl::string(dir)));
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/f.bin");
        sgcl::string tag;
        if (auto first = client.get(url)) {
            tag = first->header("ETag");
            (void)first->text();
        }
        const int expect = what == "serve_etag" ? 304 : 206;
        const size_t expect_min = what == "serve_range" ? 1000 : what == "serve_ranges" ? 200 : 0;
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                net::http::request req("GET", url);
                if (what == "serve_range") {
                    req.set_header("Range", "bytes=1000-1999");
                } else if (what == "serve_ranges") {
                    req.set_header("Range", "bytes=0-99,5000-5099");
                } else {
                    req.set_header("If-None-Match", tag);
                }
                auto res = co_await client.async_send(req);
                if (res && res->status() == expect) {
                    auto body = co_await res->async_text();
                    check += body && body->size() >= expect_min;
                }
            }
        };
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        server.close();
        (void)serving.wait();
        (void)io::remove_all(sgcl::string(dir));
        ok = check == size_t(n);
    } else if (what == "dns_parse") {
        n = n ? n : 5000000;
        namespace nd = sgcl::net::detail;
        std::string messages[3];
        nd::DnsName names[3];
        const uint16_t types[3] = {nd::dns_type::mx, nd::dns_type::txt, nd::dns_type::srv};
        for (size_t i = 0; i < 3; ++i) {
            messages[i] = unhex(DnsResponses[i]);
        }
        nd::dns_name_from_text("example.com.", names[0]);
        nd::dns_name_from_text("example.com.", names[1]);
        nd::dns_name_from_text("_xmpp-server._tcp.example.com.", names[2]);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            size_t k = size_t(i) % 3;
            nd::DnsAnswer a;
            nd::dns_read_answer(reinterpret_cast<const uint8_t*>(messages[k].data()), messages[k].size(), 0x1234, names[k], types[k], false, a);
            check += a.records.size();
        }
        report("dns_parse", bench::seconds_since(t0), double(n));
        ok = check == size_t(n / 3) * 11 + (n % 3 > 0 ? 5 : 0) + (n % 3 > 1 ? 3 : 0);
    } else if (what == "dns_https_parse") {
        n = n ? n : 2000000;
        namespace nd = sgcl::net::detail;
        std::string message = unhex(DnsHttpsResponse);
        nd::DnsName name;
        nd::dns_name_from_text("crypto.cloudflare.com.", name);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            nd::DnsAnswer a;
            nd::dns_read_answer(reinterpret_cast<const uint8_t*>(message.data()), message.size(), 0x1234, name, nd::dns_type::https, false, a);
            for (auto& r : a.records) {
                net::dns::svcb s = nd::DnsAccess::svcb_of(r, a.end);
                check += s.alpn.size() + s.ipv4_hints.size() + s.ipv6_hints.size() + s.ech.size() + (s.port != 0);
            }
        }
        report("dns_https_parse", bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * (2 + 2 + 2 + 71 + 1 + 1);
    } else if (what == "dns_lookup") {
        n = n ? n : 20000;
        auto s = net::udp::bind("127.0.0.1:0");
        auto serving = spawn(dns_serve(*s));
        net::dns::options o;
        o.servers = {sgcl::string("127.0.0.1:" + std::to_string(s->local_endpoint().port()))};
        o.timeout = std::chrono::seconds(1);
        o.attempts = 1;
        size_t check = 0;
        auto run = [&](long count) -> task<> {
            for (long i = 0; i < count; ++i) {
                auto r = co_await net::dns::async_lookup_mx("example.test.", o);
                if (r) {
                    check += r->size();
                }
            }
        };
        spawn(run(100)).wait();   // warm: /etc/resolv.conf read, the socket paths taken once (Go's side warms the same)
        check = 0;
        auto t0 = bench::Clock::now();
        spawn(run(n)).wait();
        report("dns_lookup", bench::seconds_since(t0), double(n));
        (void)s->close();
        serving.wait();
        ok = check == size_t(n) * 5;
    } else if (what == "dns_forward") {
        n = n ? n : 20000;
        auto up = net::udp::bind("127.0.0.1:0");
        auto upstream = spawn(dns_serve(*up));
        net::dns::name_server ns;
        ns.forward = net::dns::options{.servers = {sgcl::string("127.0.0.1:" + std::to_string(up->local_endpoint().port()))}, .timeout = std::chrono::seconds(1), .attempts = 1};
        ns.cache_size = 0;   // every question asks the upstream: the recursion path each time
        auto face = net::udp::bind("127.0.0.1:0");
        auto serving = spawn(ns.async_serve(*face));
        net::dns::options o;
        o.servers = {sgcl::string("127.0.0.1:" + std::to_string(face->local_endpoint().port()))};
        o.timeout = std::chrono::seconds(1);
        o.attempts = 1;
        size_t check = 0;
        auto run = [&](long count) -> task<> {
            for (long i = 0; i < count; ++i) {
                auto r = co_await net::dns::async_lookup_mx("mail.example.com.", o);   // not under test., a local zone the server answers itself
                if (r) {
                    check += r->size();
                }
            }
        };
        spawn(run(200)).wait();   // warm: the server's faces and its upstream's socket taken once
        check = 0;
        auto t0 = bench::Clock::now();
        spawn(run(n)).wait();
        report("dns_forward", bench::seconds_since(t0), double(n));
        ns.close();
        serving.wait();
        (void)up->close();
        upstream.wait();
        ok = check == size_t(n) * 5;
    } else if (what == "proxy_get") {
        n = n ? n : 50000;
        net::http::server server;
        server.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello, world\n"); });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        auto p = tcp::listen("127.0.0.1:0");
        auto proxying = spawn(proxy_server(*p, l->local_endpoint()));
        net::http::client client;
        client.proxy = net::http::proxy(sgcl::string("http://" + std::string(p->local_endpoint().to_string().as_string_view())));
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/hello");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run()).wait();
        report("proxy_get", bench::seconds_since(t0), double(n));
        client.close_idle_connections();
        p->close();
        proxying.wait();
        server.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "multipart_parse") {
        n = n ? n : 2000;
        const std::string boundary = "4f3c2a1b0e9d8c7b6a5f4e3d2c1b0a99887766554433221100ffeeddccbb";
        const sgcl::string body(multipart_body(boundary));
        const sgcl::string b(boundary);
        tracked_ptr<array<byte, 32768>> block = make_tracked<array<byte, 32768>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t check = 0, parts = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            tracked_ptr source = make_tracked<TextReader>(body);   // over the text, as Go's bytes.Reader: nothing copied
            net::http::multipart_reader m(io::reader(source), b);
            while (auto p = m.next()) {
                if (!*p) {
                    break;
                }
                ++parts;
                for (;;) {
                    auto r = m.read(buf);
                    if (!r || *r == 0) {
                        break;
                    }
                    check += *r;
                }
            }
        }
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " MB/s=%.0f", double(body.size()) * double(n) / wall / 1e6);
        report("multipart_parse", wall, double(n), extra);
        ok = parts == size_t(n) * 21 && check > size_t(n) * (1 << 20);
    } else if (what == "multipart_write") {
        n = n ? n : 2000;
        const sgcl::string path = io::path::join(io::temp_dir(), "sgcl_bench_multipart.bin");
        (void)io::write_file(path, sgcl::string(multipart_file()));
        tracked_ptr<array<byte, 32768>> block = make_tracked<array<byte, 32768>>();
        slice<byte> buf(block, block->data(), block->size());
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            net::http::form f;
            for (int k = 0; k < 20; ++k) {
                f.add(sgcl::string("field" + std::to_string(k)), sgcl::string("value " + std::to_string(k) + " of the form, some text"));
            }
            f.add(net::http::form::file("upload", path, "application/octet-stream"));
            auto r = f.reader();
            if (!r) {
                break;
            }
            for (;;) {
                auto got = r->read(buf);
                if (!got || *got == 0) {
                    break;
                }
                check += *got;
            }
        }
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " MB/s=%.0f", double(check) / wall / 1e6);
        report("multipart_write", wall, double(n), extra);
        (void)io::remove(path);
        ok = check > size_t(n) * (1 << 20);
    } else if (what == "socks5_connect") {
        n = n ? n : 1000;   // two connections each: RUNS of both variants inside the ephemeral ports a TIME_WAIT leaves
        auto target = tcp::listen("127.0.0.1:0");
        auto acceptor = spawn(accept_all(*target, n));
        auto proxy = tcp::listen("127.0.0.1:0");
        auto serving = spawn(socks5_server(*proxy));
        auto t0 = bench::Clock::now();
        long made = spawn(socks5_all(proxy->local_endpoint().to_string(), target->local_endpoint().to_string(), n)).wait();
        if (made < n) {
            target->close();
        }
        long taken = acceptor.wait();
        report("socks5_connect", bench::seconds_since(t0), double(n));
        proxy->close();
        serving.wait();
        target->close();
        ok = made == n && taken == n;
    } else if (what == "socks5_server") {
        n = n ? n : 1000;   // as socks5_connect
        auto target = tcp::listen("127.0.0.1:0");
        auto acceptor = spawn(accept_all(*target, n));
        auto proxy = tcp::listen("127.0.0.1:0");
        net::socks5::server server;
        server.allow_anonymous = true;   // open, as the Go side's minimal server (no authentication) (DESIGN 1465)
        auto serving = spawn(server.async_serve(*proxy));
        auto t0 = bench::Clock::now();
        long made = spawn(socks5_all(proxy->local_endpoint().to_string(), target->local_endpoint().to_string(), n)).wait();
        if (made < n) {
            target->close();
        }
        long taken = acceptor.wait();
        report("socks5_server", bench::seconds_since(t0), double(n));
        server.close();
        serving.wait();
        target->close();
        ok = made == n && taken == n;
    } else if (what == "udp_multicast") {
        n = n ? n : 200000;
        net::network_interface lo;
        auto all = net::interfaces();
        for (auto& i : *all) {
            if (i.loopback && i.multicast) {
                lo = i;
                break;
            }
        }
        auto in = net::udp::listen_multicast("239.255.77.1:0", lo);
        auto out = net::udp::bind("127.0.0.1:0");
        (void)out->set_multicast_interface(lo);
        net::endpoint to(net::ip_address::parse("239.255.77.1").value(), in->local_endpoint().port());
        in->set_read_deadline(clock::now() + std::chrono::seconds(60));
        (void)spawn(multicast_rounds(*out, *in, to, 1000)).wait();   // warm, as the Go side
        auto t0 = bench::Clock::now();
        long got = spawn(multicast_rounds(*out, *in, to, n)).wait();
        report("udp_multicast", bench::seconds_since(t0), double(n));
        (void)in->close();
        (void)out->close();
        ok = got == n;
    } else if (what == "ocsp_verify") {
        n = n ? n : 20000;
        const std::string dir = "tests/crypto/data/revocation/";
        std::string der = slurp((dir + "ocsp_good.der").c_str());
        auto leaf = crypto::x509::certificate::from_pem(sgcl::string(slurp((dir + "good.pem").c_str()))).value();
        auto issuer = crypto::x509::certificate::from_pem(sgcl::string(slurp((dir + "int.pem").c_str()))).value();
        span<const byte> bytes(reinterpret_cast<const byte*>(der.data()), der.size());
        auto check = [&] {
            auto r = crypto::x509::ocsp_response::parse(bytes);
            if (!r) {
                return false;
            }
            auto s = r->verify(leaf, issuer);
            return s && s->status == crypto::x509::revocation_status::good;
        };
        for (int i = 0; i < 200; ++i) {
            (void)check();
        }
        long good = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            good += check();
        }
        report("ocsp_verify", bench::seconds_since(t0), double(n));
        ok = good == n;
    } else if (what == "crl_1k" || what == "crl_100k") {
        const bool big = what == "crl_100k";
        n = n ? n : big ? 40 : 2000;
        const char* dir_env = std::getenv("SGCL_CRL_DIR");
        std::string file = std::string(dir_env ? dir_env : ".") + (big ? "/crl_100000.der" : "/crl_1000.der");
        std::string der = slurp(file.c_str());
        if (der.empty()) {
            std::fprintf(stderr, "no %s (benchmarks/go/ocsp: ocsp crl_make <dir>, SGCL_CRL_DIR)\n", file.c_str());
            return 1;
        }
        auto issuer = crypto::x509::certificate::from_pem(sgcl::string(slurp("tests/crypto/data/revocation/int.pem"))).value();
        span<const byte> bytes(reinterpret_cast<const byte*>(der.data()), der.size());
        vector<byte> last;
        auto check = [&] {
            auto rl = crypto::x509::revocation_list::parse(bytes);
            if (!rl || !rl->check_signature_from(issuer)) {
                return false;
            }
            if (last.empty()) {
                auto e = (*rl)[rl->size() - 1].serial_number;
                last = vector<byte>(e.data(), e.data() + e.size());
            }
            return rl->lookup(last.as_slice()).has_value();
        };
        (void)check();
        long good = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            good += check();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = good == n;
    } else if (what == "tls_staple" || what == "tls_nostaple") {
        n = n ? n : 2000;
        const std::string dir = "tests/crypto/data/revocation/";
        const bool staple = what == "tls_staple";
        net::tls::identity id(sgcl::string(slurp((dir + "good.pem").c_str()) + slurp((dir + "int.pem").c_str())),
                              sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(dir + "good.key")).value()));
        if (staple) {
            std::string der = slurp((dir + "ocsp_good.der").c_str());
            (void)id.set_ocsp_staple(span<const byte>(reinterpret_cast<const byte*>(der.data()), der.size()));
        }
        net::tls::config server;
        server.identities = {id};
        server.groups = {net::tls::group::x25519};
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp((dir + "root.pem").c_str())));
        client.server_name = "localhost";
        client.groups = {net::tls::group::x25519};
        if (staple) {
            client.revocation = net::tls::revocation_mode::staple_only;
        }
        auto l = net::tls::listen("127.0.0.1:0", server);
        if (!l) {
            std::fprintf(stderr, "%s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        sgcl::string address(std::string_view("127.0.0.1:" + std::to_string(l->local_endpoint().port())));
        auto serving = spawn(tls_serve(*l, n + 1));
        long warm = spawn(tls_dial(address, client, 1)).wait();
        auto t0 = bench::Clock::now();
        long done = spawn(tls_dial(address, client, n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        long served = serving.wait();
        l->close();
        ok = warm == 1 && done == n && served == n + 1;
    } else if (what == "tls_handshake" || what == "tls_resume" || what == "tls_mtls" || what == "tls_ech" || what == "tls12_server_handshake" ||
               what == "tls12_server_resume" || what == "tls_identity_for") {
        n = n ? n : 2000;   // ports: a TIME_WAIT each, as connect
        net::tls::config server;
        server.identities = {identity_of("ecdsa")};
        server.groups = {net::tls::group::x25519};
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("tests/net/tls_testdata/ca.pem")));
        client.server_name = "localhost";
        client.groups = {net::tls::group::x25519};
        if (what == "tls_resume" || what == "tls12_server_resume") {
            client.session_cache = net::tls::session_cache();
        }
        if (what == "tls12_server_handshake" || what == "tls12_server_resume") {
            client.max_version = net::tls::version::tls12;
        }
        if (what == "tls_ech") {
            auto key = net::tls::ech_key::generate("public.example",
                                                   {.suites = {crypto::hpke::suite{.aead = crypto::hpke::aead::aes128_gcm}}});
            server.ech_keys = {key};
            client.ech_config_list = net::tls::ech_config_list({key});
        }
        if (what == "tls_mtls") {
            server.client_auth = net::tls::client_auth::require;
            server.client_roots = client.roots;
            client.identities = {identity_of("client_ecdsa")};
        }
        if (what == "tls_identity_for") {
            server.identity_for = [id = server.identities[0]](const net::tls::client_hello&) {
                return chosen(id);
            };
            server.identities = {};
        }
        auto l = net::tls::listen("127.0.0.1:0", server);
        if (!l) {
            std::fprintf(stderr, "%s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        sgcl::string address(std::string_view("127.0.0.1:" + std::to_string(l->local_endpoint().port())));
        const bool v12 = what == "tls12_server_handshake" || what == "tls12_server_resume";
        auto serving = spawn(tls_serve(*l, n + (v12 ? 2 : 1)));   // 1.2: a probe of the version beside the warm-up
        long warm = spawn(tls_dial(address, client, 1)).wait();   // a session for the first resumption
        if (v12) {
            // the version, and the abbreviated handshake, checked once (its byte read: the server's write done)
            auto probe = net::tls::connect(address, client);
            if (!probe || net::tls::state_of(*probe)->version != net::tls::version::tls12 ||
                net::tls::state_of(*probe)->resumed != (what == "tls12_server_resume")) {
                std::fprintf(stderr, "%s: not a TLS 1.2 handshake of the kind\n", what.c_str());
                return 1;
            }
            byte one[1];
            (void)probe->read(one);
            (void)probe->close();
        }
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        long done = spawn(tls_dial(address, client, n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        gc.print(what.c_str(), double(n));
        long served = serving.wait();
        l->close();
        ok = warm == 1 && done == n && served == n + (v12 ? 2 : 1);
    } else if (what == "tls_stream" || what == "tls_stream_chacha" || what == "tls12_stream") {
        size_t mb = n ? size_t(n) : 1024;
        size_t bytes = mb << 20;
        net::tls::config server;
        server.identities = {identity_of("ecdsa")};
        server.groups = {net::tls::group::x25519};
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("tests/net/tls_testdata/ca.pem")));
        client.server_name = "localhost";
        client.groups = {net::tls::group::x25519};
        if (what == "tls12_stream") {
            client.max_version = net::tls::version::tls12;
        } else if (what == "tls_stream_chacha") {
            client.ciphers = {net::tls::cipher::chacha20_poly1305_sha256};
        }
        auto l = net::tls::listen("127.0.0.1:0", server);
        if (!l) {
            std::fprintf(stderr, "%s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        auto receiver = spawn(sink(*l));
        auto c = net::tls::connect(sgcl::string(std::string_view("127.0.0.1:" + std::to_string(l->local_endpoint().port()))), client);
        if (!c) {
            std::fprintf(stderr, "%s\n", std::string(c.error().message().as_string_view()).c_str());
            return 1;
        }
        auto t0 = bench::Clock::now();
        size_t sent = spawn(source(*c, bytes)).wait();
        size_t received = receiver.wait();
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " GB/s=%.2f", double(received) / wall / 1e9);
        report(what.c_str(), wall, double(received), extra);
        l->close();
        ok = sent >= bytes && received == sent;
    } else if (what == "tls_duplex") {
        size_t mb = n ? size_t(n) : 64;
        size_t bytes = mb << 20;
        net::tls::config server;
        server.identities = {identity_of("ecdsa")};
        server.groups = {net::tls::group::x25519};
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("tests/net/tls_testdata/ca.pem")));
        client.server_name = "localhost";
        client.groups = {net::tls::group::x25519};
        auto l = net::tls::listen("127.0.0.1:0", server);
        if (!l) {
            std::fprintf(stderr, "%s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        auto serving = spawn(duplex_serve(*l, bytes));
        auto c = net::tls::connect(sgcl::string(std::string_view("127.0.0.1:" + std::to_string(l->local_endpoint().port()))), client);
        if (!c) {
            std::fprintf(stderr, "%s\n", std::string(c.error().message().as_string_view()).c_str());
            return 1;
        }
        auto t0 = bench::Clock::now();
        size_t moved = spawn(duplex_end(*c, bytes)).wait();
        size_t served = serving.wait();
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " GB/s=%.2f", double(moved + served) / 2 / wall / 1e9);
        report("tls_duplex", wall, double(moved + served) / 2, extra);
        l->close();
        ok = moved == 2 * bytes && served == 2 * bytes;
    } else if (what == "ws_echo" || what == "ws_throughput") {
        const bool echo = what == "ws_echo";
        n = n ? n : echo ? 50000 : 2000;
        net::http::server server = ws_server(echo);
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        client.proxy = net::http::proxy();
        auto url = sgcl::string("ws://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/ws");
        auto c = client.websocket(url);
        if (!c) {
            std::fprintf(stderr, "connect: %s\n", std::string(c.error().message().as_string_view()).c_str());
            return 1;
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (echo) {
            const sgcl::string message(std::string(64, 'm'));
            auto run = [&]() -> task<> {
                for (long i = 0; i < n; ++i) {
                    if (!co_await c->async_send(message)) {
                        co_return;
                    }
                    auto m = co_await c->async_receive();
                    if (!m) {
                        co_return;
                    }
                    check += m->data.size();
                }
            };
            spawn(run()).wait();
            report("ws_echo", bench::seconds_since(t0), double(n));
            ok = check == size_t(n) * 64;
        } else {
            vector<byte> block(size_t(1) << 20, byte(0x5A));
            auto run = [&]() -> task<> {
                for (long i = 0; i < n; ++i) {
                    if (!co_await c->async_send(block.as_slice())) {
                        co_return;
                    }
                }
                (void)co_await c->async_send("end");
                auto m = co_await c->async_receive();
                if (m) {
                    check = std::stoull(std::string(m->text().as_string_view()));
                }
            };
            spawn(run()).wait();
            double wall = bench::seconds_since(t0);
            char extra[64];
            std::snprintf(extra, sizeof(extra), " MB/s=%.0f", double(check) / wall / 1e6);
            report("ws_throughput", wall, double(n), extra);
            ok = check == size_t(n) << 20;
        }
        (void)c->close();
        server.close();
        (void)serving.wait();
    } else if (what == "sse_events") {
        n = n ? n : 200000;
        net::http::server server;
        long count = n;
        server.route("GET /events", [count](net::http::request, net::http::response_writer w) -> task<> {
            net::http::event_stream events(w);
            net::http::event e;
            e.type = "tick";
            for (long i = 0; i < count; ++i) {
                e.data = sgcl::string("event number " + std::to_string(i));
                if (!co_await events.async_send(e)) {
                    co_return;
                }
            }
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        net::http::client client;
        client.proxy = net::http::proxy();
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/events");
        long got = 0;
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the loop (DESIGN 1412: the parser's buffers counted)
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            auto res = co_await client.async_get(url);
            if (!res) {
                co_return;
            }
            net::http::event_reader r(*res);
            while (auto e = co_await r.async_next()) {
                if (!*e) {
                    break;
                }
                ++got;
            }
        };
        spawn(run()).wait();
        double wall = bench::seconds_since(t0);
        char extra[64];
        std::snprintf(extra, sizeof(extra), " events/s=%.0f", double(got) / wall);
        report("sse_events", wall, double(n), extra);
        gc.print("sse_events", double(n));
        server.close();
        (void)serving.wait();
        ok = got == n;
    } else if (what == "tls12_handshake" || what == "tls12_resume") {
        n = n ? n : 2000;
        const char* server = std::getenv("SGCL_TLS12_SERVER");
        if (!server) {
            std::fprintf(stderr, "%s: SGCL_TLS12_SERVER (the address of Go's `net tls12_server`) is not set\n", what.c_str());
            return 2;
        }
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp("tests/net/tls_testdata/ca.pem")));
        client.server_name = "localhost";
        client.groups = {net::tls::group::x25519};
        if (what == "tls12_resume") {
            client.session_cache = net::tls::session_cache();
        }
        sgcl::string address(server);
        auto probe = net::tls::connect(address, client);   // and the session for the first resumption
        if (!probe || net::tls::state_of(*probe)->version != net::tls::version::tls12) {
            std::fprintf(stderr, "%s: no TLS 1.2 server at %s\n", what.c_str(), server);
            return 1;
        }
        (void)probe->close();
        if (what == "tls12_resume") {
            // the abbreviated handshake, checked once
            auto again = net::tls::connect(address, client);
            if (!again || !net::tls::state_of(*again)->resumed) {
                std::fprintf(stderr, "tls12_resume: the session was not resumed\n");
                return 1;
            }
            (void)again->close();
        }
        auto t0 = bench::Clock::now();
        long done = spawn(tls_dial(address, client, n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = done == n;
    } else if (what == "cookie_jar") {
        n = n ? n : 3000000;
        net::http::cookie_jar jar;
        const char* const sites[] = {"https://www.example.com/", "https://shop.example.co.uk/", "https://a.github.io/",
                                     "https://api.example.org/v1/", "https://example.net/"};
        for (const char* site : sites) {
            for (int k = 0; k < 4; ++k) {
                std::string field = "k" + std::to_string(k) + "=v" + std::to_string(k) + "; Path=/; Max-Age=3600";
                jar.set_cookies(net::url(site), {net::http::cookie(sgcl::string(field))});
            }
        }
        net::url u("https://www.example.com/a/b");
        sgcl::vector<net::http::cookie> response = {net::http::cookie("session=abc123; Path=/; Secure; HttpOnly"),
                                                    net::http::cookie("theme=dark; Path=/a; Max-Age=86400")};
        const std::string want = "theme=dark; k0=v0; k1=v1; k2=v2; k3=v3; session=abc123";
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            jar.set_cookies(u, response);
            check += jar.header(u).size();
        }
        report("cookie_jar", bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * want.size() && jar.header(u).as_string_view() == want;
    } else if (what == "public_suffix") {
        n = n ? n : 20000000;
        const char* const hosts[] = {"www.example.com", "a.b.example.co.uk", "foo.github.io", "www.city.kobe.jp",
                                     "a.b.c.mm", "deep.sub.domain.example.org", "xn--85x722f.xn--55qx5d.cn", "api.service.blogspot.com"};
        sgcl::string names[8];
        for (int i = 0; i < 8; ++i) {
            names[i] = hosts[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            check += net::http::registrable_domain(names[i & 7]).size();
        }
        report("public_suffix", bench::seconds_since(t0), double(n));
        ok = check > 0;
    } else if (what == "reverse_proxy_get" || what == "reverse_proxy_stream") {
        const bool stream = what == "reverse_proxy_stream";
        n = n ? n : (stream ? 2000 : 50000);
        static const std::string filler(size_t(1) << 20, 'r');
        net::http::server backend;
        backend.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello, world\n"); });
        backend.route("GET /stream", [](net::http::request, net::http::response_writer w) -> task<> {
            for (size_t at = 0; at < filler.size(); at += 65536) {
                w.write(span<const byte>(reinterpret_cast<const byte*>(filler.data()) + at, 65536));
                if (!co_await w.async_flush()) {
                    co_return;
                }
            }
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(backend.async_serve(*l));
        net::http::server front;
        front.route("/", net::http::reverse_proxy(sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()))));
        auto p = tcp::listen("127.0.0.1:0");
        auto proxying = spawn(front.async_serve(*p));
        net::http::client client;
        client.proxy = net::http::proxy();
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(p->local_endpoint().port()) + (stream ? "/stream" : "/hello"));
        size_t check = 0;
        auto t0 = bench::Clock::now();
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_bytes())->size();
                }
            }
        };
        spawn(run()).wait();
        double wall = bench::seconds_since(t0);
        char extra[64] = "";
        if (stream) {
            std::snprintf(extra, sizeof(extra), " MB/s=%.0f", double(filler.size()) * double(n) / wall / 1e6);
        }
        report(what.c_str(), wall, double(n), extra);
        client.close_idle_connections();
        front.close();
        (void)proxying.wait();
        backend.close();
        (void)serving.wait();
        ok = check == size_t(n) * (stream ? filler.size() : 13);
    } else if (what == "acme_server") {
        net::acme::test_server::options so;
        so.skip_validation = true;
        net::acme::test_server ca(so);
        std::printf("directory %s\n", std::string(ca.directory_url().as_string_view()).c_str());
        std::fflush(stdout);
        char buf[256];
        while (std::fread(buf, 1, sizeof buf, stdin) > 0) {
        }
        ca.close();
    } else if (what == "acme_order") {
        n = n ? n : 300;
        const char* dir = std::getenv("SGCL_ACME_DIRECTORY");
        if (!dir) {
            std::fprintf(stderr, "acme_order: SGCL_ACME_DIRECTORY (the URL of `net acme_server`) is not set\n");
            return 2;
        }
        net::acme::client::options o;
        o.http.proxy = net::http::proxy();
        net::acme::client c(sgcl::string(dir), net::acme::account_key(), o);
        if (!c.register_account({.terms_agreed = true})) {
            std::fprintf(stderr, "acme_order: no account at %s\n", dir);
            return 1;
        }
        auto order = [](net::acme::client c, long i) -> task<bool> {
            sgcl::string name = sgcl::string::concat("host", sgcl::string(std::to_string(i)), ".example.test");
            auto o = co_await c.async_new_order({name});
            if (!o) {
                co_return false;
            }
            auto az = co_await c.async_authorization(o->authorizations[0]);
            if (!az) {
                co_return false;
            }
            for (auto& ch : az->challenges) {
                if (ch.type == "http-01" && !co_await c.async_accept(ch)) {
                    co_return false;
                }
            }
            auto ready = co_await c.async_wait_order(o->url);
            if (!ready) {
                co_return false;
            }
            auto key = crypto::p256::private_key::generate();
            crypto::x509::certificate_request_template t;
            t.dns_names = {name};
            auto fin = co_await c.async_finalize(*ready, crypto::x509::create_certificate_request(t, key).value());
            if (!fin) {
                co_return false;
            }
            auto chain = co_await c.async_certificate(fin->certificate);
            co_return chain && chain->certificates.size() == 2;
        };
        auto t0 = bench::Clock::now();
        long done = spawn([](net::acme::client c, long n, decltype(order) order) -> task<long> {
            long good = 0;
            for (long i = 0; i < n; ++i) {
                good += co_await order(c, i);
            }
            co_return good;
        }(c, n, order)).wait();
        report("acme_order", bench::seconds_since(t0), double(n));
        ok = done == n;
    } else if (what == "acme_jws") {
        n = n ? n : 50000;
        net::acme::account_key key;
        const auto& st = net::acme::detail::KeyAccess::state(key);
        sgcl::string kid("https://ca.example.test/acme/account/12345678");
        sgcl::string url("https://ca.example.test/acme/finalize/12345678/87654321");
        sgcl::string nonce("Zm9vYmFyYmF6cXV4cXV1eA");
        std::string csr(400, 'A');
        sgcl::string payload = sgcl::string::concat("{\"csr\":\"", sgcl::string(csr), "\"}");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::encoding::json h = net::acme::detail::header(st, kid, nonce, url);
            check += net::acme::detail::jws(st, h, payload).size();
        }
        report("acme_jws", bench::seconds_since(t0), double(n));
        ok = check > 0;
    } else if (what == "acme_keyauth_ctext" || what == "acme_keyauth_kept") {
        n = n ? n : 2000000;
        net::acme::account_key key;
        const sgcl::string token("evaGxfADs6pSRb2LAv9IZf17Dt3juxGJ-PCt92wr-oA");   // RFC 8555 section 8.3's token
        const bool kept = what == "acme_keyauth_kept";
        size_t check = 0;
        for (long i = 0; i < std::min(n, 1000L); ++i) {
            check += (kept ? key.key_authorization(token) : key.key_authorization("evaGxfADs6pSRb2LAv9IZf17Dt3juxGJ-PCt92wr-oA")).size();
        }
        auto t0 = bench::Clock::now();
        if (kept) {
            for (long i = 0; i < n; ++i) {
                check += key.key_authorization(token).size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += key.key_authorization("evaGxfADs6pSRb2LAv9IZf17Dt3juxGJ-PCt92wr-oA").size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n + std::min(n, 1000L)) * (43 + 1 + 43);
    } else if (what == "dot_lookup" || what == "doh_lookup") {
        n = n ? n : 20000;
        net::tls::config server;
        server.identities = {identity_of("ecdsa")};
        net::dns::options o;
        o.roots_pem = sgcl::string(slurp("tests/net/tls_testdata/ca.pem"));
        o.timeout = std::chrono::seconds(2);
        o.attempts = 1;
        net::http::server doh;
        doh.route("POST /dns-query", [](net::http::request req, net::http::response_writer w) -> task<> {
            auto q = co_await req.async_bytes();
            if (!q) {
                w.error(400);
                co_return;
            }
            sgcl::vector<byte> a(4096);
            size_t len = dns_answer_of(reinterpret_cast<const uint8_t*>(q->data()), q->size(), reinterpret_cast<uint8_t*>(a.data()));
            a.resize(len);
            w.set_header("Content-Type", "application/dns-message");
            w.write(a);
        });
        if (what == "doh_lookup") {
            server.alpn = {sgcl::string("h2"), sgcl::string("http/1.1")};
        }
        auto l = net::tls::listen("127.0.0.1:0", server);
        if (!l) {
            std::fprintf(stderr, "%s\n", std::string(l.error().message().as_string_view()).c_str());
            return 1;
        }
        std::string port = std::to_string(l->local_endpoint().port());
        task<expected<void, io::error>> serving_doh;
        task<> serving_dot;
        if (what == "dot_lookup") {
            o.servers = {sgcl::string("tls://127.0.0.1:" + port)};
            serving_dot = spawn(dot_serve(*l));
        } else {
            o.servers = {sgcl::string("https://127.0.0.1:" + port + "/dns-query")};
            serving_doh = spawn(doh.async_serve(*l));
        }
        size_t check = 0;
        auto run = [&](long count) -> task<> {
            for (long i = 0; i < count; ++i) {
                auto r = co_await net::dns::async_lookup_mx("example.test.", o);
                if (r) {
                    check += r->size();
                }
            }
        };
        spawn(run(100)).wait();   // warm: the connection made, as the Go side
        check = 0;
        auto t0 = bench::Clock::now();
        spawn(run(n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        if (what == "dot_lookup") {
            (void)l->close();
            serving_dot.wait();
        } else {
            doh.close();
            (void)serving_doh.wait();
        }
        ok = check == size_t(n) * 5;
    } else if (what == "mdns_parse" || what == "mdns_build") {
        namespace nd = sgcl::net::detail;
        n = n ? n : 2000000;
        auto records = mdns_records();
        uint8_t buf[1500];
        size_t len = mdns_write(records, buf, sizeof buf);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "mdns_parse") {
            nd::MdnsMessage m;
            for (long i = 0; i < n; ++i) {
                if (nd::mdns_read(buf, len, m)) {
                    check += m.answers.size() + m.additionals.size();
                }
            }
        } else {
            uint8_t out[1500];
            for (long i = 0; i < n; ++i) {
                check += mdns_write(records, out, sizeof out) == len ? 5 : 0;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 5;
    } else if (what == "mdns_roundtrip") {
        namespace nd = sgcl::net::detail;
        n = n ? n : 20000;
        net::network_interface lo;
        auto all = net::interfaces();
        for (auto& i : *all) {
            if (i.loopback && i.multicast) {
                lo = i;
            }
        }
        net::mdns::options mo;
        mo.interfaces.push_back(lo);
        mo.host = "benchhost";
        net::dns_sd::service svc;
        svc.name = "Bench Service";
        svc.type = "_bench._tcp";
        svc.port = 8080;
        svc.txt = {{"path", "/api"}, {"version", "1"}};
        svc.txt.set("secure");
        auto responder = net::dns_sd::publish(svc, mo);
        if (!responder) {
            std::fprintf(stderr, "%s\n", std::string(responder.error().message().as_string_view()).c_str());
            return 1;
        }
        auto q = net::udp::bind("127.0.0.1:0");
        (void)q->set_multicast_interface(lo);
        net::endpoint group(net::ip_address::v4(224, 0, 0, 251), 5353);
        tracked_ptr<array<byte, 512>> query = make_tracked<array<byte, 512>>();
        tracked_ptr<array<byte, 2048>> room = make_tracked<array<byte, 2048>>();
        nd::DnsName ptr;
        nd::dns_name_from_text("_bench._tcp.local.", ptr);
        auto rounds = [&](long count) -> task<long> {
            long got = 0;
            q->set_read_deadline(clock::now() + std::chrono::seconds(60));
            for (long i = 0; i < count; ++i) {
                uint16_t id = uint16_t(i + 1);
                size_t len = nd::dns_write_query(reinterpret_cast<uint8_t*>(query->data()), query->size(), id, ptr, nd::dns_type::ptr, false);
                (*query)[2] = byte(0);   // no recursion desired: an mDNS query
                if (!co_await q->async_send_to(slice<const byte>(query, query->data(), len), group)) {
                    break;
                }
                for (;;) {
                    auto d = co_await q->async_receive_from(slice<byte>(room, room->data(), room->size()));
                    if (!d) {
                        co_return got;
                    }
                    auto* a = reinterpret_cast<const uint8_t*>(room->data());
                    if (d->size >= 12 && uint16_t(a[0] << 8 | a[1]) == id) {
                        got += d->size > 100;
                        break;
                    }
                }
            }
            co_return got;
        };
        (void)spawn(rounds(200)).wait();   // warm, as the Go side
        auto t0 = bench::Clock::now();
        long got = spawn(rounds(n)).wait();
        report("mdns_roundtrip", bench::seconds_since(t0), double(n));
        (void)q->close();
        responder->close();
        ok = got == n;
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    sgcl::async::scheduler::stop();
    if (!ok) {
        std::printf("%s FAILED: the case's check failed, no figure%s\n", what.c_str(), failure.c_str());
        std::fprintf(stderr, "%s FAILED: the case's check failed, no figure%s\n", what.c_str(), failure.c_str());
        return 1;
    }
    std::fputs(figures.c_str(), stdout);
    return 0;
}
