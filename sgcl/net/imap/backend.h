//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/net/family.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/function.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::imap {
    // What a server keeps mail in, as the server asks it (the methods of
    // memory_backend and maildir_backend, and of a program's own type
    // given to a backend): the users' mailboxes, their messages with
    // UIDs, UIDVALIDITY, flags and mod-sequences, append, store, expunge.
    // The server does the rest of IMAP over it: sequence numbers, the
    // notifications of other sessions, SEARCH, SORT and THREAD, FETCH's
    // sections. Names are UTF-8, "/" the delimiter, INBOX always written
    // so.
    namespace detail {
        // A change's user and mailbox, read for the call (DESIGN 972)
        using Watcher = function<void(string_view, string_view)>;

        // The hook of the module's backends for their changes (a private
        // method each, reached through this friend)
        struct WatchAccess {
            template<class B>
            static auto watch(const B& b, const Watcher& w) -> decltype(b._watch(w)) {
                return b._watch(w);
            }
        };

        // What a program's authenticate is asked with: a type that converts
        // to string_view and to nothing else (never made: a question of the
        // requires-expression below; the call passes the string_view). A
        // form over const string& is not the server's authenticate (RULES
        // 3.17, DESIGN 772): two conversions do not chain, so only the view
        // form answers, and the old form is refused at compile time
        // (OldAuthenticate below, DESIGN 988)
        struct PasswordView {
            operator string_view() const noexcept {
                return string_view();
            }
        };

        // The optional operations of a store, as the table asks for them
        // (named concepts: a requires-expression in a function body crashes
        // Apple clang's AST dump, DESIGN 763 point 1); the user and the
        // names read, string_view, as the contract's (DESIGN 972)
        template<class B>
        concept ViewAuthenticate = requires(B& b, string_view s, PasswordView p) { { b.authenticate(s, p) } -> std::convertible_to<bool>; };

        template<class B>
        concept HasRevision = requires(B& b, string_view s) { { b.revision(s, s) } -> std::convertible_to<uint64_t>; };

        template<class B>
        concept HasUidValidity = requires(B& b, string_view s) { { b.uid_validity(s, s) } -> std::same_as<expected<uint32_t, io::error>>; };

        template<class B>
        concept CheckedStore = requires(B& b, string_view s, const vector<flag_update>& c, uint32_t v) { b.store(s, s, c, v); };

        template<class B>
        concept CheckedExpunge = requires(B& b, string_view s, const vector<uint32_t>& u, uint32_t v) { b.expunge(s, s, u, v); };

        template<class B>
        concept CheckedCopy = requires(B& b, string_view s, const vector<uint32_t>& u, uint32_t v) { b.copy(s, s, u, s, v); };

        template<class B>
        concept PlainCopy = requires(B& b, string_view s, const vector<uint32_t>& u) { b.copy(s, s, u, s); };

        template<class B>
        concept HasQuota = requires(B& b, string_view s) { { b.quota(s) } -> std::same_as<expected<imap::quota, io::error>>; };

        template<class B>
        concept HasWatch = requires(B& b, const Watcher& w) { WatchAccess::watch(b, w); };

        // An optional operation still in the form before DESIGN 972, the
        // user or a name a const string&: a string_view does not make the
        // string (its constructor is explicit, DESIGN 985), so the form
        // above does not match, and the table would leave the store's own
        // operation out without a word (RULES 5 "Nothing silent"): each is
        // refused by a static_assert in make_backend_table naming the form.
        // authenticate's old forms: the user, the password or both a const
        // string& (the password's, before DESIGN 772, refused since 988: a
        // string is no longer made of the view the server passes, DESIGN 985,
        // so the view form cannot be taken for it)
        template<class B>
        concept OldAuthenticate = !ViewAuthenticate<B> && requires(B& b, const string& s) {
            { b.authenticate(s, s) } -> std::convertible_to<bool>;
        };

        template<class B>
        concept OldRevision = !HasRevision<B> && requires(B& b, const string& s) { { b.revision(s, s) } -> std::convertible_to<uint64_t>; };

        template<class B>
        concept OldUidValidity = !HasUidValidity<B> && requires(B& b, const string& s) {
            { b.uid_validity(s, s) } -> std::same_as<expected<uint32_t, io::error>>;
        };

        template<class B>
        concept OldCheckedStore = !CheckedStore<B> && requires(B& b, const string& s, const vector<flag_update>& c, uint32_t v) { b.store(s, s, c, v); };

        template<class B>
        concept OldCheckedExpunge = !CheckedExpunge<B> && requires(B& b, const string& s, const vector<uint32_t>& u, uint32_t v) { b.expunge(s, s, u, v); };

        template<class B>
        concept OldCheckedCopy = !CheckedCopy<B> && requires(B& b, const string& s, const vector<uint32_t>& u, uint32_t v) { b.copy(s, s, u, s, v); };

        template<class B>
        concept OldPlainCopy = !CheckedCopy<B> && !PlainCopy<B> && requires(B& b, const string& s, const vector<uint32_t>& u) { b.copy(s, s, u, s); };

        template<class B>
        concept OldQuota = !HasQuota<B> && requires(B& b, const string& s) { { b.quota(s) } -> std::same_as<expected<imap::quota, io::error>>; };

        // The operations of a store's type, called through the object (a
        // constant per type, one per image: MIXINS.md §8): the ten of the
        // contract, the optional ones where the class has them (else null,
        // and its flag false), uid_validity through open and copy through
        // read and append where the class has neither. The text a store
        // reads is a string_view, the text it may keep a const string&, as
        // in the contract (net/family.h, DESIGN 972)
        struct BackendTable {
            bool (*authenticate)(void* o, string_view user, string_view password);
            expected<vector<list_entry>, io::error> (*mailboxes)(void* o, string_view user);
            expected<void, io::error> (*create)(void* o, string_view user, const string& name, const string& special_use);
            expected<void, io::error> (*remove)(void* o, string_view user, string_view name);
            expected<void, io::error> (*rename)(void* o, string_view user, string_view from, const string& to);
            expected<void, io::error> (*subscribe)(void* o, string_view user, const string& name, bool on);
            expected<mailbox_contents, io::error> (*open)(void* o, string_view user, string_view name);
            uint64_t (*revision)(void* o, string_view user, string_view name);
            expected<uint32_t, io::error> (*uid_validity)(void* o, string_view user, string_view name);
            expected<string, io::error> (*read)(void* o, string_view user, string_view name, uint32_t uid);
            expected<stored_message, io::error> (*append)(void* o, string_view user, string_view name, const string& message, const vector<string>& flags,
                                                         const time::datetime& date);
            expected<change_result, io::error> (*store)(void* o, string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity);
            expected<change_result, io::error> (*expunge)(void* o, string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity);
            expected<vector<stored_message>, io::error> (*copy)(void* o, string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                                uint32_t uid_validity);
            expected<imap::quota, io::error> (*quota)(void* o, string_view user);
            void (*watch)(void* o, const Watcher& w);
            bool has_authenticate;
            bool has_revision;
            bool has_expunge_check;
            bool has_copy;
            bool has_quota;
            bool has_watch;
        };

        // A store's or an expunge's result: a change_result, or a plain
        // mod-sequence (no revisions given: the server reads the revision
        // itself)
        SGCL_INLINE_HOT expected<change_result, io::error> changed(expected<change_result, io::error> r) {
            return r;
        }

        SGCL_API expected<change_result, io::error> changed(const expected<uint64_t, io::error>& r);

        // Where the table finds the store: the object itself
        template<class B>
        struct StoreAt {
            SGCL_INLINE_HOT static B& of(void* o) noexcept {
                return *static_cast<B*>(o);
            }
        };

        // The copy of a store without one: read and append, one by one, with
        // the flags and dates kept; the source's UIDVALIDITY checked against
        // its open
        template<class B>
        expected<vector<stored_message>, io::error> copy_by_append(B& b, string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                                  uint32_t uid_validity) {
            auto src = b.open(user, from);
            if (!src) {
                return unexpected(src.error());
            }
            if (uid_validity && src->uid_validity != uid_validity) {
                return unexpected(imap_error(errc::validity_changed, "copy", string(from)));
            }
            vector<stored_message> out;
            // a failed read or append takes the copies made out of the
            // target again (a failed COPY leaves it as it was, RFC 9051),
            // against the UIDVALIDITY each went into, by a backend whose
            // expunge checks one; another's stay
            auto undo = [&] {
                if constexpr (CheckedExpunge<B>) {
                    for (size_t i = 0; i < out.size();) {
                        const uint32_t v = out[i].uid_validity;
                        vector<uint32_t> group;
                        size_t j = i;
                        for (; j < out.size() && out[j].uid_validity == v; ++j) {
                            group.push_back(out[j].uid);
                        }
                        if (v) {
                            (void)b.expunge(user, to, group, v);
                        }
                        i = j;
                    }
                }
            };
            // the source's messages by UID (its order is the backend's):
            // each UID found in log time
            std::vector<const stored_message*> by_uid;
            by_uid.reserve(src->messages.size());
            for (const auto& x : src->messages) {
                by_uid.push_back(&x);
            }
            std::sort(by_uid.begin(), by_uid.end(), [](const stored_message* a, const stored_message* c) { return a->uid < c->uid; });
            // a read or an append that throws: the copies made taken out as
            // for a failure, and the exception goes on (the server reports
            // it and has the target read again)
            bool undoing = false;   // an undo that throws is not run again
            try {
                for (uint32_t uid : uids) {
                    auto it = std::lower_bound(by_uid.begin(), by_uid.end(), uid, [](const stored_message* a, uint32_t u) { return a->uid < u; });
                    if (it == by_uid.end() || (*it)->uid != uid) {
                        continue;
                    }
                    const stored_message* m = *it;
                    auto text = b.read(user, from, uid);
                    if (!text) {
                        undoing = true;
                        undo();
                        return unexpected(text.error());
                    }
                    auto r = b.append(user, to, *text, m->flags, m->internal_date);
                    if (!r) {
                        undoing = true;
                        undo();
                        return unexpected(r.error());
                    }
                    out.push_back(*r);
                }
            } catch (...) {
                if (!undoing) {
                    undo();
                }
                throw;
            }
            // one copy, one span: the first append's before and the last
            // one's after when they chain, else "read again"
            if (!out.empty()) {
                bool chain = true;
                for (size_t i = 1; i < out.size(); ++i) {
                    chain &= out[i].revision_before == out[i - 1].revision_after;
                }
                const uint64_t before = out[0].revision_before;
                const uint64_t after = chain ? out[out.size() - 1].revision_after : 0;
                for (auto& m : out) {
                    m.revision_before = before;
                    m.revision_after = after;
                }
            }
            return out;
        }

        // The table of a store of type B, found through At (the object
        // itself; a handle made of its state for the library's two)
        template<class B, class At = StoreAt<B>>
        constexpr BackendTable make_backend_table() noexcept {
            static_assert(!OldAuthenticate<B>,
                          "imap_backend: authenticate takes the user as string_view and the password as string_view (DESIGN 772, 972, 988)");
            static_assert(!OldRevision<B>, "imap_backend: revision takes the user and the name as string_view (DESIGN 972)");
            static_assert(!OldUidValidity<B>, "imap_backend: uid_validity takes the user and the name as string_view (DESIGN 972)");
            static_assert(!OldCheckedStore<B>, "imap_backend: the checked store takes the user and the name as string_view (DESIGN 972)");
            static_assert(!OldCheckedExpunge<B>, "imap_backend: the checked expunge takes the user and the name as string_view (DESIGN 972)");
            static_assert(!OldCheckedCopy<B> && !OldPlainCopy<B>, "imap_backend: copy takes the user and the two names as string_view (DESIGN 972)");
            static_assert(!OldQuota<B>, "imap_backend: quota takes the user as string_view (DESIGN 972)");
            BackendTable t{};
            t.mailboxes = [](void* o, string_view u) -> expected<vector<list_entry>, io::error> { return At::of(o).mailboxes(u); };
            t.create = [](void* o, string_view u, const string& n, const string& s) -> expected<void, io::error> { return At::of(o).create(u, n, s); };
            t.remove = [](void* o, string_view u, string_view n) -> expected<void, io::error> { return At::of(o).remove(u, n); };
            t.rename = [](void* o, string_view u, string_view f, const string& to) -> expected<void, io::error> { return At::of(o).rename(u, f, to); };
            t.subscribe = [](void* o, string_view u, const string& n, bool on) -> expected<void, io::error> { return At::of(o).subscribe(u, n, on); };
            t.open = [](void* o, string_view u, string_view n) -> expected<mailbox_contents, io::error> { return At::of(o).open(u, n); };
            t.read = [](void* o, string_view u, string_view n, uint32_t uid) -> expected<string, io::error> { return At::of(o).read(u, n, uid); };
            t.append = [](void* o, string_view u, string_view n, const string& m, const vector<string>& f, const time::datetime& d)
                -> expected<stored_message, io::error> { return At::of(o).append(u, n, m, f, d); };
            // the store and the expunge with the UIDVALIDITY the store
            // checks where it has that form, else without it (it changes
            // whatever mailbox has the name)
            t.store = [](void* o, string_view u, string_view n, const vector<flag_update>& c, uint32_t v) -> expected<change_result, io::error> {
                if constexpr (CheckedStore<B>) {
                    return changed(At::of(o).store(u, n, c, v));
                } else {
                    (void)v;
                    return changed(At::of(o).store(u, n, c));
                }
            };
            t.expunge = [](void* o, string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) -> expected<change_result, io::error> {
                if constexpr (CheckedExpunge<B>) {
                    return changed(At::of(o).expunge(u, n, uids, v));
                } else {
                    (void)v;
                    return changed(At::of(o).expunge(u, n, uids));
                }
            };
            t.uid_validity = [](void* o, string_view u, string_view n) -> expected<uint32_t, io::error> {
                if constexpr (HasUidValidity<B>) {
                    return At::of(o).uid_validity(u, n);
                } else {
                    auto c = At::of(o).open(u, n);
                    if (!c) {
                        return unexpected(c.error());
                    }
                    return c->uid_validity;
                }
            };
            t.copy = [](void* o, string_view u, string_view from, const vector<uint32_t>& uids, string_view to, uint32_t v)
                -> expected<vector<stored_message>, io::error> {
                if constexpr (CheckedCopy<B>) {
                    return At::of(o).copy(u, from, uids, to, v);
                } else if constexpr (PlainCopy<B>) {
                    (void)v;   // a copy without the check: whatever mailbox has the name
                    return At::of(o).copy(u, from, uids, to);
                } else {
                    auto&& b = At::of(o);
                    return copy_by_append(b, u, from, uids, to, v);
                }
            };
            if constexpr (ViewAuthenticate<B>) {
                t.authenticate = [](void* o, string_view u, string_view p) -> bool { return At::of(o).authenticate(u, p); };
            }
            if constexpr (HasRevision<B>) {
                t.revision = [](void* o, string_view u, string_view n) -> uint64_t { return At::of(o).revision(u, n); };
            }
            if constexpr (HasQuota<B>) {
                t.quota = [](void* o, string_view u) -> expected<imap::quota, io::error> { return At::of(o).quota(u); };
            }
            if constexpr (HasWatch<B>) {
                t.watch = [](void* o, const Watcher& w) { WatchAccess::watch(At::of(o), w); };
            }
            t.has_authenticate = ViewAuthenticate<B>;
            t.has_revision = HasRevision<B>;
            t.has_expunge_check = CheckedExpunge<B>;
            t.has_copy = CheckedCopy<B> || PlainCopy<B>;
            t.has_quota = HasQuota<B>;
            t.has_watch = HasWatch<B>;
            return t;
        }

        // One table per type of store (a constant, one per image); the
        // library's two stores' states have theirs defined in the library,
        // where a handle is made of the state (declared beside each handle)
        template<class T>
        const BackendTable& backend_table() noexcept {
            static constexpr BackendTable table = make_backend_table<T>();
            return table;
        }

        struct MemoryState;   // src/net/imap/backend_state.h (the library's alone)

        template<>
        SGCL_API const BackendTable& backend_table<MemoryState>() noexcept;
    }

    namespace detail {
        // The watchers of a backend of the module's: called after a change
        // made through the backend itself (a delivery the program made, or a
        // change of the server's), so that a server tells its sessions
        // (IDLE) at once
        struct Watchers {
            std::mutex m;
            vector<Watcher> list;

            SGCL_API void add(const Watcher& w);

            SGCL_API void fire(string_view user, string_view name);
        };

        // A UIDVALIDITY for a mailbox made now: the seconds of the clock,
        // never the same twice in the process
        SGCL_API uint32_t new_uid_validity() noexcept;

        // The flags as stored: the system flags first in their order, then
        // the keywords, no repeats, "\Recent" left out (the server's own)
        SGCL_API vector<string> normal_flags(const vector<string>& in);

        // The keywords memory_backend keeps on one message: a store or an
        // append past them is errc::limit
        inline constexpr size_t memory_max_keywords = 128;

        // The keywords among flags as normal_flags gives them
        SGCL_API size_t keyword_count(const vector<string>& flags) noexcept;

        // Whether name is under parent ("a/b" under "a")
        inline bool is_under(std::string_view name, std::string_view parent) noexcept {
            return name.size() > parent.size() && name.compare(0, parent.size(), parent) == 0 && name[parent.size()] == '/';
        }

        // A name a store takes: not empty, no empty level, no "%" or "*",
        // no control characters, UTF-8
        SGCL_API bool valid_mailbox_name(std::string_view n) noexcept;

        // Whether a password given is the one kept, in a time that tells
        // nothing of the one kept, not even its length: their SHA-256
        // digests compared in constant time (operator== stops at the first
        // byte that differs, so the time a login takes says how much of a
        // guess was right; secret_text::equals answers at once for another
        // length, so it would tell the length). kept is the view of the
        // store's secret_text, read here and nowhere else
        SGCL_API bool password_equal(std::string_view given, std::string_view kept) noexcept;

        // --- the memory backend's state ---------------------------------

        struct MemMessage {
            stored_message meta;
            string content;
        };

        struct MemMailbox {
            string name;
            string special_use;
            uint32_t uid_validity = 1;
            uint32_t uid_next = 1;
            uint64_t highest_modseq = 1;
            uint64_t revision = 1;
            uint64_t bytes = 0;
            vector<MemMessage> messages;
        };

        struct MemUser {
            crypto::secret_text password;   // the password itself, in the form that zeroes its bytes (DESIGN 761 Q8: a verifier in a package of its own)
            bool has_password = false;
            map<string, tracked_ptr<MemMailbox>> mailboxes;
            vector<string> subscriptions;
            uint64_t storage_limit = 0;   // KiB, 0: none
            uint64_t message_limit = 0;
        };

        struct MemoryState;   // src/net/imap/backend_state.h (the library's alone)
    }

    // Mail in memory: users, their mailboxes and messages on the managed
    // heap, gone with the process (tests, a server of a program's own
    // data). A handle of one word: copies share the mail. Safe from many
    // threads. A user's INBOX is made with the user.
    class memory_backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;

        SGCL_API memory_backend();

        // A user with a password the server's LOGIN and AUTHENTICATE check
        // (when the server has no check_password of its own), and an
        // INBOX; a user already there gets the password (the one kept
        // before zeroed). The password is copied into the store's
        // crypto::secret_text; a literal and a string both pass
        SGCL_API void add_user(const string& user, string_view password) const;

        // Limits of a user's mail: the storage in KiB and the messages, 0
        // for none; an append past one is errc::over_quota
        SGCL_API void set_quota(const string& user, uint64_t storage_kib, uint64_t messages) const;

        // --- what a server asks ---

        // Whether the password is the user's (detail::password_equal: the
        // digests compared, in constant time)
        SGCL_API bool authenticate(string_view user, string_view password) const;

        // The user's mailboxes, with "\\Subscribed" and the special use in
        // their attributes, and the names subscribed without a mailbox
        // ("\\NonExistent")
        SGCL_API expected<vector<list_entry>, io::error> mailboxes(string_view user) const;

        // The name and the special use kept: a string is kept as it is
        SGCL_API expected<void, io::error> create(string_view user, const string& name, const string& special_use) const;

        SGCL_API expected<void, io::error> remove(string_view user, string_view name) const;

        // The mailbox and those under it renamed; INBOX's messages moved
        // into a new mailbox, INBOX left empty (RFC 9051 §6.3.6)
        SGCL_API expected<void, io::error> rename(string_view user, string_view from, const string& to) const;

        SGCL_API expected<void, io::error> subscribe(string_view user, const string& name, bool on) const;

        [[nodiscard]] SGCL_API expected<mailbox_contents, io::error> open(string_view user, string_view name) const;

        // A number that grows with every change of the mailbox (0 for none)
        SGCL_API uint64_t revision(string_view user, string_view name) const;

        // The mailbox's UIDVALIDITY
        SGCL_API expected<uint32_t, io::error> uid_validity(string_view user, string_view name) const;

        SGCL_API expected<string, io::error> read(string_view user, string_view name, uint32_t uid) const;

        // A message added with its flags and date: its UID, mod-sequence
        // and size (a delivery: `mail.append("alice", "INBOX", text)`); the
        // message kept, a string as it is
        SGCL_API expected<stored_message, io::error> append(string_view user, string_view name, const string& message, const vector<string>& flags = {},
                                                   const time::datetime& date = time::datetime::from_unix(time::now().unix_seconds(), time::zone::utc())) const;

        // New flags stored: the mod-sequence they were given, and the
        // mailbox's revision around the change
        SGCL_API expected<change_result, io::error> store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity = 0) const;

        // The messages of the UIDs removed: the mod-sequence of the removal,
        // and the mailbox's revision around it. uid_validity (0: any): the
        // UIDVALIDITY the UIDs are of; a mailbox of another (deleted and
        // made again since) is left as it is, errc::validity_changed
        SGCL_API expected<change_result, io::error> expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity = 0) const;

        // The messages copied into another mailbox, their flags and dates
        // kept: what they became there, in the order of the UIDs given
        SGCL_API expected<vector<stored_message>, io::error> copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                         uint32_t uid_validity = 0) const;

        // What the user's mail takes against the limits set (root "")
        SGCL_API expected<imap::quota, io::error> quota(string_view user) const;

        // The same store (state identity): a copy equals its original, two
        // backends made apart are two stores
        friend bool operator==(const memory_backend& a, const memory_backend& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::WatchAccess;

        // The server's hook for the changes made through this handle
        SGCL_API void _watch(const detail::Watcher& w) const;

        // The user's record, made with an INBOX the first time the name is
        // seen (by any operation, as before): its name then the string kept,
        // the one the caller gave where it gave one (add_user, set_quota),
        // else a copy of the view
        SGCL_API tracked_ptr<detail::MemUser> _user(string_view user, const string* kept = nullptr) const;

        SGCL_API static tracked_ptr<detail::MemMailbox> _new_mailbox(const string& name, const string& special_use);

        SGCL_API tracked_ptr<detail::MemMailbox> _find(string_view user, string_view name) const;

        SGCL_API static bool _subscribed(const detail::MemUser& u, string_view name) noexcept;

        SGCL_API static detail::MemMessage* _message(detail::MemMailbox& mb, uint32_t uid) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT memory_backend(sgcl::detail::FromWord, const tracked_ptr<detail::MemoryState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MemoryState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MemoryState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::MemoryState> _s;
    };

}

namespace sgcl::inline v1::net::imap::detail {
    // What a handle of the module's stores (memory_backend,
    // maildir_backend) gives a backend (io::detail::ValueHandle, DESIGN
    // 783): its state, read through the atomic protocol's word, with the
    // table the library defines for the state's type; specialized beside
    // each handle
    template<class H>
    struct StoreHandle {
        static constexpr bool is = true;
        using state_type = std::remove_cv_t<typename std::remove_cvref_t<decltype(sgcl::detail::HandleWord::word(std::declval<const H&>()))>::element_type>;

        SGCL_INLINE_HOT static io::detail::Bound bind(const H& h) noexcept {
            const auto& w = sgcl::detail::HandleWord::word(h);
            return io::detail::Bound{w, io::detail::object_of(w.get())};
        }
    };
}

namespace sgcl::inline v1::io::detail {
    // A backend made of a memory_backend binds its state (bind.h)
    template<>
    struct ValueHandle<net::imap::memory_backend> : net::imap::detail::StoreHandle<net::imap::memory_backend> {};
}

namespace sgcl::inline v1::net::imap {
    class backend;

    namespace detail {
        // The library's look into a value (imap::server, pop3::server): the
        // watch hook of the library's stores
        struct BackendAccess {
            SGCL_API static bool has_watch(const backend& b);

            SGCL_API static void watch(const backend& b, const Watcher& w);
        };
    }

    // The store of a server, as a value (MIXINS.md §8): the tracked_ptr of
    // what keeps the store, the store, the table of its type's operations;
    // three words, nothing virtual. A copy is the same store; a field, a
    // capture, a coroutine parameter or another thread may hold it. Made
    // from: a memory_backend or a maildir_backend (its state bound, never
    // the handle object: every backend of one handle, or of its copies, is
    // the same store, and the handle may go first); a tracked_ptr or a
    // root_ptr to a store of the program's (held; a null one makes an empty
    // backend); a unique_ptr from make_tracked given as a temporary (taken
    // over); a temporary of the program's store (copied into a managed object
    // of its own). A store of the program's declares net::family::imap_backend
    // in its families line and has the contract's operations (see
    // memory_backend for each); an lvalue of it does not bind (a deleted
    // constructor): make it with make_tracked and pass the tracked_ptr, or
    // give it as a temporary. The default backend is a memory_backend of its
    // own. An empty backend (made of a null pointer): operator bool is false
    // and == compares; every other operation throws std::logic_error at the
    // call (DESIGN 781), and imap::server and pop3::server refuse it with
    // std::invalid_argument when they serve. The optional operations
    // (authenticate, revision, quota) of a store without them throw
    // std::logic_error; has_x() says which the store has. uid_validity and
    // copy of a store without its own are made by the value (through open;
    // through read and append).
    class backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;   // the value is a store itself

        // A memory_backend of its own
        backend()
        : backend(memory_backend()) {
        }

        backend(const backend&) noexcept = default;
        backend(backend&&) noexcept = default;
        backend& operator=(const backend&) noexcept = default;
        backend& operator=(backend&&) noexcept = default;

        // A handle of the library's: its state bound, never the handle object
        template<class H>
        requires io::detail::Handle<H> && io::detail::Lists<H> && sgcl::req::declares<H, net::family::imap_backend>
        SGCL_INLINE_HOT backend(const H& h) noexcept
        : backend(io::detail::bind_handle(h), &detail::backend_table<io::detail::TableType<H>>()) {
        }

        // A tracked_ptr, a root_ptr: the store held; a null pointer makes an
        // empty backend
        template<class T>
        requires io::detail::Lists<T> && sgcl::req::declares<T, net::family::imap_backend>
        SGCL_INLINE_HOT backend(const tracked_ptr<T>& p) noexcept
        : backend(io::detail::bind(p), &detail::backend_table<T>()) {
        }

        template<class T>
        requires io::detail::Lists<T> && sgcl::req::declares<T, net::family::imap_backend>
        SGCL_INLINE_HOT backend(const root_ptr<T>& p) noexcept
        : backend(io::detail::bind(p), &detail::backend_table<T>()) {
        }

        // A unique_ptr from make_tracked, given as a temporary: taken over
        template<class T>
        requires io::detail::Lists<T> && sgcl::req::declares<T, net::family::imap_backend>
        SGCL_INLINE_HOT backend(sgcl::unique_ptr<T>&& u) noexcept
        : backend(io::detail::bind(std::move(u)), &detail::backend_table<T>()) {
        }

        // A temporary of the program's store: copied into a managed object
        // of its own
        template<class R>
        requires io::detail::Temporary<R> && io::detail::Lists<R> && sgcl::req::declares<R, net::family::imap_backend>
        SGCL_INLINE_HOT backend(R&& r) noexcept(io::detail::nothrow_bind<R>())
        : backend(io::detail::bind_temporary(std::forward<R>(r)), &detail::backend_table<io::detail::Plain<R>>()) {
        }

        // An lvalue of a plain store does not bind: make it with make_tracked
        // and pass the tracked_ptr, or give it as a temporary
        template<class R>
        requires io::detail::PlainLvalue<R&> && io::detail::Lists<R> && sgcl::req::declares<R, net::family::imap_backend>
        backend(R&) = delete;

        // A dead slot or frame roots nothing (RULES 3.5)
        SGCL_INLINE_HOT ~backend() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        // The store's operations (memory_backend has each), const as a call
        // through a pointer is: the value is not what they change
        SGCL_API expected<vector<list_entry>, io::error> mailboxes(string_view user) const;

        SGCL_API expected<void, io::error> create(string_view user, const string& name, const string& special_use) const;

        SGCL_API expected<void, io::error> remove(string_view user, string_view name) const;

        SGCL_API expected<void, io::error> rename(string_view user, string_view from, const string& to) const;

        SGCL_API expected<void, io::error> subscribe(string_view user, const string& name, bool on) const;

        [[nodiscard]] SGCL_API expected<mailbox_contents, io::error> open(string_view user, string_view name) const;

        // The mailbox's UIDVALIDITY: the store's own, else its open's
        SGCL_API expected<uint32_t, io::error> uid_validity(string_view user, string_view name) const;

        SGCL_API expected<string, io::error> read(string_view user, string_view name, uint32_t uid) const;

        SGCL_API expected<stored_message, io::error> append(string_view user, string_view name, const string& message, const vector<string>& flags,
                                                           const time::datetime& date) const;

        // uid_validity: the UIDVALIDITY the UIDs are of (0: any); a store
        // that checks it refuses another with errc::validity_changed; one
        // without that form changes whatever mailbox has the name. A store
        // whose result is a plain mod-sequence gives no revisions (0)
        SGCL_API expected<change_result, io::error> store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity = 0) const;

        SGCL_API expected<change_result, io::error> expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity = 0) const;

        // The store's copy, else the messages read and appended one by one
        // (their flags and dates kept; a failure half way takes the copies
        // made out again where the store's expunge checks a UIDVALIDITY)
        SGCL_API expected<vector<stored_message>, io::error> copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                                 uint32_t uid_validity = 0) const;

        // The optional operations: has_x() says whether the store has x;
        // x() of a store without it throws std::logic_error
        SGCL_API bool has_authenticate() const;

        SGCL_API bool authenticate(string_view user, string_view password) const;

        SGCL_API bool has_revision() const;

        SGCL_API uint64_t revision(string_view user, string_view name) const;

        SGCL_API bool has_expunge_check() const;

        SGCL_API bool has_copy() const;

        SGCL_API bool has_quota() const;

        SGCL_API expected<imap::quota, io::error> quota(string_view user) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != nullptr;
        }

        // The same store: the same object (the state of a library store,
        // whichever copy of it made the backend; a temporary of the program's
        // is copied into an object of its own; two empty ones equal)
        SGCL_INLINE_HOT friend bool operator==(const backend& a, const backend& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::BackendAccess;

        // an empty handle, or a null pointer, makes an empty backend
        SGCL_INLINE_HOT backend(io::detail::Bound b, const detail::BackendTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : nullptr) {
        }

        // The table, or the logic_error of an empty backend at the call
        SGCL_API const detail::BackendTable& _ops() const;

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::BackendTable* _table = nullptr;
    };
}

namespace sgcl::inline v1::io::detail {
    // The value is copied, never bound (bind.h)
    template<>
    inline constexpr bool IsValue<net::imap::backend> = true;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::memory_backend) == 8);
    static_assert(alignof(sgcl::net::imap::memory_backend) == 8);
    static_assert(sizeof(sgcl::net::imap::backend) == 24);
    static_assert(alignof(sgcl::net::imap::backend) == 8);
}
#endif
// ABI layout end
