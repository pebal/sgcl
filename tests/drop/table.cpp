//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's one table (tests/drop/row.h): a row per type of the
// list tools/drop_unclosed.py makes from the public headers, in the order of
// the names. `python3 -I tools/drop_unclosed.py --check` fails while a
// listed type has no row here, or a row names a type no longer listed.
#include <tests/drop/left.h>
#include <tests/drop/makers.h>

namespace drop {
    using namespace drop_makers;

    namespace {
        // The reason of a row whose maker makes no path back: the object
        // keeps no value and no callable of the program's in the form the
        // row makes it, so its state reaches its own resources alone
        constexpr const char* keeps_nothing = "the object keeps no value or callable of the program's in the form made: "
                                              "its state reaches its own resources alone";

        // The clients whose library task holds their state until close()
        // (DESIGN 1275, the coordinator's decision by DESIGN 1238: Go's
        // net/rpc keeps a client whose goroutine reads its connection just
        // as reachable, so no defect): a task the library starts itself on
        // the reactor holds the state strongly, so a handle dropped unclosed
        // keeps its connection. The type's page does not say so yet
        constexpr const char* amqp_reader = "the connection's reader, flusher, heartbeat and watch tasks "
                                            "(src/net/amqp/client.cpp:1730-1736) hold AmqpConnState until close(); "
                                            "the type's page does not say so yet: its socket and the broker's";
        constexpr const char* dtls_listen = "listen_loop (src/net/dtls.cpp:1283) holds DtlsListenerState until "
                                            "close(); the type's page does not say so yet: its socket";
        constexpr const char* jsonrpc_reader = "rpc_read_loop (src/net/jsonrpc/peer.cpp:350) holds RpcPeerState "
                                               "until close(); the type's page does not say so yet: both peers of "
                                               "the pair";
        constexpr const char* mqtt_reader = "mqtt_read_loop and mqtt_keep_alive (src/net/mqtt/client.cpp:604-606) "
                                            "hold the client's state until close(); the type's page does not say so "
                                            "yet: its socket and the broker's, and its two armed timers";
        constexpr const char* nats_reader = "nats_read_loop, nats_flusher, nats_request_watch (DESIGN 1427) and "
                                            "nats_pinger (src/net/nats/client.cpp:1352-1356) hold NatsState until "
                                            "close(); the type's page does not say so yet: its socket and the "
                                            "server's";
        constexpr const char* sftp_reader = "read_loop (src/net/sftp/client.cpp:505) holds the client's state until "
                                            "close(); the type's page does not say so yet: its ssh connection and "
                                            "the server's session (and the server's file with a file open)";
        constexpr const char* ssh_reader = "_read_loop and _keepalive (src/net/ssh/detail/conn.h:582-584) hold "
                                           "SshConn until close(); the type's page does not say so yet: its socket "
                                           "and the server's";
        // Left by the type's page
        constexpr const char* dtls_reader = "by its page (docs/sgcl/net/dtls/connection/README.md:37): \"The "
                                            "association's tasks keep it alive while it runs: a handle dropped "
                                            "without close does not end it\" (read_socket and pump, "
                                            "src/net/dtls.cpp:509-510): its socket";
        constexpr const char* grpc_stream = "by its page (docs/sgcl/net/grpc/client_call/README.md:30): a call "
                                            "dropped unfinished runs to its end, held until finish or cancel; the "
                                            "HTTP/2 connection's reader (src/net/http/detail/h2/transport.h:404) "
                                            "keeps the connection while the stream is open: both ends";
        // The one defect: the page promises the sweep closes the server
        constexpr const char* test_server_cycle = "DEFECT (the cycle case): the serving task test_server starts "
                                                  "(src/net/http/test.cpp:169-171) holds the server's routes, so a "
                                                  "handler of the program's that reaches the test_server keeps it for "
                                                  "good and its destructor, which ends the serving, never runs, "
                                                  "against its page (docs/sgcl/net/http/test_server/README.md:40-42) "
                                                  "and RULES 11.10: the handler and the test_server left";
        constexpr const char* handler_waits = "kept by the server the program serves (async_serve, RULES 3.10), "
                                              "whose connection waits for the program's handler, which never "
                                              "returns: the connection's two ends";
        // A server served by a task the program started (async_serve)
        // runs until close(): a started task runs to its end (RULES 3.10)
        // The channels a function hands out, fed by what the library started
        // for them: left by their pages
        constexpr const char* tick_timer = "by its page (docs/sgcl/async/tick.md:21, 37): the ticks go on until the "
                                           "program closes the channel, whose state lives as long as something "
                                           "holds it, the timer included: the timer and the channel";
        constexpr const char* signal_registration = "by its page (docs/sgcl/async/signals.md:27-28): the channel is "
                                                    "held by the registration, wherever the handle went, until "
                                                    "reset_signals or ignore_signals: the channel";
        // ... and where the page says nothing of a channel dropped open (it
        // ends at the stop or the program's close): the coordinator's list
        constexpr const char* watch_open = "UNDECIDED: docs/sgcl/io/watch.md:33-34 ends the watch at the stop or the "
                                           "channel's close, and says nothing of a channel dropped open: the watch's "
                                           "system resources and its task";
        constexpr const char* size_changes_open = "UNDECIDED: docs/sgcl/io/size_changes.md:17-19 ends it at the stop "
                                                  "or the first change after the close, and says nothing of a channel "
                                                  "dropped open: the signal's wait and its task";
        constexpr const char* watch_health_open = "UNDECIDED: docs/sgcl/net/grpc/watch_health.md:15-17 ends the watch "
                                                  "at the stop, the server gone, an error or the channel's close, and "
                                                  "says nothing of a channel dropped open: the Watch call and its "
                                                  "connection";
        constexpr const char* serve_task = "kept by the serving task the program started (async_serve), which runs "
                                           "until close(), as a dropped started task runs to its end (RULES 3.10)";
    }

    const std::vector<row>& table() {
        static const std::vector<row> rows = {
            DROP_ROW("async::broadcast", .make = async_broadcast),
            DROP_ROW("async::channel", .make = async_channel),
            DROP_ROW("async::debounce", .make = async_debounce),
            DROP_ROW("async::delay_queue", .make = async_delay_queue),
            DROP_ROW("async::executor", .make = async_executor),
            DROP_ROW("async::generator", .make = async_generator),
            DROP_ROW("async::pool", .make = async_pool),
            DROP_ROW("async::rate_limiter::reservation", .make = async_rate_limiter_reservation, .no_cycle = keeps_nothing),
            DROP_ROW("async::signals", .make = async_signals, .no_cycle = keeps_nothing, .alive = signal_registration, .alive_modes = drop::all_modes, .left = {left::async_signals_dropped, left::async_signals_garbage, left::async_signals_cycle}),
            DROP_ROW("async::supervisor", .make = async_supervisor),
            DROP_ROW("async::task", .make = async_task),
            DROP_ROW("async::task_group", .make = async_task_group),
            DROP_ROW("async::throttle", .make = async_throttle),
            DROP_ROW("async::tick", .make = async_tick, .no_cycle = keeps_nothing, .alive = tick_timer, .alive_modes = drop::all_modes, .left = {left::async_tick_dropped, left::async_tick_garbage, left::async_tick_cycle}, .timers_are_its_resource = true),
            DROP_ROW("async::watch", .make = async_watch),
            DROP_ROW("compress::brotli::reader", .make = compress_brotli_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::brotli::writer", .make = compress_brotli_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::bzip2::reader", .make = compress_bzip2_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::bzip2::writer", .make = compress_bzip2_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::flate::reader", .make = compress_flate_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::flate::writer", .make = compress_flate_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::gzip::reader", .make = compress_gzip_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::gzip::writer", .make = compress_gzip_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lz4::reader", .make = compress_lz4_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lz4::writer", .make = compress_lz4_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lzma::reader", .make = compress_lzma_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lzma::writer", .make = compress_lzma_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lzw::reader", .make = compress_lzw_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::lzw::writer", .make = compress_lzw_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::sevenzip::archive", .make = compress_sevenzip_archive, .no_cycle = keeps_nothing),
            DROP_ROW("compress::sevenzip::writer", .make = compress_sevenzip_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::snappy::reader", .make = compress_snappy_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::snappy::writer", .make = compress_snappy_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::tar::reader", .make = compress_tar_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::tar::writer", .make = compress_tar_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::xz::reader", .make = compress_xz_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::xz::writer", .make = compress_xz_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zip::archive", .make = compress_zip_archive, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zip::writer", .make = compress_zip_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zlib::reader", .make = compress_zlib_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zlib::writer", .make = compress_zlib_writer, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zstd::reader", .make = compress_zstd_reader, .no_cycle = keeps_nothing),
            DROP_ROW("compress::zstd::writer", .make = compress_zstd_writer, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::age::reader", .make = crypto_age_reader, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::age::writer", .make = crypto_age_writer, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::ed25519::private_key", .make = crypto_ed25519_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::ed448::private_key", .make = crypto_ed448_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::hpke::private_key", .make = crypto_hpke_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::jose::jwk", .make = crypto_jose_jwk, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::jose::jwk_set", .make = crypto_jose_jwk_set, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::mldsa44::private_key", .make = crypto_mldsa44_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::mldsa65::private_key", .make = crypto_mldsa65_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::mldsa87::private_key", .make = crypto_mldsa87_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::openpgp::secret_key", .make = crypto_openpgp_secret_key, .no_cycle = keeps_nothing),
#if defined(SGCL_TEST_PKCS11_TOKEN)
            DROP_ROW("crypto::pkcs11::module", .make = crypto_pkcs11_module, .no_cycle = keeps_nothing),
#else
            DROP_NO_ROW("crypto::pkcs11::module", "the PKCS #11 test token (tests/crypto/pkcs11_token) is built only with OpenSSL (SGCL_HAVE_OPENSSL), and no other module is on this machine"),
#endif
#if defined(SGCL_TEST_PKCS11_TOKEN)
            DROP_ROW("crypto::pkcs11::session", .make = crypto_pkcs11_session, .no_cycle = keeps_nothing),
#else
            DROP_NO_ROW("crypto::pkcs11::session", "the PKCS #11 test token (tests/crypto/pkcs11_token) is built only with OpenSSL (SGCL_HAVE_OPENSSL), and no other module is on this machine"),
#endif
            DROP_ROW("crypto::pkcs12", .make = crypto_pkcs12, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::sealer", .make = crypto_sealer, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_128f::private_key", .make = crypto_slhdsa_sha2_128f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_128s::private_key", .make = crypto_slhdsa_sha2_128s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_192f::private_key", .make = crypto_slhdsa_sha2_192f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_192s::private_key", .make = crypto_slhdsa_sha2_192s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_256f::private_key", .make = crypto_slhdsa_sha2_256f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_sha2_256s::private_key", .make = crypto_slhdsa_sha2_256s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_128f::private_key", .make = crypto_slhdsa_shake_128f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_128s::private_key", .make = crypto_slhdsa_shake_128s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_192f::private_key", .make = crypto_slhdsa_shake_192f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_192s::private_key", .make = crypto_slhdsa_shake_192s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_256f::private_key", .make = crypto_slhdsa_shake_256f_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::slhdsa_shake_256s::private_key", .make = crypto_slhdsa_shake_256s_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::x25519::private_key", .make = crypto_x25519_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("crypto::x448::private_key", .make = crypto_x448_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::ascii85::decoder", .make = encoding_ascii85_decoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::ascii85::encoder", .make = encoding_ascii85_encoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::base32::decoder", .make = encoding_base32_decoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::base32::encoder", .make = encoding_base32_encoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::base64::decoder", .make = encoding_base64_decoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::base64::encoder", .make = encoding_base64_encoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::hex::decoder", .make = encoding_hex_decoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::hex::dumper", .make = encoding_hex_dumper, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::hex::encoder", .make = encoding_hex_encoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::quoted_printable::decoder", .make = encoding_quoted_printable_decoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::quoted_printable::encoder", .make = encoding_quoted_printable_encoder, .no_cycle = keeps_nothing),
            DROP_ROW("encoding::settings", .make = encoding_settings),
            DROP_ROW("io::buffer", .make = io_buffer, .no_cycle = keeps_nothing),
            DROP_ROW("io::buffered_reader", .make = io_buffered_reader, .no_cycle = keeps_nothing),
            DROP_ROW("io::buffered_writer", .make = io_buffered_writer, .no_cycle = keeps_nothing),
            DROP_ROW("io::discard_writer", .make = io_discard_writer, .no_cycle = keeps_nothing),
            DROP_ROW("io::file", .make = io_file),
            DROP_ROW("io::file_lock", .make = io_file_lock, .no_cycle = keeps_nothing),
            DROP_ROW("io::follower", .make = io_follower, .no_cycle = keeps_nothing),
            DROP_ROW("io::fs_file", .make = io_fs_file, .no_cycle = keeps_nothing),
            DROP_ROW("io::library", .make = io_library, .no_cycle = keeps_nothing),
            DROP_ROW("io::limit_reader", .make = io_limit_reader, .no_cycle = keeps_nothing),
            DROP_ROW("io::mapping", .make = io_mapping, .no_cycle = keeps_nothing),
            DROP_ROW("io::multi_reader", .make = io_multi_reader, .no_cycle = keeps_nothing),
            DROP_ROW("io::multi_writer", .make = io_multi_writer, .no_cycle = keeps_nothing),
            DROP_ROW("io::process", .make = io_process, .no_cycle = keeps_nothing),
            DROP_ROW("io::pty", .make = io_pty, .no_cycle = keeps_nothing),
            DROP_ROW("io::serial_port", .make = io_serial_port, .no_cycle = keeps_nothing),
            DROP_ROW("io::shared_memory", .make = io_shared_memory, .no_cycle = keeps_nothing),
            DROP_ROW("io::size_changes", .make = io_size_changes, .no_cycle = keeps_nothing, .undecided = size_changes_open, .undecided_modes = drop::all_modes, .left = {left::io_size_changes_dropped, left::io_size_changes_garbage, left::io_size_changes_cycle}),
            DROP_ROW("io::standard_stream", .make = io_standard_stream, .no_cycle = keeps_nothing),
            DROP_ROW("io::tee_reader", .make = io_tee_reader, .no_cycle = keeps_nothing),
            DROP_ROW("io::transform_reader", .make = io_transform_reader, .no_cycle = keeps_nothing),
            DROP_ROW("io::watch", .make = io_watch, .no_cycle = keeps_nothing, .undecided = watch_open, .undecided_modes = drop::all_modes, .left = {left::io_watch_dropped, left::io_watch_garbage, left::io_watch_cycle}),
            DROP_ROW("net::acme::account_key", .make = net_acme_account_key, .no_cycle = keeps_nothing),
            DROP_ROW("net::acme::client", .make = net_acme_client, .setup = net_acme_client_setup),
            DROP_ROW("net::acme::manager", .make = net_acme_manager, .setup = net_acme_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::acme::test_server", .make = net_acme_test_server, .no_cycle = keeps_nothing),
            DROP_ROW("net::amqp::channel", .make = net_amqp_channel, .setup = net_amqp_setup, .no_cycle = keeps_nothing, .alive = amqp_reader, .alive_modes = drop::all_modes, .left = {left::net_amqp_channel_dropped, left::net_amqp_channel_garbage, left::net_amqp_channel_cycle}),
            DROP_ROW("net::amqp::client", .make = net_amqp_client, .setup = net_amqp_setup, .no_cycle = keeps_nothing, .alive = amqp_reader, .alive_modes = drop::all_modes, .left = {left::net_amqp_client_dropped, left::net_amqp_client_garbage, left::net_amqp_client_cycle}),
            DROP_ROW("net::amqp::consumer", .make = net_amqp_consumer, .setup = net_amqp_setup, .no_cycle = keeps_nothing, .alive = amqp_reader, .alive_modes = drop::all_modes, .left = {left::net_amqp_consumer_dropped, left::net_amqp_consumer_garbage, left::net_amqp_consumer_cycle}),
            DROP_ROW("net::connection", .make = net_connection, .setup = net_connection_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::dkim::signer", .make = net_dkim_signer, .no_cycle = keeps_nothing),
            DROP_ROW("net::dns::name_server", .make = net_dns_name_server, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_dns_name_server_dropped, left::net_dns_name_server_garbage, left::net_dns_name_server_cycle}),
            DROP_ROW("net::dns::tsig_key", .make = net_dns_tsig_key, .no_cycle = keeps_nothing),
            DROP_ROW("net::dns_sd::browser", .make = net_dns_sd_browser, .no_cycle = keeps_nothing),
            DROP_ROW("net::dtls::connection", .make = net_dtls_connection, .setup = net_dtls_connection_setup, .no_cycle = keeps_nothing, .alive = dtls_reader, .alive_modes = drop::all_modes, .left = {left::net_dtls_connection_dropped, left::net_dtls_connection_garbage, left::net_dtls_connection_cycle}),
            DROP_ROW("net::dtls::listener", .make = net_dtls_listener, .no_cycle = keeps_nothing, .alive = dtls_listen, .alive_modes = drop::all_modes, .left = {left::net_dtls_listener_dropped, left::net_dtls_listener_garbage, left::net_dtls_listener_cycle}),
            DROP_ROW("net::grpc::channel", .make = net_grpc_channel, .setup = net_grpc_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::grpc::client_call", .make = net_grpc_client_call, .setup = net_grpc_setup, .no_cycle = keeps_nothing, .alive = grpc_stream, .alive_modes = drop::all_modes, .left = {left::net_grpc_client_call_dropped, left::net_grpc_client_call_garbage, left::net_grpc_client_call_cycle}),
            DROP_ROW("net::grpc::server", .make = net_grpc_server, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_grpc_server_dropped, left::net_grpc_server_garbage, left::net_grpc_server_cycle}),
            DROP_ROW("net::grpc::watch_health", .make = net_grpc_watch_health, .setup = net_grpc_watch_health_setup, .no_cycle = keeps_nothing, .undecided = watch_health_open, .undecided_modes = drop::all_modes, .left = {left::net_grpc_watch_health_dropped, left::net_grpc_watch_health_garbage, left::net_grpc_watch_health_cycle}),
            DROP_ROW("net::http::client", .make = net_http_client, .setup = net_http_fixture),
            DROP_ROW("net::http::csrf", .make = net_http_csrf, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::event_source", .make = net_http_event_source, .setup = net_http_fixture, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::forward_proxy", .make = net_http_forward_proxy, .setup = net_http_fixture, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::live_reload", .make = net_http_live_reload, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::multipart_reader", .make = net_http_multipart_reader, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::response", .make = net_http_response, .setup = net_http_fixture, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::response_writer", .make = net_http_response_writer, .alive = handler_waits, .alive_modes = drop::all_modes, .left = {left::net_http_response_writer_dropped, left::net_http_response_writer_garbage, left::net_http_response_writer_cycle}),
            DROP_ROW("net::http::reverse_proxy", .make = net_http_reverse_proxy, .setup = net_http_fixture, .no_cycle = keeps_nothing),
            DROP_ROW("net::http::server", .make = net_http_server, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_http_server_dropped, left::net_http_server_garbage, left::net_http_server_cycle}),
            DROP_ROW("net::http::test_server", .make = net_http_test_server, .setup = net_http_test_server_setup, .known = test_server_cycle, .known_modes = drop::cycle, .left = {nullptr, nullptr, left::net_http_test_server_cycle}),
            DROP_ROW("net::http::websocket", .make = net_http_websocket, .setup = net_http_fixture, .no_cycle = keeps_nothing),
            DROP_ROW("net::imap::client", .make = net_imap_client, .setup = net_imap_client_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::imap::server", .make = net_imap_server, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_imap_server_dropped, left::net_imap_server_garbage, left::net_imap_server_cycle}),
            DROP_ROW("net::jsonrpc::client", .make = net_jsonrpc_client, .setup = holders_setup),
            DROP_ROW("net::jsonrpc::peer", .make = net_jsonrpc_peer, .alive = jsonrpc_reader, .alive_modes = drop::all_modes, .left = {left::net_jsonrpc_peer_dropped, left::net_jsonrpc_peer_garbage, left::net_jsonrpc_peer_cycle}),
            DROP_ROW("net::ldap::client", .make = net_ldap_client, .setup = net_ldap_client_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::listener", .make = net_listener, .no_cycle = keeps_nothing),
            DROP_ROW("net::mdns::responder", .make = net_mdns_responder, .no_cycle = keeps_nothing),
            DROP_ROW("net::mqtt::broker", .make = net_mqtt_broker, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_mqtt_broker_dropped, left::net_mqtt_broker_garbage, left::net_mqtt_broker_cycle}),
            DROP_ROW("net::mqtt::client", .make = net_mqtt_client, .setup = net_mqtt_client_setup, .no_cycle = keeps_nothing, .alive = mqtt_reader, .alive_modes = drop::all_modes, .left = {left::net_mqtt_client_dropped, left::net_mqtt_client_garbage, left::net_mqtt_client_cycle}),
            DROP_ROW("net::nats::client", .make = net_nats_client, .setup = net_nats_client_setup, .no_cycle = keeps_nothing, .alive = nats_reader, .alive_modes = drop::all_modes, .left = {left::net_nats_client_dropped, left::net_nats_client_garbage, left::net_nats_client_cycle}),
            DROP_ROW("net::ntp::server", .make = net_ntp_server, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_ntp_server_dropped, left::net_ntp_server_garbage, left::net_ntp_server_cycle}),
            DROP_ROW("net::oauth2::token_source", .make = net_oauth2_token_source, .setup = holders_setup),
            DROP_ROW("net::oidc::bearer_auth", .make = net_oidc_bearer_auth, .setup = holders_setup),
            DROP_ROW("net::oidc::provider", .make = net_oidc_provider, .setup = holders_setup),
            DROP_ROW("net::pop3::client", .make = net_pop3_client, .setup = net_pop3_client_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::pop3::server", .make = net_pop3_server, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_pop3_server_dropped, left::net_pop3_server_garbage, left::net_pop3_server_cycle}),
            DROP_ROW("net::s3::client", .make = net_s3_client, .setup = net_s3_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::s3::object", .make = net_s3_object, .setup = net_s3_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::s3::server", .make = net_s3_server, .no_cycle = keeps_nothing),
            DROP_ROW("net::s3::server::events", .make = net_s3_server_events, .no_cycle = keeps_nothing),
            DROP_ROW("net::sasl::scram_client", .make = net_sasl_scram_client, .no_cycle = keeps_nothing),
            DROP_ROW("net::sasl::scram_server", .make = net_sasl_scram_server),
            DROP_ROW("net::sftp::client", .make = net_sftp_client, .setup = net_ssh_setup, .no_cycle = keeps_nothing, .alive = sftp_reader, .alive_modes = drop::all_modes, .left = {left::net_sftp_client_dropped, left::net_sftp_client_garbage, left::net_sftp_client_cycle}),
            DROP_ROW("net::sftp::file", .make = net_sftp_file, .setup = net_ssh_setup, .no_cycle = keeps_nothing, .alive = sftp_reader, .alive_modes = drop::all_modes, .left = {left::net_sftp_file_dropped, left::net_sftp_file_garbage, left::net_sftp_file_cycle}),
            DROP_ROW("net::smtp::client", .make = net_smtp_client, .setup = net_smtp_client_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::smtp::message", .make = net_smtp_message, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_smtp_message_dropped, left::net_smtp_message_garbage, left::net_smtp_message_cycle}),
            DROP_ROW("net::smtp::server", .make = net_smtp_server, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_smtp_server_dropped, left::net_smtp_server_garbage, left::net_smtp_server_cycle}),
            DROP_ROW("net::snmp::agent", .make = net_snmp_agent, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_snmp_agent_dropped, left::net_snmp_agent_garbage, left::net_snmp_agent_cycle}),
            DROP_ROW("net::snmp::client", .make = net_snmp_client, .setup = net_snmp_client_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::snmp::trap_receiver", .make = net_snmp_trap_receiver, .no_cycle = keeps_nothing),
            DROP_ROW("net::socks5::server", .make = net_socks5_server, .no_cycle = keeps_nothing, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_socks5_server_dropped, left::net_socks5_server_garbage, left::net_socks5_server_cycle}),
            DROP_ROW("net::ssh::agent", .make = net_ssh_agent, .setup = net_ssh_agent_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::ssh::client", .make = net_ssh_client, .setup = net_ssh_setup, .no_cycle = keeps_nothing, .alive = ssh_reader, .alive_modes = drop::all_modes, .left = {left::net_ssh_client_dropped, left::net_ssh_client_garbage, left::net_ssh_client_cycle}),
            DROP_ROW("net::ssh::private_key", .make = net_ssh_private_key, .no_cycle = keeps_nothing),
            DROP_ROW("net::ssh::server", .make = net_ssh_server, .alive = serve_task, .alive_modes = drop::all_modes, .left = {left::net_ssh_server_dropped, left::net_ssh_server_garbage, left::net_ssh_server_cycle}),
            DROP_ROW("net::ssh::server_session::window_changes", .make = net_ssh_server_session_window_changes, .setup = net_ssh_server_session_window_changes_setup, .no_cycle = keeps_nothing),
            DROP_ROW("net::ssh::session", .make = net_ssh_session, .setup = net_ssh_setup, .no_cycle = keeps_nothing, .alive = ssh_reader, .alive_modes = drop::all_modes, .left = {left::net_ssh_session_dropped, left::net_ssh_session_garbage, left::net_ssh_session_cycle}),
            DROP_ROW("net::tls::ech_key", .make = net_tls_ech_key, .no_cycle = keeps_nothing),
            DROP_ROW("net::tls::identity", .make = net_tls_identity, .no_cycle = keeps_nothing),
            DROP_ROW("net::tls::ticket_keys", .make = net_tls_ticket_keys, .no_cycle = keeps_nothing),
            DROP_ROW("net::udp::socket", .make = net_udp_socket, .no_cycle = keeps_nothing),
            DROP_ROW("net::webdav::client", .make = net_webdav_client, .setup = holders_setup),
            DROP_ROW("net::webdav::server", .make = net_webdav_server, .no_cycle = keeps_nothing),
            DROP_ROW("office::arrow_writer", .make = office_arrow_writer, .no_cycle = keeps_nothing),
            DROP_ROW("office::avro_file_writer", .make = office_avro_file_writer, .no_cycle = keeps_nothing),
            DROP_ROW("office::workbook_writer", .make = office_workbook_writer, .no_cycle = keeps_nothing),
            DROP_ROW("slog::audit_file", .make = slog_audit_file, .no_cycle = keeps_nothing),
            DROP_ROW("slog::journald", .make = slog_journald, .setup = slog_journald_setup, .no_cycle = keeps_nothing),
            DROP_ROW("slog::rotating_file", .make = slog_rotating_file, .no_cycle = keeps_nothing),
            DROP_ROW("slog::syslog", .make = slog_syslog, .no_cycle = keeps_nothing),
            DROP_NO_ROW("thread", "a thread dropped while joinable ends the program, the standard's thread's contract "
                                  "(sgcl/core/thread.h): its end is join() or detach(), and a joined or detached one "
                                  "holds nothing"),
        };
        return rows;
    }
}
