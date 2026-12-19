//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of net (DESIGN 783, MIXINS.md §2–§3): a class is a member by
// one line in its body, `using families = sgcl::families<net::family::server>;`,
// and its contract met, checked where it is passed (req::declares<T,
// net::family::x>). Membership is nominal: a type with the methods and no
// line is refused. Seven families are static — a function takes the full
// class, `const req::declares<net::family::server> auto&` (transport, a
// family of types, a template parameter) — and their shared code, where
// there is any, is a provider in net/mixin/ (server, datagram_socket,
// message_body, field_map, jsonrpc_caller). imap_backend is dynamic: its
// value is imap::backend (imap/backend.h). The streams of net are io's
// (io::family::reader, writer, closer; reader_at, seeker for
// net::sftp::file). No family implies another.
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace sgcl::inline v1 {
    class duration;   // core/duration.h
}

namespace sgcl::inline v1::encoding {
    class json;   // encoding/json.h
}

namespace sgcl::inline v1::io {
    class reader;   // io/reader.h
}

// The types the contracts name, complete where a contract is checked (the
// member's header has them)
namespace sgcl::inline v1::net {
    class connection;   // connection.h
    class listener;     // connection.h
    class endpoint;     // ip.h

    namespace http {
        struct event;   // http/events.h
    }

    namespace jsonrpc {
        struct batch_entry;   // jsonrpc/peer.h
    }

    namespace imap {
        struct list_entry;         // imap/types.h
        struct mailbox_contents;
        struct stored_message;
        struct change_result;
        struct flag_update;
    }
}

namespace sgcl::inline v1::time {
    class datetime;   // time/datetime.h
}

namespace sgcl::inline v1::net::detail {
    // The shapes of the results the contracts ask for
    template<class R, class V, class E>
    concept ExpectedOf = std::convertible_to<R, expected<V, E>>;

    template<class R, class V, class E>
    concept TaskOf = std::same_as<std::remove_cvref_t<R>, async::task<expected<V, E>>>;

    // A connection of the listener's kind, or the io::error: expected<C,
    // io::error>, C a class
    template<class R>
    concept AcceptResult = requires(R r) {
        requires std::is_class_v<typename std::remove_cvref_t<R>::value_type>;
        { r.has_value() } -> std::convertible_to<bool>;
        { r.error() } -> std::convertible_to<io::error>;
    };

    template<class R>
    concept AcceptTask = requires(R r) { { r.wait() } -> AcceptResult; };

    // The body whole for a task, with the error E of the member's module
    // that answers message()
    template<class R>
    concept BytesTask = requires(R r) {
        { r.wait() } -> std::convertible_to<expected<vector<byte>, typename std::remove_cvref_t<decltype(r.wait())>::error_type>>;
        { r.wait().error().message() } -> std::convertible_to<string>;
    };

    template<class R>
    concept TextTask = requires(R r) {
        { r.wait() } -> std::convertible_to<expected<string, typename std::remove_cvref_t<decltype(r.wait())>::error_type>>;
        { r.wait().error().message() } -> std::convertible_to<string>;
    };

    // The next event: of a stream that ends, none at its end; of a source
    // that reconnects, the event or the error it gave up with
    template<class R>
    concept NextResult = std::convertible_to<R, expected<http::event, io::error>> || std::convertible_to<R, expected<optional<http::event>, io::error>>;

    template<class R>
    concept NextTask = requires(R r) { { r.wait() } -> NextResult; };

    // The retry time: none where the stream may have set none
    template<class R>
    concept RetryResult = std::convertible_to<R, duration> || std::convertible_to<R, optional<duration>>;

    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class T>
    concept TransportContract = requires(const string& address) {
        { T::connect(address) } -> ExpectedOf<net::connection, io::error>;
        { T::async_connect(address) } -> TaskOf<net::connection, io::error>;
        { T::listen(address) } -> ExpectedOf<net::listener, io::error>;
        { T::async_listen(address) } -> TaskOf<net::listener, io::error>;
    };

    template<class T>
    concept ListenerContract = requires(const T& t) {
        { t.accept() } -> AcceptResult;
        { t.async_accept() } -> AcceptTask;
        { t.close() } -> ExpectedOf<void, io::error>;
        { t.is_closed() } -> std::convertible_to<bool>;
        { t.local_endpoint() } -> std::convertible_to<endpoint>;
    };

    template<class T>
    concept DatagramSocketContract = requires(const T& t, span<byte> into, span<const byte> from, const slice<byte>& in, const slice<const byte>& out,
                                              time_point when) {
        { t.receive(into) } -> ExpectedOf<size_t, io::error>;
        { t.async_receive(in) } -> TaskOf<size_t, io::error>;
        { t.send(from) } -> ExpectedOf<size_t, io::error>;
        { t.async_send(out) } -> TaskOf<size_t, io::error>;
        { t.close() } -> ExpectedOf<void, io::error>;
        { t.is_closed() } -> std::convertible_to<bool>;
        { t.local_endpoint() } -> std::convertible_to<endpoint>;
        { t.remote_endpoint() } -> std::convertible_to<endpoint>;
        { t.set_read_deadline(when) };
        { t.set_write_deadline(when) };
        { t.read_deadline() } -> std::convertible_to<time_point>;
        { t.write_deadline() } -> std::convertible_to<time_point>;
    };

    template<class T>
    concept ServerContract = requires(const T& t, const string& address) {
        { t.async_serve(address) } -> TaskOf<void, io::error>;
        { t.close() };
    };

    template<class T>
    concept MessageBodyShapes = requires(const T& t) {
        { t.body() } -> std::convertible_to<io::reader>;
        { t.async_bytes() } -> BytesTask;
        { t.async_text() } -> TextTask;
    };

    template<class T>
    concept MessageBodyContract = MessageBodyShapes<T>
        && std::same_as<typename std::remove_cvref_t<decltype(std::declval<const T&>().async_bytes().wait())>::error_type,
                        typename std::remove_cvref_t<decltype(std::declval<const T&>().async_text().wait())>::error_type>;

    template<class T>
    concept EventStreamReaderContract = requires(const T& t) {
        { t.next() } -> NextResult;
        { t.async_next() } -> NextTask;
        { t.last_event_id() } -> std::convertible_to<string>;
        { t.retry() } -> RetryResult;
    };

    // The lookups (get, contains, erase) read the name, a view; set and add
    // keep the name and the value, strings (DESIGN 973)
    template<class T>
    concept FieldMapContract = requires(const T& c, T& m, string_view key, const string& name, const string& value) {
        { c.get(key) };
        { c.contains(key) } -> std::convertible_to<bool>;
        { m.set(name, value) };
        { m.add(name, value) };
        { m.erase(key) };
        { c.size() } -> std::convertible_to<size_t>;
        { c.begin() != c.end() } -> std::convertible_to<bool>;
        { (*c.begin()).first } -> std::convertible_to<string>;
        { (*c.begin()).second } -> std::convertible_to<string>;
    };

    template<class T>
    concept JsonrpcCallerContract = requires(const T& t, const string& method, const encoding::json& params, const vector<jsonrpc::batch_entry>& entries) {
        { t.async_call(method, params) } -> TaskOf<encoding::json, io::error>;
        { t.async_notify(method, params) } -> TaskOf<void, io::error>;
        { t.async_batch(entries) } -> TaskOf<vector<expected<encoding::json, io::error>>, io::error>;
    };

    // What a store's store and expunge give: a change_result, or a plain
    // mod-sequence (no revisions given: the server reads the revision
    // itself)
    template<class R>
    concept ChangeOutcome = std::convertible_to<R, expected<imap::change_result, io::error>> || std::convertible_to<R, expected<uint64_t, io::error>>;

    // A store of flags, with the UIDVALIDITY it checks where it has that
    // form (which the value's table then calls), else without; the user and
    // the mailbox's name read, string_view (DESIGN 972)
    template<class B>
    concept StoresFlags = requires(B& b, string_view s, const vector<imap::flag_update>& c, uint32_t v) {
        { b.store(s, s, c, v) } -> ChangeOutcome;
    } || (!requires(B& b, string_view s, const vector<imap::flag_update>& c, uint32_t v) { b.store(s, s, c, v); }
          && requires(B& b, string_view s, const vector<imap::flag_update>& c) {
                 { b.store(s, s, c) } -> ChangeOutcome;
             });

    // An expunge of UIDs, the same way
    template<class B>
    concept ExpungesUids = requires(B& b, string_view s, const vector<uint32_t>& u, uint32_t v) {
        { b.expunge(s, s, u, v) } -> ChangeOutcome;
    } || (!requires(B& b, string_view s, const vector<uint32_t>& u, uint32_t v) { b.expunge(s, s, u, v); }
          && requires(B& b, string_view s, const vector<uint32_t>& u) {
                 { b.expunge(s, s, u) } -> ChangeOutcome;
             });

    // The text a store reads (a user, a mailbox looked up) comes as a
    // string_view s; the text a store may keep (the name a create makes, its
    // special use, the new name of a rename, a name subscribed, a message
    // appended) as a const string& k, so that a store keeping it shares the
    // caller's string (DESIGN 962, 972)
    template<class B>
    concept ImapBackendContract = requires(B& b, string_view s, const string& k, uint32_t uid, bool on, const vector<string>& flags, const time::datetime& date) {
        { b.mailboxes(s) } -> std::convertible_to<expected<vector<imap::list_entry>, io::error>>;
        { b.create(s, k, k) } -> std::convertible_to<expected<void, io::error>>;
        { b.remove(s, s) } -> std::convertible_to<expected<void, io::error>>;
        { b.rename(s, s, k) } -> std::convertible_to<expected<void, io::error>>;
        { b.subscribe(s, k, on) } -> std::convertible_to<expected<void, io::error>>;
        { b.open(s, s) } -> std::convertible_to<expected<imap::mailbox_contents, io::error>>;
        { b.read(s, s, uid) } -> std::convertible_to<expected<string, io::error>>;
        { b.append(s, s, k, flags, date) } -> std::convertible_to<expected<imap::stored_message, io::error>>;
    } && StoresFlags<B> && ExpungesUids<B>;
}

// The tags, each with its contract over the full class: what a function
// over `const req::declares<net::family::x> auto&` may call by name (and,
// for imap_backend, what imap::backend's table calls)
namespace sgcl::inline v1::net::family {
    // A kind of stream socket: a TYPE whose static connect(address) and
    // listen(address), with their async forms, give a net::connection and a
    // net::listener (tcp, unix_domain). The contract is over the type's
    // statics: no object, so a function takes the type as a template
    // parameter, `template<class T> requires req::declares<T,
    // net::family::transport>`
    struct transport {
        template<class T>
        static constexpr bool contract = detail::TransportContract<T>;
    };

    // A listening endpoint: the next connection of its kind (the class's:
    // net::connection, dtls::connection) by accept() and async_accept(),
    // close(), is_closed(), local_endpoint() (net::listener, dtls::listener)
    struct listener {
        template<class T>
        static constexpr bool contract = detail::ListenerContract<T>;
    };

    // A socket of datagrams: messages sent and received whole or not at
    // all, both directions and their deadlines (udp::socket,
    // dtls::connection); mixin::datagram_socket gives set_deadline
    struct datagram_socket {
        template<class T>
        static constexpr bool contract = detail::DatagramSocketContract<T>;
    };

    // A server of a protocol: serves an address until close()
    // (dns::name_server, grpc::server, http::server, imap::server,
    // mqtt::broker, ntp::server, pop3::server, smtp::server, snmp::agent,
    // socks5::server, ssh::server): async_serve(address) and close();
    // async_serve(listener), async_serve_tls and async_shutdown are the
    // class's where it has them, and mixin::server gives their thread forms
    // there
    struct server {
        template<class T>
        static constexpr bool contract = detail::ServerContract<T>;
    };

    // A message received with a body: body() the body as an io::reader,
    // async_bytes() and async_text() the body whole for a task, both with
    // one error type E of the member's module that answers message()
    // (http::request, http::response, s3::object); mixin::message_body gives
    // bytes() and text()
    struct message_body {
        template<class T>
        static constexpr bool contract = detail::MessageBodyContract<T>;
    };

    // A reader of server-sent events: next() and async_next() the next
    // event — of a stream that ends, none at its end
    // (expected<optional<event>, io::error>: http::event_reader); of a
    // source that reconnects, an event or the error it gave up with
    // (expected<event, io::error>: http::event_source) — last_event_id(),
    // retry() (optional<duration> where the stream may have set none,
    // duration where one is always in effect)
    struct event_stream_reader {
        template<class T>
        static constexpr bool contract = detail::EventStreamReaderContract<T>;
    };

    // The fields of a message, names to values in the order they came: get,
    // contains, set, add, erase, size, begin/end over pairs of name and value
    // (http::headers, grpc::metadata, query_params). What a value is
    // (headers' "" for none, metadata's nullopt) and how a refusal is told
    // (headers&, a query's expected) are the class's: the contract names the
    // operations and fixes bool, size_t and the pair; mixin::field_map gives
    // empty()
    struct field_map {
        template<class T>
        static constexpr bool contract = detail::FieldMapContract<T>;
    };

    // The side that calls a JSON-RPC 2.0 service: a call, a notification and
    // a batch, each for a task (jsonrpc::client over HTTP, jsonrpc::peer over
    // a stream or a WebSocket); the thread forms of call and batch are the
    // class's, notify's mixin::jsonrpc_caller's
    struct jsonrpc_caller {
        template<class T>
        static constexpr bool contract = detail::JsonrpcCallerContract<T>;
    };

    // A store of mail of an imap::server (and a pop3::server): mailboxes, create, remove, rename, subscribe, open,
    // read, append, store and expunge (with the UIDVALIDITY they check, or
    // without it), each with the result of memory_backend's method of the
    // name (imap::memory_backend, imap::maildir_backend, a store of the
    // program's). authenticate, revision, uid_validity, copy and quota are
    // optional: the value imap::backend carries them where the class has
    // them. A user and a name the store reads come as string_view, a name
    // or a message it may keep as const string&
    struct imap_backend {
        template<class T>
        static constexpr bool contract = detail::ImapBackendContract<T>;
    };
}
