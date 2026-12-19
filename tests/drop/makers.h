//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The makers and setups of the drop harness's rows (tests/drop/row.h), one
// source per module (makers_<module>.cpp), named after the row's type
// ("net::http::server" -> net_http_server); table.cpp lists them.
#pragma once

#include <tests/drop/row.h>

#include <sgcl/net/tls.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace drop_makers {
    // A peer of the program's (makers_net.cpp): a plain socket connected to
    // 127.0.0.1:port with `bytes` written (a request begun), counted as the
    // fixture's and closed by the teardown
    int peer(drop::ctx& c, int port, std::string_view bytes);
    std::string testdata(const char* name);
    sgcl::net::tls::identity test_identity();
    sgcl::net::tls::config client_tls();

    void async_signals(drop::ctx& c);
    void async_tick(drop::ctx& c);
    void io_size_changes(drop::ctx& c);
    void io_watch(drop::ctx& c);
    void net_grpc_watch_health(drop::ctx& c);
    void net_grpc_watch_health_setup(drop::fixture& f);
    void net_s3_server_events(drop::ctx& c);
    void net_ssh_server_session_window_changes(drop::ctx& c);
    void net_ssh_server_session_window_changes_setup(drop::fixture& f);
    void async_broadcast(drop::ctx& c);
    void async_channel(drop::ctx& c);
    void async_debounce(drop::ctx& c);
    void async_delay_queue(drop::ctx& c);
    void async_executor(drop::ctx& c);
    void async_generator(drop::ctx& c);
    void async_pool(drop::ctx& c);
    void async_rate_limiter_reservation(drop::ctx& c);
    void async_supervisor(drop::ctx& c);
    void async_task(drop::ctx& c);
    void async_task_group(drop::ctx& c);
    void async_throttle(drop::ctx& c);
    void async_watch(drop::ctx& c);
    void compress_brotli_reader(drop::ctx& c);
    void compress_brotli_writer(drop::ctx& c);
    void compress_bzip2_reader(drop::ctx& c);
    void compress_bzip2_writer(drop::ctx& c);
    void compress_flate_reader(drop::ctx& c);
    void compress_flate_writer(drop::ctx& c);
    void compress_gzip_reader(drop::ctx& c);
    void compress_gzip_writer(drop::ctx& c);
    void compress_lz4_reader(drop::ctx& c);
    void compress_lz4_writer(drop::ctx& c);
    void compress_lzma_reader(drop::ctx& c);
    void compress_lzma_writer(drop::ctx& c);
    void compress_lzw_reader(drop::ctx& c);
    void compress_lzw_writer(drop::ctx& c);
    void compress_sevenzip_archive(drop::ctx& c);
    void compress_sevenzip_writer(drop::ctx& c);
    void compress_snappy_reader(drop::ctx& c);
    void compress_snappy_writer(drop::ctx& c);
    void compress_tar_reader(drop::ctx& c);
    void compress_tar_writer(drop::ctx& c);
    void compress_xz_reader(drop::ctx& c);
    void compress_xz_writer(drop::ctx& c);
    void compress_zip_archive(drop::ctx& c);
    void compress_zip_writer(drop::ctx& c);
    void compress_zlib_reader(drop::ctx& c);
    void compress_zlib_writer(drop::ctx& c);
    void compress_zstd_reader(drop::ctx& c);
    void compress_zstd_writer(drop::ctx& c);
    void crypto_age_reader(drop::ctx& c);
    void crypto_age_writer(drop::ctx& c);
    void crypto_ed25519_private_key(drop::ctx& c);
    void crypto_ed448_private_key(drop::ctx& c);
    void crypto_hpke_private_key(drop::ctx& c);
    void crypto_jose_jwk(drop::ctx& c);
    void crypto_jose_jwk_set(drop::ctx& c);
    void crypto_mldsa44_private_key(drop::ctx& c);
    void crypto_mldsa65_private_key(drop::ctx& c);
    void crypto_mldsa87_private_key(drop::ctx& c);
    void crypto_openpgp_secret_key(drop::ctx& c);
    void crypto_pkcs11_module(drop::ctx& c);
    void crypto_pkcs11_session(drop::ctx& c);
    void crypto_pkcs12(drop::ctx& c);
    void crypto_sealer(drop::ctx& c);
    void crypto_slhdsa_sha2_128f_private_key(drop::ctx& c);
    void crypto_slhdsa_sha2_128s_private_key(drop::ctx& c);
    void crypto_slhdsa_sha2_192f_private_key(drop::ctx& c);
    void crypto_slhdsa_sha2_192s_private_key(drop::ctx& c);
    void crypto_slhdsa_sha2_256f_private_key(drop::ctx& c);
    void crypto_slhdsa_sha2_256s_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_128f_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_128s_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_192f_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_192s_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_256f_private_key(drop::ctx& c);
    void crypto_slhdsa_shake_256s_private_key(drop::ctx& c);
    void crypto_x25519_private_key(drop::ctx& c);
    void crypto_x448_private_key(drop::ctx& c);
    void encoding_ascii85_decoder(drop::ctx& c);
    void encoding_ascii85_encoder(drop::ctx& c);
    void encoding_base32_decoder(drop::ctx& c);
    void encoding_base32_encoder(drop::ctx& c);
    void encoding_base64_decoder(drop::ctx& c);
    void encoding_base64_encoder(drop::ctx& c);
    void encoding_hex_decoder(drop::ctx& c);
    void encoding_hex_dumper(drop::ctx& c);
    void encoding_hex_encoder(drop::ctx& c);
    void encoding_quoted_printable_decoder(drop::ctx& c);
    void encoding_quoted_printable_encoder(drop::ctx& c);
    void encoding_settings(drop::ctx& c);
    void io_buffer(drop::ctx& c);
    void io_buffered_reader(drop::ctx& c);
    void io_buffered_writer(drop::ctx& c);
    void io_discard_writer(drop::ctx& c);
    void io_file(drop::ctx& c);
    void io_file_lock(drop::ctx& c);
    void io_follower(drop::ctx& c);
    void io_fs_file(drop::ctx& c);
    void io_library(drop::ctx& c);
    void io_limit_reader(drop::ctx& c);
    void io_mapping(drop::ctx& c);
    void io_multi_reader(drop::ctx& c);
    void io_multi_writer(drop::ctx& c);
    void io_process(drop::ctx& c);
    void io_pty(drop::ctx& c);
    void io_serial_port(drop::ctx& c);
    void io_shared_memory(drop::ctx& c);
    void io_standard_stream(drop::ctx& c);
    void io_tee_reader(drop::ctx& c);
    void io_transform_reader(drop::ctx& c);
    void net_acme_account_key(drop::ctx& c);
    void net_acme_client(drop::ctx& c);
    void net_acme_manager(drop::ctx& c);
    void net_acme_setup(drop::fixture& f);
    void net_acme_client_setup(drop::fixture& f);
    void net_acme_test_server(drop::ctx& c);
    void net_amqp_channel(drop::ctx& c);
    void net_amqp_client(drop::ctx& c);
    void net_amqp_consumer(drop::ctx& c);
    void net_amqp_setup(drop::fixture& f);
    void net_connection(drop::ctx& c);
    void net_connection_setup(drop::fixture& f);
    void net_dkim_signer(drop::ctx& c);
    void net_dns_name_server(drop::ctx& c);
    void net_dns_sd_browser(drop::ctx& c);
    void net_dns_tsig_key(drop::ctx& c);
    void net_dtls_connection(drop::ctx& c);
    void net_dtls_connection_setup(drop::fixture& f);
    void net_dtls_listener(drop::ctx& c);
    void net_grpc_channel(drop::ctx& c);
    void net_grpc_client_call(drop::ctx& c);
    void net_grpc_server(drop::ctx& c);
    void net_grpc_setup(drop::fixture& f);
    void holders_setup(drop::fixture& f);
    void net_http_client(drop::ctx& c);
    void net_jsonrpc_client(drop::ctx& c);
    void net_oauth2_token_source(drop::ctx& c);
    void net_oidc_bearer_auth(drop::ctx& c);
    void net_oidc_provider(drop::ctx& c);
    void net_webdav_client(drop::ctx& c);
    void net_http_csrf(drop::ctx& c);
    void net_http_event_source(drop::ctx& c);
    void net_http_fixture(drop::fixture& f);
    void net_http_forward_proxy(drop::ctx& c);
    void net_http_live_reload(drop::ctx& c);
    void net_http_multipart_reader(drop::ctx& c);
    void net_http_response(drop::ctx& c);
    void net_http_response_writer(drop::ctx& c);
    void net_http_reverse_proxy(drop::ctx& c);
    void net_http_server(drop::ctx& c);
    void net_http_test_server_setup(drop::fixture& f);
    void net_http_test_server(drop::ctx& c);
    void net_http_websocket(drop::ctx& c);
    void net_imap_client(drop::ctx& c);
    void net_imap_client_setup(drop::fixture& f);
    void net_imap_server(drop::ctx& c);
    void net_jsonrpc_peer(drop::ctx& c);
    void net_ldap_client(drop::ctx& c);
    void net_ldap_client_setup(drop::fixture& f);
    void net_listener(drop::ctx& c);
    void net_mdns_responder(drop::ctx& c);
    void net_mqtt_broker(drop::ctx& c);
    void net_mqtt_client(drop::ctx& c);
    void net_mqtt_client_setup(drop::fixture& f);
    void net_nats_client(drop::ctx& c);
    void net_nats_client_setup(drop::fixture& f);
    void net_ntp_server(drop::ctx& c);
    void net_pop3_client(drop::ctx& c);
    void net_pop3_client_setup(drop::fixture& f);
    void net_pop3_server(drop::ctx& c);
    void net_s3_client(drop::ctx& c);
    void net_s3_object(drop::ctx& c);
    void net_s3_server(drop::ctx& c);
    void net_s3_setup(drop::fixture& f);
    void net_sasl_scram_client(drop::ctx& c);
    void net_sasl_scram_server(drop::ctx& c);
    void net_sftp_client(drop::ctx& c);
    void net_sftp_file(drop::ctx& c);
    void net_smtp_client(drop::ctx& c);
    void net_smtp_client_setup(drop::fixture& f);
    void net_smtp_message(drop::ctx& c);
    void net_smtp_server(drop::ctx& c);
    void net_snmp_agent(drop::ctx& c);
    void net_snmp_client(drop::ctx& c);
    void net_snmp_client_setup(drop::fixture& f);
    void net_snmp_trap_receiver(drop::ctx& c);
    void net_socks5_server(drop::ctx& c);
    void net_ssh_agent(drop::ctx& c);
    void net_ssh_agent_setup(drop::fixture& f);
    void net_ssh_client(drop::ctx& c);
    void net_ssh_private_key(drop::ctx& c);
    void net_ssh_server(drop::ctx& c);
    void net_ssh_session(drop::ctx& c);
    void net_ssh_setup(drop::fixture& f);
    void net_tls_ech_key(drop::ctx& c);
    void net_tls_identity(drop::ctx& c);
    void net_tls_ticket_keys(drop::ctx& c);
    void net_udp_socket(drop::ctx& c);
    void net_webdav_server(drop::ctx& c);
    void office_arrow_writer(drop::ctx& c);
    void office_avro_file_writer(drop::ctx& c);
    void office_workbook_writer(drop::ctx& c);
    void slog_audit_file(drop::ctx& c);
    void slog_journald(drop::ctx& c);
    void slog_journald_setup(drop::fixture& f);
    void slog_rotating_file(drop::ctx& c);
    void slog_syslog(drop::ctx& c);
}
