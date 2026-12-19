//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tls_tlsfuzzer: the TLS server (sgcl/net/tls.h) against tlsfuzzer, a peer
// that knows the protocol and breaks it on purpose. Each of its scripts is a
// list of conversations, each with the answer a server following the RFCs
// gives (a message out of order, a field one byte too long, a record of the
// wrong type, each with the alert RFC 8446 or RFC 5246 names for it).
//
// A program of its own, one ctest entry (tests/CMakeLists.txt), which runs
// the whole suite once: exit 0 when every conversation passed or is decided,
// 1 otherwise, 77 (ctest's skip) without the oracle.
//
// The oracle is outside the tree: the pinned archives of tlsfuzzer, of
// tlslite-ng (the TLS the scripts drive), of python-ecdsa, of six and of
// kyber-py in ~/Programming/oracles/tlsfuzzer (or $SGCL_TLSFUZZER). They are
// run, never read: unpacked into this program's temporary directory, every
// script started as python3 -I -S (no site packages of the machine, no
// environment) with the unpacked directories as its only added paths, its
// working directory the temporary one, under a time cap of its own
// (tests/common/capped_run.h: the script's process group is killed at the
// cap or when this program dies; a net, never the assertion).
//
// The server is the library's: tls::async_server over each connection a TCP
// listener on the loopback accepts, with the shared test identities
// (tests/net/tls_testdata: RSA first, then ECDSA P-256, P-384 and P-521,
// Ed25519 and Ed448), every group of tls::group, answering as the scripts'
// usage text asks of a server under test: an HTTP server (the request read
// to its empty line, one response, then close_notify and the transport's
// end), or an echo server for the scripts that send data of a length and
// expect it back. Each script gets a server of its own, of the setup its row
// names (a client certificate requested, optional, as the scripts ask, against
// tests/net/tls_testdata/ca.pem, EdDSA or ECDSA identities alone);
// SGCL_TLSFUZZER_JOBS scripts run at once (6 by default).
//
// Every script of the archive is in exactly one of two tables: `scripts`,
// run with the options its usage text (--help) asks for this server, or
// `left_out`, each with its reason. Every conversation that fails is matched
// by a row of `decided` (the script, the conversation or "*", a piece of the
// script's last error line), or the run fails, printing a row to paste for
// it; a conversation named by rows none of which matches fails the run too
// (a row "*" may meet nothing: some scripts pick their cases at random). After each
// script its server has ended every connection it took; after the suite the
// process holds no descriptor more than before it, and a full collection
// leaves no more managed objects than a fraction of the conversations (a
// leak of one object per conversation would be thousands).
//
//     tls_tlsfuzzer                       the suite
//     tls_tlsfuzzer test-x test-y         those scripts' rows alone
//     tls_tlsfuzzer --serve PORT SECONDS  the five setups on PORT..PORT+4
#include <tests/common/capped_run.h>
#include <tests/common/runtime_warm.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <sgcl/async/scheduler.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/thread.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace async = sgcl::async;
namespace crypto = sgcl::crypto;
namespace io = sgcl::io;
namespace net = sgcl::net;
namespace tls = sgcl::net::tls;

namespace {
    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    int open_descriptors() {
        int n = 0;
        if (DIR* d = ::opendir("/dev/fd")) {
            while (struct dirent* e = ::readdir(d)) {
                n += e->d_name[0] != '.';
            }
            ::closedir(d);
            --n;   // the directory's own
        }
        return n;
    }

    // --- the tables ----------------------------------------------------------

    enum class Setup { plain, client_requested, eddsa, ecdsa, echo };

    struct Script {
        const char* name;
        Setup setup;
        std::vector<const char*> args;   // "{testdata}" stands for tests/net/tls_testdata/
    };

    // The scripts run, with the options their usage text asks for this
    // server: -d (ECDHE suites) and -M (the extended master secret, which the
    // server requires in 1.2) wherever a script has them, -C an AEAD suite of
    // 1.2 where the script takes one, -k/-c the client's certificate, -s the
    // signature schemes the server asks a client for. A script may have more
    // than one row (another client key)
    // The schemes of the server's CertificateRequest, in its order
    constexpr const char* RequestSchemes = "ecdsa_secp256r1_sha256 rsa_pss_rsae_sha256 ecdsa_secp384r1_sha384 rsa_pss_rsae_sha384 ecdsa_secp521r1_sha512 "
                                           "rsa_pss_rsae_sha512 ed25519 ed448 rsa_pkcs1_sha256 rsa_pkcs1_sha384 rsa_pkcs1_sha512";

    const std::vector<Script>& scripts() {
        static const std::vector<Script> s = {
        {"test-aes-gcm-nonces", Setup::plain, {"-d", "-M"}},   // -C makes the other GCM suite's conversation offer no suite
        {"test-alpn-negotiation", Setup::plain, {"-d", "-M"}},
        {"test-ccs", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-certificate-malformed", Setup::client_requested, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-certificate-request", Setup::client_requested, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "-s", RequestSchemes, "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-certificate-verify", Setup::client_requested, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-certificate-verify-malformed", Setup::client_requested, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-certificate-verify-malformed-sig", Setup::client_requested, {"-d", "-M", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-chacha20", Setup::plain, {}},
        {"test-client-compatibility", Setup::plain, {"-d"}},
        {"test-client-hello-max-size", Setup::plain, {"-d", "-M"}},
        {"test-clienthello-md5", Setup::plain, {}},
        {"test-connection-abort", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-conversation", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-cve-2004-0079", Setup::plain, {"-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-cve-2016-6309", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-cve-2016-7054", Setup::plain, {"-M", "-C", "TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256"}},
        {"test-downgrade-protection", Setup::plain, {"-d", "-M", "--server-max-protocol", "TLSv1.3"}},
        {"test-early-application-data", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-ecdhe-padded-shared-secret", Setup::plain, {}},
        {"test-ecdhe-rsa-key-exchange", Setup::plain, {}},
        {"test-ecdhe-rsa-key-exchange-with-bad-messages", Setup::plain, {"-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-ecdhe-rsa-key-share-random", Setup::plain, {}},
        {"test-ecdsa-in-certificate-verify", Setup::client_requested, {"-k", "{testdata}client_ecdsa.key", "-c", "{testdata}client_ecdsa.pem"}},
        {"test-eddsa-in-certificate-verify", Setup::client_requested, {"-k", "{testdata}client_ed25519.key", "-c", "{testdata}client_ed25519.pem"}},
        {"test-empty-extensions", Setup::plain, {}},
        {"test-export-ciphers-rejected", Setup::plain, {"-d", "-M"}},
        {"test-extended-master-secret-extension", Setup::plain, {"-d", "-M"}},
        {"test-extended-master-secret-extension-with-client-cert", Setup::client_requested, {"-d", "-s", RequestSchemes, "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-extensions", Setup::plain, {}},
        {"test-fallback-scsv", Setup::plain, {"-d", "--tls-1.3", "--min-support", "1.2"}},
        {"test-fuzzed-ciphertext", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-fuzzed-finished", Setup::plain, {}},
        {"test-hello-request-by-client", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-interleaved-CKE-with-CCS", Setup::plain, {"-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-invalid-cipher-suites", Setup::plain, {}},
        {"test-invalid-client-hello", Setup::plain, {}},
        {"test-invalid-client-hello-w-record-overflow", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-invalid-compression-methods", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-invalid-content-type", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-invalid-server-name-extension", Setup::plain, {"-d", "-M"}},
        {"test-invalid-server-name-extension-resumption", Setup::plain, {"-d", "-M"}},
        {"test-invalid-session-id", Setup::plain, {}},
        {"test-invalid-version", Setup::plain, {}},
        {"test-large-hello", Setup::plain, {"-d", "-M"}},
        {"test-large-number-of-extensions", Setup::plain, {"-d", "-M"}},
        {"test-legacy-renegotiation", Setup::plain, {"-d"}},
        {"test-lengths", Setup::echo, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-message-duplication", Setup::plain, {}},
        {"test-message-skipping", Setup::plain, {"-d", "-M"}},
        {"test-no-heartbeat", Setup::plain, {"-d", "-M"}},
        {"test-no-mlkem-in-old-tls", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-ocsp-stapling", Setup::plain, {"-d", "-M"}},
        {"test-openssl-3712", Setup::plain, {}},
        {"test-point-extension", Setup::plain, {"-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-record-layer-fragmentation", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-record-size-limit", Setup::plain, {"-M", "--reply-AD-size", "85"}},
        {"test-renegotiation-disabled", Setup::plain, {"-d", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-renegotiation-disabled-client-cert", Setup::client_requested, {"-d", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-resumption-with-wrong-ciphers", Setup::plain, {"-d"}},
        {"test-rsa-pss-sigs-on-certificate-verify", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-rsa-sigs-on-certificate-verify", Setup::client_requested, {"-d", "-M", "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-serverhello-random", Setup::plain, {}},
        {"test-session-ticket-resumption", Setup::plain, {"-d", "-M"}},
        {"test-sessionID-resumption", Setup::plain, {"-d", "-M"}},
        {"test-sig-algs", Setup::plain, {"-M"}},
        {"test-sig-algs-renegotiation-resumption", Setup::plain, {"-d", "-M"}},
        {"test-signature-algorithms", Setup::plain, {"-M", "--no-sha1"}},
        {"test-ssl-death-alert", Setup::plain, {"-d", "-M"}},
        {"test-sslv2-connection", Setup::plain, {}},
        {"test-sslv2-force-cipher", Setup::plain, {}},
        {"test-sslv2-force-cipher-3des", Setup::plain, {}},
        {"test-sslv2-force-cipher-non3des", Setup::plain, {}},
        {"test-sslv2-force-export-cipher", Setup::plain, {}},
        {"test-sslv2hello-protocol", Setup::plain, {"-d", "-M"}},
        {"test-tls13-0rtt-garbage", Setup::plain, {"-d", "-M"}},
        {"test-tls13-ccs", Setup::plain, {}},
        {"test-tls13-certificate-request", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem", "-E", "47:CR key_share:SH supported_versions:SH"}},
        {"test-tls13-certificate-verify", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_rsa.key", "-c", "{testdata}client_rsa.pem"}},
        {"test-tls13-connection-abort", Setup::plain, {}},
        {"test-tls13-conversation", Setup::plain, {}},
        {"test-tls13-count-tickets", Setup::plain, {"-t", "1"}},
        {"test-tls13-crfg-curves", Setup::plain, {}},
        {"test-tls13-dhe-shared-secret-padding", Setup::plain, {}},
        {"test-tls13-ecdhe-curves", Setup::plain, {}},
        {"test-tls13-ecdsa-in-certificate-verify", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_ecdsa.key", "-c", "{testdata}client_ecdsa.pem"}},
        {"test-tls13-ecdsa-in-certificate-verify", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_p521.key", "-c", "{testdata}client_p521.pem"}},
        {"test-tls13-ecdsa-support", Setup::ecdsa, {}},
        {"test-tls13-eddsa", Setup::eddsa, {}},
        {"test-tls13-eddsa-in-certificate-verify", Setup::client_requested, {"-s", RequestSchemes, "-k", "{testdata}client_ed25519.key", "-c", "{testdata}client_ed25519.pem"}},
        {"test-tls13-empty-alert", Setup::plain, {}},
        {"test-tls13-finished", Setup::plain, {"-n", "0"}},   // all its 714 conversations, not a sample of 40
        {"test-tls13-finished-plaintext", Setup::plain, {}},
        {"test-tls13-hrr", Setup::plain, {}},
        {"test-tls13-invalid-ciphers", Setup::plain, {}},
        {"test-tls13-keyshare-omitted", Setup::plain, {}},
        {"test-tls13-keyupdate", Setup::plain, {}},
        {"test-tls13-keyupdate-from-server", Setup::plain, {}},
        {"test-tls13-large-number-of-extensions", Setup::plain, {}},
        {"test-tls13-legacy-version", Setup::plain, {}},
        {"test-tls13-lengths", Setup::echo, {}},
        {"test-tls13-mlkem", Setup::plain, {"--kems", "x25519mlkem768"}},
        {"test-tls13-multiple-ccs-messages", Setup::plain, {}},
        {"test-tls13-no-unknown-groups", Setup::plain, {"--groups", "x25519,secp256r1,secp384r1,secp521r1,x448"}},
        {"test-tls13-nociphers", Setup::plain, {}},
        {"test-tls13-obsolete-curves", Setup::plain, {"--relaxed", "-a", "handshake_failure"}},
        {"test-tls13-pkcs-signature", Setup::plain, {}},
        {"test-tls13-record-layer-limits", Setup::plain, {}},
        {"test-tls13-record-padding", Setup::plain, {}},
        {"test-tls13-rsa-signatures", Setup::plain, {}},
        {"test-tls13-serverhello-random", Setup::plain, {}},
        {"test-tls13-session-resumption", Setup::plain, {"-d", "-M", "--tls1.2-cipher", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256", "--server-preferred-pke", "psk_dhe_ke"}},
        {"test-tls13-shuffled-extentions", Setup::plain, {}},
        {"test-tls13-signature-algorithms", Setup::plain, {}},
        {"test-tls13-symetric-ciphers", Setup::plain, {}},
        {"test-tls13-unencrypted-alert", Setup::plain, {}},
        {"test-tls13-unrecognised-groups", Setup::plain, {}},
        {"test-tls13-version-negotiation", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-tls13-zero-content-type", Setup::plain, {}},
        {"test-tls13-zero-length-data", Setup::plain, {}},
        {"test-truncating-of-client-hello", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-truncating-of-finished", Setup::plain, {}},
        {"test-unsupported-curve-fallback", Setup::plain, {}},
        {"test-version-numbers", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        {"test-x25519", Setup::plain, {}},
        {"test-zero-length-data", Setup::plain, {"-d", "-M", "-C", "TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256"}},
        };
        return s;
    }

    struct LeftOut {
        const char* name;
        const char* why;
    };

    // The scripts that cannot apply to this server, each with its reason
    constexpr const char* NoOld = "SSL 3.0, TLS 1.0 and 1.1: README rule 14, any peer of 1.1 or older refused with protocol_version";
    constexpr const char* NoRsaKex = "RSA key transport: README rule 14, no RSA key transport";
    constexpr const char* Timing = "a timing side channel measured by a packet capture (-i interface, root rights, hours)";
    constexpr const char* NoDhe = "finite-field DHE (RFC 7919, 1.2's DHE): README rule 14 (ECDHE alone), group.md";
    constexpr const char* NoCbc = "CBC suites and their MAC and padding: README rule 14, no CBC";
    constexpr const char* NoRenegotiation = "renegotiation: README rule 14, no renegotiation (the script needs one to succeed)";
    constexpr const char* NoCompression = "certificate compression (RFC 8879): not implemented, no page promises it";
    constexpr LeftOut left_out[] = {
        {"test-SSLv3-padding", NoOld},
        {"test-TLSv1_2-rejected-without-TLSv1_2", NoOld},
        {"test-bleichenbacher-workaround", NoRsaKex},
        {"test-invalid-rsa-key-exchange-messages", NoRsaKex},
        {"test-truncating-of-kRSA-client-key-exchange", NoRsaKex},
        {"test-bleichenbacher-timing-marvin", Timing},
        {"test-bleichenbacher-timing-pregenerate", Timing},
        {"test-lucky13", Timing},
        {"test-tls13-minerva", Timing},
        {"test-dhe-key-share-random", NoDhe},
        {"test-dhe-no-shared-secret-padding", NoDhe},
        {"test-dhe-rsa-key-exchange", NoDhe},
        {"test-dhe-rsa-key-exchange-signatures", NoDhe},
        {"test-dhe-rsa-key-exchange-with-bad-messages", NoDhe},
        {"test-ffdhe-expected-params", NoDhe},
        {"test-ffdhe-negotiation", NoDhe},
        {"test-tls13-ffdhe-groups", NoDhe},
        {"test-tls13-ffdhe-sanity", NoDhe},
        {"test-fuzzed-MAC", NoCbc},
        {"test-fuzzed-padding", NoCbc},
        {"test-fuzzed-plaintext", NoCbc},
        {"test-atypical-padding", NoCbc},
        {"test-cve-2016-2107", NoCbc},
        {"test-encrypt-then-mac", NoCbc},
        {"test-encrypt-then-mac-renegotiation", NoCbc},
        {"test-aesccm", "AES-CCM: README rule 14, not here: AES-CCM"},
        {"test-heartbeat", "the heartbeat extension (RFC 6520): not implemented, no page promises it"},
        {"test-dsa-in-certificate-verify", "DSA keys: not implemented (identity.md lists the kinds)"},
        {"test-dsa-sig-flexibility", "DSA keys: not implemented (identity.md lists the kinds)"},
        {"test-tls13-ecdhe-brainpool-curves", "the brainpool groups (RFC 8734): not implemented (group.md lists the groups)"},
        {"test-tls13-ecdsa-brainpool-in-certificate-verify", "brainpool ECDSA (RFC 8734): not implemented (README: the certificates of TLS)"},
        {"test-tls13-mldsa-in-certificate-verify", "ML-DSA in TLS: not implemented (README: the certificates of TLS)"},
        {"test-tls13-certificate-compression", NoCompression},
        {"test-tls13-client-certificate-compression", NoCompression},
        {"test-tls13-post-handshake-auth", "post-handshake client authentication (RFC 8446 section 4.6.2): not implemented, client_auth.md"},
        {"test-tls13-psk_dhe_ke", "external PSKs: README rule 13, resumption by session tickets alone"},
        {"test-tls13-psk_ke", "psk_ke (resumption without a key exchange): README rule 13, never the key exchange skipped"},
        {"test-tls13-rsapss-signatures", "RSASSA-PSS keys (id-RSASSA-PSS, rsa_pss_pss_*): not implemented, RSA keys are rsaEncryption"},
        {"test-interleaved-application-data-in-renegotiation", NoRenegotiation},
        {"test-interleaved-application-data-and-fragmented-handshakes-in-renegotiation", NoRenegotiation},
        {"test-renegotiation-changed-clienthello", NoRenegotiation},
        {"test-tls13-non-support", "a server without TLS 1.3: README rule 7, a server's max_version is tls13"},
        {"test-ecdsa-sig-flexibility", "does not run: the oracle stops at its start (NameError: name 'AutoEmptyExtension' is not defined)"},
    };

    // Why a failing conversation is not a defect
    enum class Kind {
        profile,      // the 1.2 profile of README rule 14 refuses what the conversation offers
        limit,        // a limit of the server, on its page
        difference,   // the server follows the RFC's or its page's word where the script expects another answer
        missing,      // a feature the server does not implement, on its page
        script,       // the script's own assumption about the server, which the RFC does not make
    };

    constexpr const char* KindName[] = {"profile", "limit", "difference", "missing", "script"};

    struct Decided {
        const char* script;
        const char* conversation;   // its name, or "*": every failing conversation of the script with this answer
        const char* received;       // a piece of the script's last error line
        Kind kind;
        const char* why;
    };

    // The reasons several rows share
    constexpr const char* Profile12 =
        "the conversation's hello is one the 1.2 profile refuses before the field it tests (CBC, RSA key transport or"
        " export suites, no extended master secret, no signature_algorithms or supported_groups): handshake_failure, "
        "README rule 14";
    constexpr const char* OldVersion =
        "a hello of TLS 1.1 or older: protocol_version, README rule 14";
    constexpr const char* OverLimit =
        "a handshake message over 64 KiB (Go's limit; the RFCs allow 2^24 - 1): illegal_parameter as soon as its "
        "header is read, README rule 21";
    constexpr const char* ResetOverMessage =
        "the server answers illegal_parameter at the message's header and closes over the rest of the message still "
        "unread, which the system answers with a reset that may reach the peer before the alert, README rule 21";
    constexpr const char* Ssl2Hello =
        "an SSL 2.0 compatible ClientHello, which RFC 8446 Appendix D.5 calls NOT RECOMMENDED to accept: "
        "unexpected_message, README rule 21";
    constexpr const char* NoTicket =
        "no NewSessionTicket where the script waits for one: one ticket, with the server's first write (RFC 8446 "
        "section 4.6.1: \"at any time after\" the client's Finished) and none to a hello without psk_dhe_ke (section "
        "4.2.9), README rule 13";
    constexpr const char* SecondHello =
        "the second ClientHello's other extensions are not compared with the first's (RFC 8446 section 4.1.2 binds "
        "the client; both hellos enter the transcript), README rule 21";
    constexpr const char* DropCcs =
        "a change_cipher_spec of the byte 1 in the handshake is dropped, any number of them (RFC 8446 section 5: "
        "\"MUST simply drop it\"), bounded by handshake_timeout, README rule 21";
    constexpr const char* EmptyShare =
        "an empty share: its key_exchange is <1..2^16-1> (RFC 8446 section 4.2.8), decode_error, README rule 21";
    constexpr const char* NoFfdhe =
        "the finite-field groups of RFC 7919, which the server does not speak (group.md): handshake_failure";

    // Every conversation that fails, decided: from the runs of this table
    // (a script that picks its sizes or its cases at random, a row "*" with
    // the answer that covers what it picks)
    const std::vector<Decided>& decided() {
        static const std::vector<Decided> d = {
            {"test-aes-gcm-nonces", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-alpn-negotiation", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-alpn-negotiation", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-certificate-malformed", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-certificate-verify-malformed-sig", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-chacha20", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-chacha20", "*", "received \"protocol_version\"", Kind::profile, OldVersion},
            {"test-client-compatibility", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-client-compatibility", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-client-compatibility", "*", "Alert(fatal, unexpected_message)", Kind::difference, Ssl2Hello},
            {"test-client-hello-max-size", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-client-hello-max-size", "*", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-client-hello-max-size", "*", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-clienthello-md5", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-downgrade-protection", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-downgrade-protection", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-ecdhe-padded-shared-secret", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-ecdhe-padded-shared-secret", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-ecdhe-rsa-key-exchange", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-ecdhe-rsa-key-share-random", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-ecdhe-rsa-key-share-random", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-ecdhe-rsa-key-share-random", "*", "Alert(fatal, unexpected_message)", Kind::difference, Ssl2Hello},
            {"test-ecdsa-in-certificate-verify", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-eddsa-in-certificate-verify", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-empty-extensions", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-export-ciphers-rejected", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-export-ciphers-rejected", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-extended-master-secret-extension", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-extended-master-secret-extension", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-extended-master-secret-extension", "EMS with session resume and SHA384 PRF", "Handshake(certificate)", Kind::missing,
             "resumption by session id: the server keeps no session-id cache (README rules 13 and 14), so the hello gets a full handshake"},
            {"test-extended-master-secret-extension-with-client-cert", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-extensions", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-extensions", "*", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-extensions", "*", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-fallback-scsv", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-fuzzed-finished", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-cipher-suites", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-client-hello", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-server-name-extension", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-server-name-extension", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-invalid-server-name-extension", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-invalid-server-name-extension", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-invalid-server-name-extension-resumption", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-server-name-extension-resumption", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-invalid-session-id", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-invalid-version", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-large-hello", "*", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-large-hello", "*", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-large-number-of-extensions", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-large-number-of-extensions", "16375 extensions", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-large-number-of-extensions", "16375 extensions", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-legacy-renegotiation", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-message-duplication", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-message-skipping", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-no-heartbeat", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-ocsp-stapling", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-openssl-3712", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-point-extension", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-point-extension", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-record-layer-fragmentation", "maximum size: max fragment - 65381B extension", "Alert(fatal, illegal_parameter)", Kind::limit,
             OverLimit},
            {"test-record-layer-fragmentation", "maximum size: max fragment - 65381B extension", "Unexpected closure from peer", Kind::limit,
             ResetOverMessage},
            {"test-record-size-limit", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-record-size-limit", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-record-size-limit", "*", "Server did not send any extensions", Kind::missing,
             "the server does not negotiate record_size_limit (RFC 8449 section 4: not negotiated, records of the protocol's size), README rule 21"},
            {"test-record-size-limit", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-record-size-limit", "*", "received \"handshake_failure\"", Kind::profile, Profile12},
            {"test-record-size-limit", "added extension in 2nd CH in HRR handshake", "Handshake(server_hello)", Kind::difference, SecondHello},
            {"test-record-size-limit", "modified extension in 2nd CH in HRR handshake", "Handshake(server_hello)", Kind::difference, SecondHello},
            {"test-record-size-limit", "removed extension in 2nd CH in HRR handshake", "Handshake(server_hello)", Kind::difference, SecondHello},
            {"test-renegotiation-disabled", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-renegotiation-disabled-client-cert", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-resumption-with-wrong-ciphers", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-rsa-pss-sigs-on-certificate-verify", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-rsa-sigs-on-certificate-verify", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-rsa-sigs-on-certificate-verify", "check sha1 w/sha384 PRF", "Alert(fatal, illegal_parameter)", Kind::difference,
             "a CertificateVerify of SHA-1: RFC 9155 section 5, \"it MUST abort the connection with an illegal_parameter alert\""},
            {"test-serverhello-random", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-serverhello-random", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-serverhello-random", "*", "Alert(fatal, unexpected_message)", Kind::difference, Ssl2Hello},
            {"test-session-ticket-resumption", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-sessionID-resumption", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-sig-algs", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-sig-algs-renegotiation-resumption", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-signature-algorithms", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-signature-algorithms", "duplicated 32740 non-rsa schemes", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-signature-algorithms", "duplicated 32740 non-rsa schemes", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-signature-algorithms", "tolerance 32758 methods with sig_alg_cert", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-signature-algorithms", "tolerance 32758 methods with sig_alg_cert", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-signature-algorithms", "tolerance max (32760) number of methods", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-signature-algorithms", "tolerance max (32760) number of methods", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-signature-algorithms", "tolerance max 32740 number of methods with sig_alg_cert", "Alert(fatal, illegal_parameter)", Kind::limit,
             OverLimit},
            {"test-signature-algorithms", "tolerance max 32740 number of methods with sig_alg_cert", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-ssl-death-alert", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-ssl-death-alert", "*", "Unexpected closure from peer", Kind::profile,
             "the hello offers only CBC suites, refused with handshake_failure (README rule 14); the client's warnings after it lie unread when the server closes, so the system resets the connection and the reset may reach the peer before the alert, README rule 21"},
            {"test-sslv2hello-protocol", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-sslv2hello-protocol", "SSLv2 Client Hello", "Alert(fatal, unexpected_message)", Kind::difference, Ssl2Hello},
            {"test-tls13-0rtt-garbage", "*", "Alert(fatal, handshake_failure)", Kind::profile,
             "the conversation downgrades to a 1.2 hello the profile refuses (CBC suites): handshake_failure, README rule 14"},
            {"test-tls13-connection-abort", "*", "ApplicationData(len=85)", Kind::difference, NoTicket},
            {"test-tls13-count-tickets", "count NewSessionTickets", "Timeout when waiting for peer message", Kind::difference, NoTicket},
            {"test-tls13-crfg-curves", "empty x25519 key share", "received \"decode_error\"", Kind::difference, EmptyShare},
            {"test-tls13-crfg-curves", "empty x448 key share", "received \"decode_error\"", Kind::difference, EmptyShare},
            {"test-tls13-dhe-shared-secret-padding", "*", "Alert(fatal, handshake_failure)", Kind::missing, NoFfdhe},
            {"test-tls13-ecdsa-support", "*", "Alert(fatal, handshake_failure)", Kind::missing,
             "the brainpool schemes of RFC 8734, which the server does not speak (README rule 21): no certificate of a scheme the client takes, handshake_failure"},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 131072", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 131072", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 196608", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 196608", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 16777183", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_128_GCM_SHA256, pad_byte 0, pad_left 0, pad_right 16777183", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 131072", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 131072", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 196608", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 196608", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 16777167", "Alert(fatal, illegal_parameter)",
             Kind::limit, OverLimit},
            {"test-tls13-finished", "padding - cipher TLS_AES_256_GCM_SHA384, pad_byte 0, pad_left 0, pad_right 16777167", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-tls13-keyupdate-from-server", "post-handshake KeyUpdate msg from server", "ApplicationData(len=85)", Kind::difference, NoTicket},
            {"test-tls13-multiple-ccs-messages", "CH and multiple CCS Messages in one TCP packet", "Timeout when waiting for peer message", Kind::difference,
             DropCcs},
            {"test-tls13-multiple-ccs-messages", "multiple CCS Messages in one TCP packet", "Timeout when waiting for peer message", Kind::difference,
             DropCcs},
            {"test-tls13-multiple-ccs-messages", "second CCS before client finished", "Timeout when waiting for peer message", Kind::difference,
             DropCcs},
            {"test-tls13-no-unknown-groups", "long list of unknown (between 4358 and 4613)", "Handshake(server_hello, hello_retry_request)", Kind::script,
             "the script's range of unknown groups holds 4588, X25519MLKEM768, which the server speaks: it asks for its share with a HelloRetryRequest"},
            {"test-tls13-serverhello-random", "*", "Alert(fatal, handshake_failure)", Kind::missing, NoFfdhe},
            {"test-tls13-session-resumption", "session resumption - PSK_ONLY", "ApplicationData(len=85)", Kind::difference, NoTicket},
            {"test-tls13-shuffled-extentions", "*", "Handshake(server_hello)", Kind::difference, SecondHello},
            {"test-tls13-signature-algorithms", "*", "Alert(fatal, illegal_parameter)", Kind::limit, OverLimit},
            {"test-tls13-symetric-ciphers", "*", "Alert(fatal, handshake_failure)", Kind::missing,
             "the AES-CCM suites of 1.3, which the server does not speak (cipher.md): handshake_failure"},
            {"test-tls13-unrecognised-groups", "*", "Alert(fatal, handshake_failure)", Kind::missing,
             "the finite-field groups of RFC 7919 (ffdhe2048), which the server does not speak (group.md): no group in common, handshake_failure"},
            // "*": the conversation fails in some runs and passes in others
            // against the same server; the answer is the same each time
            {"test-tls13-version-negotiation", "*", "Alert(fatal, protocol_version)", Kind::profile, OldVersion},
            {"test-truncating-of-client-hello", "big pad: 65536 of \"0\" byte padding", "received \"illegal_parameter\"", Kind::limit, OverLimit},
            {"test-truncating-of-client-hello", "big pad: 65536 of \"0\" byte padding", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-truncating-of-client-hello", "huge pad: 131584 of \"0\" byte padding", "received \"illegal_parameter\"", Kind::limit, OverLimit},
            {"test-truncating-of-client-hello", "huge pad: 131584 of \"0\" byte padding", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-truncating-of-client-hello", "max pad: 16777017 of \"0\" byte padding", "received \"illegal_parameter\"", Kind::limit, OverLimit},
            {"test-truncating-of-client-hello", "max pad: 16777017 of \"0\" byte padding", "Unexpected closure from peer", Kind::limit, ResetOverMessage},
            {"test-truncating-of-finished", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-unsupported-curve-fallback", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
            {"test-x25519", "*", "Alert(fatal, handshake_failure)", Kind::profile, Profile12},
        };
        return d;
    }

    // --- the oracle ----------------------------------------------------------

    std::string oracle_dir() {
        if (const char* e = std::getenv("SGCL_TLSFUZZER"); e != nullptr && *e != '\0') {
            return e;
        }
        const char* home = std::getenv("HOME");
        return std::string(home ? home : "") + "/Programming/oracles/tlsfuzzer";
    }

    // The unpacked oracle: the paths python is given and the scripts' directory
    struct Oracle {
        std::string why_not;   // empty: ready
        std::string dropped;   // a step of the unpacking the cap ended: a failure, not a skip
        std::string paths;     // ':'-separated
        std::string scripts;
        std::string dir;       // the working directory of the scripts
    };

    std::string archive(const std::string& dir, const std::string& prefix) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            const std::string n = e.path().filename().string();
            if (n.rfind(prefix, 0) == 0 && n.size() > 7 && n.compare(n.size() - 7, 7, ".tar.gz") == 0) {
                return n;
            }
        }
        return "";
    }

    std::string python() {
        return ::access("/opt/homebrew/bin/python3", X_OK) == 0 ? "/opt/homebrew/bin/python3" : "/usr/bin/python3";
    }

    Oracle unpack() {
        Oracle o;
        const std::string from = oracle_dir();
        // each archive and the directory in it that python imports from
        const char* names[][2] = {{"tlsfuzzer-", ""}, {"tlslite-ng-", ""}, {"python-ecdsa-", "/src"}, {"six-", ""}, {"kyber_py-", "/src"}};
        std::string found[5];
        for (int i = 0; i < 5; ++i) {
            found[i] = archive(from, names[i][0]);
            if (found[i].empty()) {
                o.why_not = "no " + std::string(names[i][0]) + "*.tar.gz in " + from;
                return o;
            }
        }
        if (::access(python().c_str(), X_OK) != 0 || ::access("/usr/bin/perl", X_OK) != 0 || ::access("/usr/bin/tar", X_OK) != 0) {
            o.why_not = "no python3, perl or tar";
            return o;
        }
        o.dir = sgcl_test::scratch_dir("sgcl_tlsfuzzer").string();
        for (int i = 0; i < 5; ++i) {
            // tar under a cap of 120 s (tests/common/capped_run.h), a net
            // for an extraction of a few hundred kilobytes; one the cap
            // ended is a failure of the run, never a skip
            sgcl::vector<sgcl::string> t;
            for (const std::string& w : sgcl_test::capped_arguments(120)) {
                t.push_back(sgcl::string(w));
            }
            for (const std::string& w : {std::string("/usr/bin/tar"), std::string("xzf"), from + "/" + found[i], std::string("-C"), o.dir}) {
                t.push_back(sgcl::string(w));
            }
            io::command tar(sgcl::string(sgcl_test::capped_perl()), std::move(t));
            if (!tar.run()) {
                if (tar.state && tar.state->exit_code() == 128 + 9) {
                    o.dropped = "a dropped query: tar past its cap of 120 s";
                }
                o.why_not = "tar xzf " + found[i] + " failed";
                return o;
            }
            o.paths += (i ? ":" : "") + o.dir + "/" + found[i].substr(0, found[i].size() - 7) + names[i][1];
        }
        o.scripts = o.dir + "/" + found[0].substr(0, found[0].size() - 7) + "/scripts";
        return o;
    }

    const Oracle& oracle() {
        static const Oracle o = unpack();
        return o;
    }

    // The launcher: the oracle's directories put first on sys.path of an
    // isolated interpreter, then the script run as __main__ with its arguments
    constexpr const char* Launcher =
        "import runpy, sys\n"
        "sys.path[:0] = sys.argv[1].split(':')\n"
        "script = sys.argv[2]\n"
        "sys.argv = sys.argv[2:]\n"
        "runpy.run_path(script, run_name='__main__')\n";

    // --- the server under test -------------------------------------------

    // What the server saw: its handshakes' failures, the connections alive
    struct Log {
        std::mutex lock;
        std::vector<std::string> lines;
        std::atomic<int> alive{0};
        std::atomic<long> connections{0};
        bool echo = false;

        void add(const std::string& s) {
            std::lock_guard g(lock);
            if (echo) {
                std::fprintf(stderr, "[server] %s\n", s.c_str());
            }
            lines.push_back(s);
        }
    };

    constexpr std::string_view Response = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 20\r\n\r\nsgcl tls server ok\r\n";

    async::task<> answer(net::connection raw, tls::config c, bool echo, Log* log) {
        const std::string peer = text(raw.remote_endpoint().to_string());
        auto r = co_await tls::async_server(raw, c);
        if (!r) {
            log->add(peer + " handshake: " + text(r.error().message()));
            --log->alive;
            co_return;
        }
        net::connection t = *r;
        t.set_deadline(sgcl::clock::now() + 20 * sgcl::second);
        std::string request;
        sgcl::vector<sgcl::byte> buf;
        buf.resize(16384);
        bool whole = false;
        while (!whole && request.size() < 65536) {
            auto n = co_await t.async_read(buf.as_slice());
            if (!n) {
                log->add(peer + " read: " + text(n.error().message()));
                break;
            }
            if (*n == 0) {
                break;
            }
            if (echo) {
                // what came, back as it came, until the peer's end
                auto w = co_await t.async_write(sgcl::slice<const sgcl::byte>(buf.as_slice().first(*n)));
                if (!w) {
                    log->add(peer + " write: " + text(w.error().message()));
                    break;
                }
                continue;
            }
            request.append(reinterpret_cast<const char*>(buf.data()), *n);
            whole = request.find("\r\n\r\n") != std::string::npos || request.find("\n\n") != std::string::npos;
        }
        if (whole) {
            auto w = co_await t.async_write(sgcl::string(Response));
            if (!w) {
                log->add(peer + " write: " + text(w.error().message()));
            }
        }
        (void)co_await t.async_close();
        --log->alive;
    }

    async::task<> serve(net::listener l, tls::config c, bool echo, Log* log) {
        for (;;) {
            auto a = co_await l.async_accept();
            if (!a) {
                co_return;
            }
            ++log->alive;
            ++log->connections;
            async::spawn(answer(*a, c, echo, log)).detach();
        }
    }

    tls::identity identity_of(const std::string& name) {
        return tls::identity(sgcl::string(slurp(testdata(name + ".pem"))), sgcl::string(slurp(testdata(name + ".key"))).as_span());
    }

    tls::config config_of(Setup s) {
        tls::config c;
        switch (s) {
            case Setup::eddsa:
                c.identities = {identity_of("ed25519"), identity_of("ed448")};
                break;
            case Setup::ecdsa:
                c.identities = {identity_of("ecdsa"), identity_of("p384"), identity_of("p521")};
                break;
            default:
                c.identities = {identity_of("rsa"), identity_of("ecdsa"), identity_of("p384"), identity_of("p521"), identity_of("ed25519"), identity_of("ed448")};
                break;
        }
        c.groups = {tls::group::x25519_mlkem768, tls::group::x25519, tls::group::secp256r1, tls::group::secp384r1, tls::group::secp521r1, tls::group::x448};
        c.max_handshakes = 0;
        c.max_handshakes_per_address = 0;
        if (s == Setup::client_requested) {
            c.client_auth = tls::client_auth::request;
            c.client_roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        }
        return c;
    }

    // A server of one setup on the loopback, ended with its scope
    struct Server {
        Log log;
        net::listener l;
        async::task<> serving;

        explicit Server(Setup s, uint16_t port = 0) {
            l = net::tcp::listen(sgcl::string("127.0.0.1:" + std::to_string(port))).value();
            serving = async::spawn(serve(l, config_of(s), s == Setup::echo, &log));
        }

        uint16_t port() const {
            return l.local_endpoint().port();
        }

        // Every connection taken ended (a net of 60 s: a connection's own
        // deadline ends it within 20 s)
        bool settle() {
            for (int i = 0; i < 6000 && log.alive.load() != 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return log.alive.load() == 0;
        }

        ~Server() {
            (void)l.close();
            serving.wait();
            (void)settle();
        }
    };

    // --- a script's run ----------------------------------------------------

    struct Conversation {
        std::string name;
        bool ok = false;
        std::string error;   // the last error line of a failure (its AssertionError)
    };

    // A row's result: plain data, written by the thread that ran it
    struct Result {
        int status = -1;
        bool through = false;   // the script reached its summary
        int failed = -1;        // the summary's FAIL and XPASS
        int alive = 0;          // connections the server had not ended after it
        long connections = 0;
        double seconds = 0;
        std::string output;
        std::vector<Conversation> conversations;
    };

    bool is_error_line(const std::string& l) {
        static const std::regex e(R"(^[A-Za-z_.]*(Error|Exception)[A-Za-z_.]*(: .*)?$)");
        return std::regex_match(l, e);
    }

    // The conversations of a script's output: "name ...", then "OK" or the
    // traceback of a failure, whose last error line is kept. Which failed is
    // the summary's word: its lists FAILED (a failure) and XPASSED (a
    // conversation the script marked as expected to fail that passed), a
    // name a line after a tab, quoted as python quotes it; a conversation the
    // script expected to fail and that failed (XFAIL) is a pass
    std::vector<Conversation> parse(const std::string& out) {
        static const std::regex repeated(R"re(^"(.*)" repeat \d+$)re");
        std::vector<Conversation> r;
        std::vector<std::string> failed;
        std::istringstream in(out);
        std::string line;
        bool open = false;
        bool listing = false;
        while (std::getline(in, line)) {
            if (line == "FAILED:" || line == "XPASSED:") {
                listing = true;
                continue;
            }
            if (listing) {
                if (line.empty() || line[0] != '\t') {
                    listing = line.empty() ? listing : false;
                    continue;
                }
                std::string name = line.substr(1);
                if (name.size() >= 2 && (name[0] == '\'' || name[0] == '"') && name.back() == name[0]) {
                    name = name.substr(1, name.size() - 2);
                }
                failed.push_back(name);
                continue;
            }
            if (line.size() > 3 && line[0] != ' ' && line[0] != '\t' && line.compare(line.size() - 3, 3, "...") == 0) {
                std::string name = line.substr(0, line.size() - 3);
                while (!name.empty() && name.back() == ' ') {
                    name.pop_back();
                }
                // a conversation run more than once prints as "name" repeat N;
                // the summary names it bare
                if (std::smatch m; std::regex_match(name, m, repeated)) {
                    name = m[1];
                }
                r.push_back({name, true, ""});
                open = true;
                continue;
            }
            if (!open) {
                continue;
            }
            if (line == "OK") {
                open = false;
            } else if (is_error_line(line)) {
                r.back().error = line;
            } else if (line == "Test end" || line.rfind("====", 0) == 0) {
                open = false;
            }
        }
        for (const std::string& name : failed) {
            auto c = std::find_if(r.begin(), r.end(), [&](const Conversation& x) { return x.ok && x.name == name; });
            if (c != r.end()) {
                c->ok = false;
            } else {
                r.push_back({name, false, "(no conversation of this name in the output)"});
            }
        }
        return r;
    }

    std::string expand(const char* arg) {
        std::string s = arg;
        const std::string key = "{testdata}";
        for (size_t at; (at = s.find(key)) != std::string::npos;) {
            s.replace(at, key.size(), testdata(""));
        }
        return s;
    }

    constexpr int CapSeconds = 1200;

    Result run_script(const Script& script, size_t row, uint16_t port) {
        Result run;
        const Oracle& o = oracle();
        const std::string log = o.dir + "/" + script.name + "." + std::to_string(row) + ".log";
        // under a time cap (tests/common/capped_run.h): at the cap the script's
        // process group is killed, the status 137
        sgcl::vector<sgcl::string> a;
        for (const std::string& w : sgcl_test::capped_arguments(CapSeconds)) {
            a.push_back(sgcl::string(w));
        }
        for (const std::string& w : {python(), std::string("-I"), std::string("-S"), std::string("-B"), std::string("-c"), std::string(Launcher), std::string(o.paths),
                                     o.scripts + "/" + script.name + ".py", std::string("-h"), std::string("127.0.0.1"), std::string("-p"), std::to_string(port)}) {
            a.push_back(sgcl::string(w));
        }
        for (const char* s : script.args) {
            a.push_back(sgcl::string(expand(s)));
        }
        io::command cmd(sgcl::string(sgcl_test::capped_perl()), std::move(a));
        cmd.dir = sgcl::string(o.dir);
        auto f = io::create(sgcl::string(log));
        if (!f) {
            run.output = "cannot create " + log;
            return run;
        }
        cmd.out = *f;
        cmd.err = *f;
        (void)cmd.run();   // its status is read below
        (void)f->close();
        run.status = cmd.state ? cmd.state->exit_code() : -1;
        run.output = slurp(log);
        run.conversations = parse(run.output);
        run.through = run.output.find("\nTest end\n") != std::string::npos;
        std::smatch m, x;
        if (std::regex_search(run.output, m, std::regex(R"(\nFAIL: (\d+)\n)")) && std::regex_search(run.output, x, std::regex(R"(\nXPASS: (\d+)\n)"))) {
            run.failed = std::stoi(m[1]) + std::stoi(x[1]);
        }
        return run;
    }

    Result run_row(size_t row) {
        const Script& script = scripts()[row];
        const auto started = std::chrono::steady_clock::now();
        Result r;
        {
            Server server(script.setup);
            r = run_script(script, row, server.port());
            (void)server.settle();
            r.alive = server.log.alive.load();
            r.connections = server.log.connections.load();
        }
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        return r;
    }

    std::string escaped(const std::string& s) {
        std::string o;
        for (char ch : s) {
            if (ch == '"' || ch == '\\') {
                o += '\\';
            }
            o += ch;
        }
        return o;
    }

    long peak_rss_mb() {
        struct rusage u{};
        ::getrusage(RUSAGE_SELF, &u);
        return long(u.ru_maxrss / (1024 * 1024));   // bytes on macOS
    }

    size_t live_objects() {
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        return sgcl::collector::get_live_object_count();
    }

    // Every script of the archive in one table and one only; every row of
    // `decided` names a script that is run and says why
    int check_tables(const Oracle& o) {
        int errors = 0;
        std::set<std::string> run, out;
        std::set<std::string> rows;
        for (const Script& s : scripts()) {
            run.insert(s.name);
            std::string key = s.name + std::to_string(int(s.setup));
            for (const char* a : s.args) {
                key += std::string(" ") + a;
            }
            if (!rows.insert(key).second) {
                std::printf("TABLE: a row of %s twice\n", s.name);
                ++errors;
            }
        }
        for (const LeftOut& l : left_out) {
            if (!out.insert(l.name).second || run.count(l.name) != 0) {
                std::printf("TABLE: %s left out twice or also run\n", l.name);
                ++errors;
            }
        }
        size_t archive = 0;
        for (const auto& e : std::filesystem::directory_iterator(o.scripts)) {
            const std::string n = e.path().filename().string();
            if (n.rfind("test-", 0) == 0 && n.size() > 3 && n.compare(n.size() - 3, 3, ".py") == 0) {
                ++archive;
                const std::string name = n.substr(0, n.size() - 3);
                if (run.count(name) + out.count(name) != 1) {
                    std::printf("TABLE: %s is in no table\n", name.c_str());
                    ++errors;
                }
            }
        }
        if (archive != run.size() + out.size()) {
            std::printf("TABLE: %zu scripts in the archive, %zu run and %zu left out\n", archive, run.size(), out.size());
            ++errors;
        }
        for (const Decided& d : decided()) {
            if (run.count(d.script) != 1 || std::string_view(d.why).empty()) {
                std::printf("TABLE: decided row of %s (%s) names no script run or gives no reason\n", d.script, d.conversation);
                ++errors;
            }
        }
        return errors;
    }

    int serve_only(uint16_t port, int seconds) {
        Server plain(Setup::plain, port), requested(Setup::client_requested, uint16_t(port + 1)), eddsa(Setup::eddsa, uint16_t(port + 2)),
            ecdsa(Setup::ecdsa, uint16_t(port + 3)), echo(Setup::echo, uint16_t(port + 4));
        for (Server* x : {&plain, &requested, &eddsa, &ecdsa, &echo}) {
            x->log.echo = true;
        }
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        return 0;
    }
}

int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--serve") {
        return serve_only(uint16_t(std::atoi(argv[2])), std::atoi(argv[3]));
    }
    const Oracle& o = oracle();
    if (!o.dropped.empty()) {
        std::printf("FAILED: %s\n", o.dropped.c_str());
        return 1;
    }
    if (!o.why_not.empty()) {
        std::printf("skipped: %s\n", o.why_not.c_str());
        return 77;
    }
    int errors = check_tables(o);
    std::set<std::string> only(argv + 1, argv + argc);
    std::vector<size_t> rows;
    for (size_t i = 0; i < scripts().size(); ++i) {
        if (only.empty() || only.count(scripts()[i].name) != 0) {
            rows.push_back(i);
        }
    }
    int jobs = 6;
    if (const char* j = std::getenv("SGCL_TLSFUZZER_JOBS"); j != nullptr && std::atoi(j) > 0) {
        jobs = std::atoi(j);
    }
    const auto started = std::chrono::steady_clock::now();
    sgcl_test::warm_the_runtime();
    const int descriptors_before = open_descriptors();
    // the first row alone: what a first handshake makes once (tables,
    // caches) is made before the objects are counted
    std::vector<Result> results(scripts().size());
    size_t first = 0;
    if (!rows.empty()) {
        results[rows[0]] = run_row(rows[0]);
        first = 1;
    }
    const size_t objects_before = live_objects();
    std::atomic<size_t> next{first};
    std::mutex print;
    auto work = [&] {
        for (size_t k; (k = next.fetch_add(1)) < rows.size();) {
            results[rows[k]] = run_row(rows[k]);
            std::lock_guard g(print);
            std::printf("[run] %s (row %zu): %.1f s\n", scripts()[rows[k]].name, rows[k], results[rows[k]].seconds);
            std::fflush(stdout);
        }
    };
    {
        std::vector<sgcl::thread> threads;
        for (int i = 0; i < jobs; ++i) {
            threads.emplace_back(work);
        }
        for (auto& t : threads) {
            t.join();
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

    // the conversations against the table
    std::vector<int> used(decided().size(), 0);
    std::map<std::string, int> undecided;   // the row to paste, and how many conversations it covers
    int by_kind[5] = {};
    long conversations = 0, failing = 0, connections = 0;
    for (size_t i : rows) {
        const Script& s = scripts()[i];
        const Result& r = results[i];
        connections += r.connections;
        if (!r.through) {
            std::printf("SCRIPT: %s (row %zu) did not reach its summary (status %d), the last of its output:\n%s\n", s.name, i, r.status,
                        r.output.substr(r.output.size() > 3000 ? r.output.size() - 3000 : 0).c_str());
            ++errors;
        }
        if (r.alive != 0) {
            std::printf("LEAK: %s left %d connections open\n", s.name, r.alive);
            ++errors;
        }
        int failed = 0;
        for (const Conversation& c : r.conversations) {
            ++conversations;
            if (c.ok) {
                continue;
            }
            ++failed;
            bool found = false;
            for (size_t d = 0; d < decided().size() && !found; ++d) {
                const Decided& x = decided()[d];
                if (std::string_view(x.script) == s.name && (std::string_view(x.conversation) == "*" || x.conversation == c.name) &&
                    c.error.find(x.received) != std::string::npos) {
                    ++used[d];
                    ++by_kind[int(x.kind)];
                    found = true;
                }
            }
            if (!found) {
                ++undecided["            {\"" + std::string(s.name) + "\", \"" + escaped(c.name) + "\", \"" + escaped(c.error) + "\", Kind::difference, \"\"},"];
            }
        }
        failing += failed;
        if (r.through && failed != r.failed) {
            std::printf("SCRIPT: %s: %d failing conversations read, its summary says %d\n", s.name, failed, r.failed);
            ++errors;
        }
        std::printf("[tlsfuzzer] %s: %zu conversations, %d failing, %ld connections, %.1f s\n", s.name, r.conversations.size(), failed, r.connections, r.seconds);
    }
    for (const auto& [row, n] : undecided) {
        std::printf("UNDECIDED (%d): %s\n", n, row.c_str());
        errors += n;
    }
    // a conversation of its own rows that matched nothing is stale (a row
    // "*" may not meet a script that picks its cases at random; of two rows
    // of one conversation, its two answers, either may meet it)
    for (size_t d = 0; d < decided().size(); ++d) {
        const Decided& x = decided()[d];
        bool met = used[d] != 0;
        for (size_t e = 0; e < decided().size() && !met; ++e) {
            met = used[e] != 0 && std::string_view(decided()[e].script) == x.script && std::string_view(decided()[e].conversation) == x.conversation;
        }
        if (!met && std::string_view(x.conversation) != "*" && (only.empty() || only.count(x.script) != 0)) {
            std::printf("STALE: the decided row %s / %s / %s matches nothing\n", x.script, x.conversation, x.received);
            ++errors;
        }
    }

    // the process after the suite: its descriptors and its managed objects
    int descriptors_after = open_descriptors();
    for (int i = 0; i < 3000 && descriptors_after > descriptors_before; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        descriptors_after = open_descriptors();
    }
    if (descriptors_after > descriptors_before) {
        std::printf("LEAK: %d descriptors before the suite, %d after\n", descriptors_before, descriptors_after);
        ++errors;
    }
    const size_t objects_after = live_objects();
    const long grown = long(objects_after) - long(objects_before);
    if (grown * 4 > conversations && conversations > 100) {
        std::printf("LEAK: %zu managed objects after the first script, %zu after the suite, for %ld conversations\n", objects_before, objects_after, conversations);
        ++errors;
    }
    std::printf("SUMMARY: %zu rows, %ld conversations, %ld connections, %ld failing:", rows.size(), conversations, connections, failing);
    for (int k = 0; k < 5; ++k) {
        std::printf(" %s %d,", KindName[k], by_kind[k]);
    }
    std::printf(" undecided %zu rows\n", undecided.size());
    std::printf("SUMMARY: wall %.0f s at %d scripts at once, peak RSS %ld MB, descriptors %d -> %d, managed objects %zu -> %zu\n", seconds, jobs, peak_rss_mb(),
                descriptors_before, descriptors_after, objects_before, objects_after);
    std::printf("%s\n", errors == 0 ? "PASSED" : "FAILED");
    return errors == 0 ? 0 : 1;
}
