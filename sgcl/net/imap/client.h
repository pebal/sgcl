//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/event.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/imap/criteria.h>
#include <sgcl/net/imap/error.h>   // IWYU pragma: export (API: the client's failures are io::errors of the imap category)
#include <sgcl/net/imap/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/clock.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::imap {
    // How the connection is protected: TLS from the first byte (imaps://,
    // port 993, RFC 8314), STARTTLS required before the credentials go,
    // or none (a test's loopback); automatic is TLS for imaps:// and port
    // 993, STARTTLS for the rest
    enum class security : uint8_t { automatic, tls, starttls, none };

    // The SASL mechanism of the login; automatic chooses by what the
    // options hold and the server offers: OAUTHBEARER, then XOAUTH2, for
    // a token; SCRAM-SHA-256, SCRAM-SHA-1 (each -PLUS over TLS when
    // offered: bound to the channel), AUTHENTICATE PLAIN, then the LOGIN
    // command, then AUTHENTICATE LOGIN, for a password
    enum class mechanism : uint8_t { automatic, plain, login, xoauth2, oauthbearer, login_command, scram_sha1, scram_sha256 };

    // How STORE changes the flags
    enum class store_mode : uint8_t { replace, add, remove };

    // What SORT orders by (RFC 5256 §3, RFC 5957's DISPLAY*)
    enum class order : uint8_t { arrival, cc, date, from, size, subject, to, display_from, display_to };

    // The algorithm of THREAD (RFC 5256)
    enum class threading : uint8_t { references, ordered_subject };

    class client;

    // What fetch() asks for, beside the UID it always does
    struct fetch_options {
        bool flags = true;
        bool envelope = false;
        bool body_structure = false;
        bool size = false;                  // RFC822.SIZE
        bool internal_date = false;
        bool modseq = false;                // CONDSTORE
        vector<string> sections;            // BODY.PEEK[section] each: "" the whole message, "HEADER", "TEXT", "1.2", "HEADER.FIELDS (FROM TO)"
        bool binary = false;                // the sections as BINARY.PEEK (RFC 3516): decoded from their transfer encoding by the server
        bool mark_seen = false;             // BODY[...] instead of BODY.PEEK: the messages marked \Seen
        uint64_t partial_offset = 0;        // <offset.length> of every section
        uint64_t partial_length = 0;        // zero: the whole section
        uint64_t changed_since = 0;         // CHANGEDSINCE (CONDSTORE): only the messages changed past this mod-sequence
    };

    // What list() asks for
    struct list_options {
        string reference;                   // the reference name the pattern is taken under
        bool subscribed = false;            // the subscribed mailboxes only (LIST (SUBSCRIBED), LSUB without LIST-EXTENDED)
        bool special_use = false;           // the special-use mailboxes only (RFC 6154)
        bool status = false;                // each mailbox's status with it (LIST-STATUS, RFC 5819)
    };

    // What select() asks for: EXAMINE, and QRESYNC's state known from an
    // earlier session (RFC 7162 §3.2.5)
    struct select_options {
        bool read_only = false;
        uint32_t uid_validity = 0;          // with modseq: QRESYNC
        uint64_t modseq = 0;
        sequence_set known_uids;            // the UIDs known; empty: every one below UIDNEXT
    };

    namespace detail {
        struct Command;      // src/net/imap/client_state.h (the library's alone)
        struct Done;
        struct ClientImpl;   // src/net/imap/client_state.h
    }

    // An IMAP client connection (RFC 9051, IMAP4rev2, and IMAP4rev1
    // servers): connected and logged in by connect(), then the commands as
    // methods. A handle of one word: copies are the same connection, safe
    // from many tasks and threads (independent commands from several tasks
    // go out pipelined, RFC 9051 §5.5). Messages are named by their UIDs.
    class client {
    public:
        // How the connection is made and the user logged in
        struct options {
            string user;                                    // the login; from the URL's user name when it has one
            crypto::secret_text password;                   // LOGIN or AUTHENTICATE PLAIN; from the URL's password; read for the login, zeroed when it ends
            crypto::secret_text token;                      // an OAuth 2.0 access token: AUTHENTICATE OAUTHBEARER (RFC 7628) or XOAUTH2; the same
            imap::mechanism mechanism = imap::mechanism::automatic;
            imap::security security = imap::security::automatic;
            net::tls::config tls;                           // imaps:// and STARTTLS; the server name the address's host when none is set
            duration timeout = std::chrono::seconds(30);    // the connect and the login together; then each command's wait for its answer; zero: none
            async::stop_token stop;                         // the connect cancelled
            // How the connection is made; tcp::connect by default
            function<async::task<expected<net::connection, io::error>>(const string&, async::stop_token)> dial;
            bool compress = false;                          // COMPRESS=DEFLATE (RFC 4978) when the server offers it
            vector<pair<string, string>> id;                // sent by ID (RFC 2971) when not empty: {"name", "my-app"}
            function<void(const imap::update&)> on_update;  // what the server pushes (EXISTS, EXPUNGE, FETCH, VANISHED, ALERT, BYE), on the task that read it
            size_t max_literal_bytes = size_t(256) << 20;   // the largest literal taken from the server
        };

        client() noexcept = default;   // no session: every operation but operator bool and == throws std::logic_error

        // A connection to "host:port" (143 when none is given; 993 with
        // security::tls), or an imap:// or imaps:// URL whose user name and
        // password log in and whose path names a mailbox to select; logged
        // in when credentials are given
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& address) {
            return async_connect(address, options()).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string address) noexcept;

        static expected<client, io::error> connect(const string& address, const options& o) {
            return async_connect(address, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string address, options o) noexcept;

        // The same over a connection there is (a test's pipe in memory, one
        // through a proxy); TLS (security::tls) or STARTTLS over it as the
        // options say. The transport is closed when it fails
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(net::connection transport, options o);

        // --- the connection ---

        // The server's capabilities, upper-cased ("IMAP4REV2", "IDLE",
        // "AUTH=PLAIN")
        SGCL_API vector<string> capabilities() const;

        // Whether the server has a capability, in any case
        SGCL_API bool has(string_view capability) const;

        // The server's answer to ID (RFC 2971), when options::id asked
        SGCL_API vector<pair<string, string>> server_id() const;

        // Whether the connection is over TLS
        SGCL_API bool is_tls() const;

        // Whether COMPRESS=DEFLATE is on
        SGCL_API bool is_compressed() const;

        // NOOP: the server's pending updates read (EXISTS, EXPUNGE, FETCH)
        // `noop(...)` on this thread, `co_await async_noop(...)` in a task
        expected<void, io::error> noop() const {
            return async_noop().wait();
        }

        async::task<expected<void, io::error>> async_noop() const {
            return _co_simple(_held(), string("NOOP"));
        }

        // LOGOUT, then the connection closed
        // `logout(...)` on this thread, `co_await async_logout(...)` in a task
        expected<void, io::error> logout() const {
            return async_logout().wait();
        }

        async::task<expected<void, io::error>> async_logout() const {
            return _co_logout(_held());
        }

        // The connection closed now, without LOGOUT; the commands in
        // progress end with io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API bool is_closed() const;

        // ENABLE (RFC 5161): the capabilities the server enabled of those
        // asked ("CONDSTORE", "QRESYNC", "UTF8=ACCEPT"); the client turns on
        // IMAP4rev2, UTF8=ACCEPT and QRESYNC by itself when offered
        // `enable(...)` on this thread, `co_await async_enable(...)` in a task
        expected<vector<string>, io::error> enable(const vector<string>& capabilities) const {
            return async_enable(capabilities).wait();
        }

        async::task<expected<vector<string>, io::error>> async_enable(vector<string> capabilities) const {
            return _co_enable(_held(), std::move(capabilities));
        }

        // --- mailboxes ---

        // The mailboxes whose names match the pattern ("*" every one, "%"
        // one level: "INBOX/%"), names in UTF-8, INBOX first
        // `list(...)` on this thread, `co_await async_list(...)` in a task
        SGCL_API expected<vector<list_entry>, io::error> list(const string& pattern = string("*")) const;

        expected<vector<list_entry>, io::error> list(const string& pattern, const list_options& o) const {
            return async_list(pattern, o).wait();
        }

        SGCL_API async::task<expected<vector<list_entry>, io::error>> async_list(string pattern = string("*")) const;

        async::task<expected<vector<list_entry>, io::error>> async_list(string pattern, list_options o) const {
            return _co_list(_held(), std::move(pattern), std::move(o));
        }

        // STATUS of a mailbox: every item the server has (MESSAGES, UIDNEXT,
        // UIDVALIDITY, UNSEEN, DELETED and SIZE, HIGHESTMODSEQ)
        // `status(...)` on this thread, `co_await async_status(...)` in a task
        expected<imap::status, io::error> status(const string& mailbox) const {
            return async_status(mailbox).wait();
        }

        async::task<expected<imap::status, io::error>> async_status(string mailbox) const {
            return _co_status(_held(), std::move(mailbox));
        }

        // CREATE, with a special use (imap::special_use::sent ...,
        // CREATE-SPECIAL-USE) when one is given
        // `create(...)` on this thread, `co_await async_create(...)` in a task
        SGCL_API expected<void, io::error> create(const string& mailbox, const string& use = string()) const;

        SGCL_API async::task<expected<void, io::error>> async_create(string mailbox, string use = string()) const;

        // DELETE
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(const string& mailbox) const {
            return async_remove(mailbox).wait();
        }

        async::task<expected<void, io::error>> async_remove(string mailbox) const {
            return _co_mailbox_command(_held(), string("DELETE"), std::move(mailbox), string());
        }

        // RENAME (INBOX's messages moved into the new name, INBOX staying)
        // `rename(...)` on this thread, `co_await async_rename(...)` in a task
        expected<void, io::error> rename(const string& from, const string& to) const {
            return async_rename(from, to).wait();
        }

        async::task<expected<void, io::error>> async_rename(string from, string to) const {
            return _co_rename(_held(), std::move(from), std::move(to));
        }

        // SUBSCRIBE, UNSUBSCRIBE
        // `subscribe(...)` on this thread, `co_await async_subscribe(...)` in a task
        expected<void, io::error> subscribe(const string& mailbox) const {
            return async_subscribe(mailbox).wait();
        }

        async::task<expected<void, io::error>> async_subscribe(string mailbox) const {
            return _co_mailbox_command(_held(), string("SUBSCRIBE"), std::move(mailbox), string());
        }

        // `unsubscribe(...)` on this thread, `co_await async_unsubscribe(...)` in a task
        expected<void, io::error> unsubscribe(const string& mailbox) const {
            return async_unsubscribe(mailbox).wait();
        }

        async::task<expected<void, io::error>> async_unsubscribe(string mailbox) const {
            return _co_mailbox_command(_held(), string("UNSUBSCRIBE"), std::move(mailbox), string());
        }

        // SELECT (EXAMINE when read_only): the mailbox opened for the
        // commands on messages; with QRESYNC's state, the UIDs expunged and
        // the messages changed since
        // `select(...)` on this thread, `co_await async_select(...)` in a task
        expected<selected, io::error> select(const string& mailbox) const {
            return async_select(mailbox, select_options()).wait();
        }

        expected<selected, io::error> select(const string& mailbox, const select_options& o) const {
            return async_select(mailbox, o).wait();
        }

        async::task<expected<selected, io::error>> async_select(string mailbox) const {
            return _co_select(_held(), std::move(mailbox), select_options());
        }

        async::task<expected<selected, io::error>> async_select(string mailbox, select_options o) const {
            return _co_select(_held(), std::move(mailbox), std::move(o));
        }

        // EXAMINE: select read only
        // `examine(...)` on this thread, `co_await async_examine(...)` in a task
        SGCL_API expected<selected, io::error> examine(const string& mailbox) const;

        SGCL_API async::task<expected<selected, io::error>> async_examine(string mailbox) const;

        // UNSELECT (RFC 3691): the mailbox closed, nothing expunged; CLOSE:
        // the messages marked \Deleted expunged first
        // `unselect(...)` on this thread, `co_await async_unselect(...)` in a task
        expected<void, io::error> unselect() const {
            return async_unselect().wait();
        }

        async::task<expected<void, io::error>> async_unselect() const {
            return _co_unselect(_held(), false);
        }

        // `close_mailbox(...)` on this thread, `co_await async_close_mailbox(...)` in a task
        expected<void, io::error> close_mailbox() const {
            return async_close_mailbox().wait();
        }

        async::task<expected<void, io::error>> async_close_mailbox() const {
            return _co_unselect(_held(), true);
        }

        // What the client knows of the selected mailbox now: SELECT's
        // answer, with the counts the server's updates moved since
        SGCL_API selected mailbox() const;

        // --- messages (by UID) ---

        // UID FETCH: the messages of the set with what the options ask
        // (their flags by default), in the server's order
        // `fetch(...)` on this thread, `co_await async_fetch(...)` in a task
        expected<vector<message>, io::error> fetch(const sequence_set& uids) const {
            return async_fetch(uids, fetch_options()).wait();
        }

        expected<vector<message>, io::error> fetch(const sequence_set& uids, const fetch_options& o) const {
            return async_fetch(uids, o).wait();
        }

        async::task<expected<vector<message>, io::error>> async_fetch(sequence_set uids) const {
            return _co_fetch(_held(), std::move(uids), fetch_options());
        }

        async::task<expected<vector<message>, io::error>> async_fetch(sequence_set uids, fetch_options o) const {
            return _co_fetch(_held(), std::move(uids), std::move(o));
        }

        // The whole message of a UID (BODY.PEEK[]); errc::expunged when the
        // server has none of it
        // `fetch_message(...)` on this thread, `co_await async_fetch_message(...)` in a task
        expected<string, io::error> fetch_message(uint32_t uid) const {
            return async_fetch_message(uid).wait();
        }

        async::task<expected<string, io::error>> async_fetch_message(uint32_t uid) const {
            return _co_fetch_message(_held(), uid);
        }

        // UID SEARCH: the UIDs of the messages the criteria take, ascending;
        // the text form takes IMAP's search keys as written ("UNSEEN FROM
        // alice")
        // `search(...)` on this thread, `co_await async_search(...)` in a task
        expected<vector<uint32_t>, io::error> search(const criteria& c = criteria()) const {
            return async_search(c).wait();
        }

        expected<vector<uint32_t>, io::error> search(const string& keys) const {
            return async_search(keys).wait();
        }

        async::task<expected<vector<uint32_t>, io::error>> async_search(criteria c = criteria()) const {
            return _co_search(_held(), string(detail::CriteriaAccess::text(c)), false);
        }

        async::task<expected<vector<uint32_t>, io::error>> async_search(string keys) const {
            return _co_search(_held(), std::move(keys), true);
        }

        // How many messages the criteria take (ESEARCH's COUNT when the
        // server has it)
        // `count(...)` on this thread, `co_await async_count(...)` in a task
        expected<size_t, io::error> count(const criteria& c = criteria()) const {
            return async_count(c).wait();
        }

        async::task<expected<size_t, io::error>> async_count(criteria c = criteria()) const {
            return _co_count(_held(), string(detail::CriteriaAccess::text(c)));
        }

        // UID SORT (RFC 5256): the UIDs the criteria take in the order
        // asked, ties by arrival; descending reverses every key
        // `sort(...)` on this thread, `co_await async_sort(...)` in a task
        expected<vector<uint32_t>, io::error> sort(const vector<order>& by, const criteria& c = criteria(), bool descending = false) const {
            return async_sort(by, c, descending).wait();
        }

        async::task<expected<vector<uint32_t>, io::error>> async_sort(vector<order> by, criteria c = criteria(), bool descending = false) const {
            return _co_sort(_held(), std::move(by), string(detail::CriteriaAccess::text(c)), descending);
        }

        // UID THREAD (RFC 5256): the messages the criteria take as threads
        // `threads(...)` on this thread, `co_await async_threads(...)` in a task
        expected<vector<thread>, io::error> threads(const criteria& c = criteria(), threading algorithm = threading::references) const {
            return async_threads(c, algorithm).wait();
        }

        async::task<expected<vector<thread>, io::error>> async_threads(criteria c = criteria(), threading algorithm = threading::references) const {
            return _co_threads(_held(), string(detail::CriteriaAccess::text(c)), algorithm);
        }

        // UID STORE: the flags of the messages replaced, added to or
        // removed from; with unchanged_since (CONDSTORE) only the messages
        // not changed past it: the UIDs left alone (MODIFIED) returned
        // `store(...)` on this thread, `co_await async_store(...)` in a task
        expected<vector<uint32_t>, io::error> store(const sequence_set& uids, store_mode mode, const vector<string>& flags, uint64_t unchanged_since = 0) const {
            return async_store(uids, mode, flags, unchanged_since).wait();
        }

        async::task<expected<vector<uint32_t>, io::error>> async_store(sequence_set uids, store_mode mode, vector<string> flags, uint64_t unchanged_since = 0) const {
            return _co_store(_held(), std::move(uids), mode, std::move(flags), unchanged_since);
        }

        // The flags added: `c.add_flags(uids, {imap::flag::seen})`
        // `add_flags(...)` on this thread, `co_await async_add_flags(...)` in a task
        expected<void, io::error> add_flags(const sequence_set& uids, const vector<string>& flags) const {
            return async_add_flags(uids, flags).wait();
        }

        async::task<expected<void, io::error>> async_add_flags(sequence_set uids, vector<string> flags) const {
            return _co_store_void(_held(), std::move(uids), store_mode::add, std::move(flags));
        }

        // `remove_flags(...)` on this thread, `co_await async_remove_flags(...)` in a task
        expected<void, io::error> remove_flags(const sequence_set& uids, const vector<string>& flags) const {
            return async_remove_flags(uids, flags).wait();
        }

        async::task<expected<void, io::error>> async_remove_flags(sequence_set uids, vector<string> flags) const {
            return _co_store_void(_held(), std::move(uids), store_mode::remove, std::move(flags));
        }

        // `set_flags(...)` on this thread, `co_await async_set_flags(...)` in a task
        expected<void, io::error> set_flags(const sequence_set& uids, const vector<string>& flags) const {
            return async_set_flags(uids, flags).wait();
        }

        async::task<expected<void, io::error>> async_set_flags(sequence_set uids, vector<string> flags) const {
            return _co_store_void(_held(), std::move(uids), store_mode::replace, std::move(flags));
        }

        // UID COPY, UID MOVE (RFC 6851; COPY, STORE \Deleted and UID
        // EXPUNGE where the server has no MOVE): the UIDs the messages got
        // there (COPYUID, RFC 4315)
        // `copy(...)` on this thread, `co_await async_copy(...)` in a task
        expected<copy_result, io::error> copy(const sequence_set& uids, const string& mailbox) const {
            return async_copy(uids, mailbox).wait();
        }

        async::task<expected<copy_result, io::error>> async_copy(sequence_set uids, string mailbox) const {
            return _co_copy(_held(), std::move(uids), std::move(mailbox), false);
        }

        // `move(...)` on this thread, `co_await async_move(...)` in a task
        expected<copy_result, io::error> move(const sequence_set& uids, const string& mailbox) const {
            return async_move(uids, mailbox).wait();
        }

        async::task<expected<copy_result, io::error>> async_move(sequence_set uids, string mailbox) const {
            return _co_copy(_held(), std::move(uids), std::move(mailbox), true);
        }

        // EXPUNGE: the messages marked \Deleted removed; of the set alone
        // with UID EXPUNGE (UIDPLUS)
        // `expunge(...)` on this thread, `co_await async_expunge(...)` in a task
        expected<void, io::error> expunge() const {
            return async_expunge().wait();
        }

        expected<void, io::error> expunge(const sequence_set& uids) const {
            return async_expunge(uids).wait();
        }

        async::task<expected<void, io::error>> async_expunge() const {
            return _co_expunge(_held(), sequence_set());
        }

        async::task<expected<void, io::error>> async_expunge(sequence_set uids) const {
            return _co_expunge(_held(), std::move(uids));
        }

        // APPEND: a message added to a mailbox with its flags and date (now
        // when none): its UID there (APPENDUID; 0 when the server gave none)
        // `append(...)` on this thread, `co_await async_append(...)` in a task
        SGCL_API expected<uint32_t, io::error> append(const string& mailbox, const string& message, const vector<string>& flags = {},
                                             const optional<time::datetime>& date = nullopt) const;

        SGCL_API async::task<expected<uint32_t, io::error>> async_append(string mailbox, string message, vector<string> flags = {},
                                                                optional<time::datetime> date = nullopt) const;

        // IDLE (RFC 2177): waits for the server's first updates of the
        // selected mailbox (a new message, an expunge, flags changed), the
        // timeout (29 minutes, under the servers' 30) or the stop, and
        // returns what came (nothing at a timeout or a stop)
        // `idle(...)` on this thread, `co_await async_idle(...)` in a task
        expected<vector<update>, io::error> idle(duration timeout = std::chrono::minutes(29)) const {
            return async_idle(async::stop_token(), timeout).wait();
        }

        expected<vector<update>, io::error> idle(const async::stop_token& stop, duration timeout = std::chrono::minutes(29)) const {
            return async_idle(stop, timeout).wait();
        }

        async::task<expected<vector<update>, io::error>> async_idle(duration timeout = std::chrono::minutes(29)) const {
            return _co_idle(_held(), async::stop_token(), timeout);
        }

        async::task<expected<vector<update>, io::error>> async_idle(async::stop_token stop, duration timeout = std::chrono::minutes(29)) const {
            return _co_idle(_held(), std::move(stop), timeout);
        }

        // --- the rest ---

        // NAMESPACE (RFC 2342)
        // `namespaces(...)` on this thread, `co_await async_namespaces(...)` in a task
        expected<imap::namespaces, io::error> namespaces() const {
            return async_namespaces().wait();
        }

        async::task<expected<imap::namespaces, io::error>> async_namespaces() const {
            return _co_namespaces(_held());
        }

        // GETQUOTAROOT (RFC 9208): the quota roots of a mailbox with their
        // resources
        // `quota(...)` on this thread, `co_await async_quota(...)` in a task
        SGCL_API expected<vector<imap::quota>, io::error> quota(const string& mailbox = string("INBOX")) const;

        SGCL_API async::task<expected<vector<imap::quota>, io::error>> async_quota(string mailbox = string("INBOX")) const;

        // A command the class has no method for, as written after the tag
        // ("XLIST \"\" *", "GETMETADATA ..."): its untagged responses as
        // they came (literals inline), or the error of its NO or BAD
        // `command(...)` on this thread, `co_await async_command(...)` in a task
        expected<vector<string>, io::error> command(const string& line) const {
            return async_command(line).wait();
        }

        async::task<expected<vector<string>, io::error>> async_command(string line) const {
            return _co_raw(_held(), std::move(line));
        }

        // The unseen messages of a mailbox whole, with their flags and
        // envelopes, in one call: SELECT, UID SEARCH UNSEEN, UID FETCH; the
        // messages stay unseen (BODY.PEEK)
        // `fetch_unseen(...)` on this thread, `co_await async_fetch_unseen(...)` in a task
        SGCL_API expected<vector<message>, io::error> fetch_unseen(const string& mailbox = string("INBOX")) const;

        SGCL_API async::task<expected<vector<message>, io::error>> async_fetch_unseen(string mailbox = string("INBOX")) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_c;
        }

        // The same session (state identity, RULES §4 "Shape of types"): a
        // copy equals its original, two empty clients are equal
        friend bool operator==(const client& a, const client& b) noexcept {
            return a._c == b._c;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit client(tracked_ptr<detail::ClientImpl> c) noexcept
        : _c(std::move(c)) {
        }

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::ClientImpl>& w) noexcept
        : _c(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ClientImpl>& _handle_word() noexcept {
            return _c;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ClientImpl>& _handle_word() const noexcept {
            return _c;
        }

        // The session, or the logic_error of an empty client at the call
        // (DESIGN 782): one test of the word every operation loads anyway
        const tracked_ptr<detail::ClientImpl>& _held() const {
            return io::detail::held(_c, "net::imap::client");
        }

        tracked_ptr<detail::ClientImpl> _c;

        using Done = detail::Done;

        // --- connect -----------------------------------------------------------

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string address, net::connection transport, options o) noexcept;

        // The dial's source stopped when the program's token is
        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_capability(tracked_ptr<detail::ClientImpl> c) noexcept;

        // The login by the mechanism chosen: the capabilities of the tagged
        // OK when it gave them
        SGCL_API static async::task<expected<std::string, io::error>> _co_login(tracked_ptr<detail::ClientImpl> c, options o) noexcept;

        SGCL_API static io::error _auth_error(const io::error& e) noexcept;

        SGCL_API static async::task<expected<std::string, io::error>> _co_authenticate(tracked_ptr<detail::ClientImpl> c, const char* name, crypto::secret_text first, bool login,
                                                                              options o, optional<sasl::scram_client> scram = nullopt) noexcept;

        // --- simple commands -------------------------------------------------------

        SGCL_API static async::task<expected<void, io::error>> _co_simple(tracked_ptr<detail::ClientImpl> c, string name) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_logout(tracked_ptr<detail::ClientImpl> c) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> _co_enable(tracked_ptr<detail::ClientImpl> c, vector<string> caps) noexcept;

        SGCL_API static async::task<expected<vector<list_entry>, io::error>> _co_list(tracked_ptr<detail::ClientImpl> c, string pattern, list_options o) noexcept;

        SGCL_API static async::task<expected<imap::status, io::error>> _co_status(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_mailbox_command(tracked_ptr<detail::ClientImpl> c, string name, string mailbox, string use) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_rename(tracked_ptr<detail::ClientImpl> c, string from, string to) noexcept;

        SGCL_API static async::task<expected<selected, io::error>> _co_select(tracked_ptr<detail::ClientImpl> c, string mailbox, select_options o) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_unselect(tracked_ptr<detail::ClientImpl> c, bool expunge) noexcept;

        // --- FETCH ---------------------------------------------------------------

        SGCL_API static async::task<expected<vector<message>, io::error>> _co_fetch(tracked_ptr<detail::ClientImpl> c, sequence_set uids, fetch_options o) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_fetch_message(tracked_ptr<detail::ClientImpl> c, uint32_t uid) noexcept;

        SGCL_API static async::task<expected<vector<message>, io::error>> _co_fetch_unseen(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept;

        // --- SEARCH, SORT, THREAD ---------------------------------------------------

        // The criteria with CHARSET UTF-8 when they hold 8-bit text and
        // the connection has no UTF-8 of its own
        SGCL_API static void _put_criteria(detail::Command& cmd, std::string_view text, bool raw, const detail::ClientImpl& c);

        SGCL_API static bool _eight_bit(std::string_view s) noexcept;

        SGCL_API static async::task<expected<vector<uint32_t>, io::error>> _co_search(tracked_ptr<detail::ClientImpl> c, string keys, bool raw) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_count(tracked_ptr<detail::ClientImpl> c, string keys) noexcept;

        SGCL_API static async::task<expected<vector<uint32_t>, io::error>> _co_sort(tracked_ptr<detail::ClientImpl> c, vector<order> by, string keys, bool descending) noexcept;

        SGCL_API static async::task<expected<vector<thread>, io::error>> _co_threads(tracked_ptr<detail::ClientImpl> c, string keys, threading alg) noexcept;

        // --- STORE, COPY, MOVE, EXPUNGE, APPEND ------------------------------------

        SGCL_API static void _put_flags(detail::Command& cmd, const vector<string>& flags);

        SGCL_API static bool _valid_flags(const vector<string>& flags) noexcept;

        SGCL_API static async::task<expected<vector<uint32_t>, io::error>> _co_store(tracked_ptr<detail::ClientImpl> c, sequence_set uids, store_mode mode, vector<string> flags,
                                                                            uint64_t unchanged_since) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_store_void(tracked_ptr<detail::ClientImpl> c, sequence_set uids, store_mode mode, vector<string> flags) noexcept;

        SGCL_API static async::task<expected<copy_result, io::error>> _co_copy(tracked_ptr<detail::ClientImpl> c, sequence_set uids, string mailbox, bool move) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_expunge(tracked_ptr<detail::ClientImpl> c, sequence_set uids) noexcept;

        SGCL_API static async::task<expected<uint32_t, io::error>> _co_append(tracked_ptr<detail::ClientImpl> c, string mailbox, string message, vector<string> flags,
                                                                     optional<time::datetime> date) noexcept;

        // --- IDLE ------------------------------------------------------------------

        SGCL_API static async::task<void> _idle_watch(tracked_ptr<detail::ClientImpl> c, async::stop_token stop, time_point until, async::event done,
                                             tracked_ptr<std::atomic<bool>> sent) noexcept;

        SGCL_API static async::task<expected<vector<update>, io::error>> _co_idle(tracked_ptr<detail::ClientImpl> c, async::stop_token stop, duration timeout) noexcept;

        // --- the rest ----------------------------------------------------------------

        SGCL_API static async::task<expected<imap::namespaces, io::error>> _co_namespaces(tracked_ptr<detail::ClientImpl> c) noexcept;

        SGCL_API static async::task<expected<vector<imap::quota>, io::error>> _co_quota(tracked_ptr<detail::ClientImpl> c, string mailbox) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> _co_raw(tracked_ptr<detail::ClientImpl> c, string line) noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::fetch_options) == 64);
    static_assert(alignof(sgcl::net::imap::fetch_options) == 8);
    static_assert(sizeof(sgcl::net::imap::list_options) == 16);
    static_assert(alignof(sgcl::net::imap::list_options) == 8);
    static_assert(sizeof(sgcl::net::imap::select_options) == 48);
    static_assert(alignof(sgcl::net::imap::select_options) == 8);
    static_assert(sizeof(sgcl::net::imap::client) == 8);
    static_assert(alignof(sgcl::net::imap::client) == 8);
    static_assert(sizeof(sgcl::net::imap::client::options) == 864);
    static_assert(alignof(sgcl::net::imap::client::options) == 8);
}
#endif
// ABI layout end
