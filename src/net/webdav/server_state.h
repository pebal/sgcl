//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/webdav/server.h, which the programs see declared only (DESIGN 571
// point 2; hidden by hand: the state is nested in the handle's class)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/webdav/server.h>
#include <src/net/sftp/detail/protocol.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/net/sftp/detail/tree.h>
#include <cerrno>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

#include <cstdint>
#include <functional>

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        namespace sd = sgcl::net::sftp::detail;

        // A path's segments percent-encoded for an href: the unreserved
        // characters and "/" as they are
        SGCL_API std::string dav_escape(std::string_view p);

        // Text for XML 1.0: the markup characters escaped, and what XML
        // cannot carry (a byte that is not UTF-8, a control character but
        // tab, LF and CR, U+FFFE and U+FFFF) as U+FFFD; a file's name on a
        // disk that takes any bytes is one
        SGCL_API std::string dav_xml_escape(std::string_view s);

        // RFC 1123's date of a time in seconds since 1970 (getlastmodified)
        SGCL_API std::string dav_http_date(int64_t secs);

        // RFC 3339's (creationdate)
        SGCL_API std::string dav_iso_date(int64_t secs);

        SGCL_API std::string dav_etag(const sd::Attrs& a);

        // The content type of a name's extension; application/octet-stream otherwise
        SGCL_API std::string_view dav_content_type(std::string_view name);

        // The tree of a server whose root was not there: every call
        // answers the error dir_fs gave (as the walk from a root that
        // failed to open did)
        struct DavMissingRoot {
        public:
            using families = sgcl::families<io::family::file_system>;

            io::error e;

            expected<io::file_info, io::error> stat(string_view) const {
                return io::detail::fail(e);
            }

            expected<vector<io::directory_entry>, io::error> read_dir(string_view) const {
                return io::detail::fail(e);
            }

            expected<vector<byte>, io::error> read_file(string_view) const {
                return io::detail::fail(e);
            }
        };

        // A lock that serves its waiters in the order they came (a ticket
        // lock over a mutex and a condition): a request that lets it go
        // between the steps of a long copy takes a ticket behind those that
        // waited meanwhile, which a plain mutex does not promise (its
        // holder may take it again before a woken waiter runs)
        class DavFairLock {
        public:
            SGCL_API void lock();

            // Taken only when nobody holds it or waits for it: never a wait
            // (a worker's way into the tree, DESIGN 1045)
            SGCL_API bool try_lock();

            SGCL_API void unlock();

            // The holder and the waiters, each counted once (the tests'
            // signal that a request has taken its turn; DESIGN 1085)
            SGCL_API uint64_t queued();

        private:
            std::mutex _m;
            std::condition_variable _cv;
            uint64_t _next = 0;
            uint64_t _serving = 0;
        };

        using DavGuard = std::unique_lock<DavFairLock>;

        // The lock given up and taken again: the waiters before this one go first
        SGCL_API void dav_yield(DavGuard& g);

        struct DavLock {
            std::string token;      // "urn:uuid:..."
            std::string root;       // the locked resource's rel path
            bool deep = false;      // Depth infinity: the whole collection
            std::string owner;      // the owner element's XML, as the client sent it
            int64_t expires = 0;    // seconds since 1970; 0: never
            int64_t timeout = 0;    // the seconds it was given
            std::string principal;  // who took it (server_options::principal); "" without one
            std::string client;     // whose share of max_locks_per_client it counts in (DavRequest::client)
        };

        // The locks of a server: by token, and two indexes over the same
        // locks (pointers to the nodes of the map by token, which never
        // move): by root path, so that the locks of a path, of its
        // ancestors and under it are found by a lookup each and a walk of
        // what matches (never of the whole table), and by deadline, so that
        // expiry pops what has ended. Each client's count, for its share.
        // Every operation O(log L) plus what it hands out (DESIGN 1003)
        class DavLockTable {
        public:
            DavLockTable() = default;
            DavLockTable(const DavLockTable&) = delete;
            DavLockTable& operator=(const DavLockTable&) = delete;

            // The lock of a token, or null
            SGCL_API const DavLock* find(std::string_view token) const noexcept;

            size_t size() const noexcept {
                return _by_token.size();
            }

            // The locks a client holds (its share's count)
            SGCL_API size_t held_by(std::string_view client) const noexcept;

            // A lock added (one of the same token replaced)
            SGCL_API const DavLock& insert(DavLock l);

            // A lock taken off (a reference into the table: gone after it)
            SGCL_API void erase(const DavLock& l);

            // A lock's timeout and deadline set (a refresh)
            SGCL_API void renew(const DavLock& l, int64_t timeout, int64_t expires);

            // The locks whose deadline lies before now dropped, the soonest first
            SGCL_API void expire(int64_t now);

            // f(lock) for the locks that cover rel (dav_covers): those of rel
            // itself, and the deep ones of its ancestors, a lookup each;
            // false when f stopped it (by answering false)
            template<class F>
            bool each_covering(const std::string& rel, F&& f) const {
                if (!_each_at(rel, false, f)) {
                    return false;
                }
                if (_deep == 0) {
                    return true;
                }
                std::string_view r(rel);
                while (!r.empty()) {
                    const size_t slash = r.rfind('/');
                    r = slash == std::string_view::npos ? std::string_view() : r.substr(0, slash);
                    if (!_each_at(r, true, f)) {
                        return false;
                    }
                }
                return true;
            }

            // f(lock) for the locks strictly under rel (dav_inside): one
            // lookup and a walk of those alone
            template<class F>
            bool each_inside(const std::string& rel, F&& f) const {
                ++_steps;
                if (rel.empty()) {
                    for (const DavLock* l : _by_root) {
                        ++_steps;
                        if (!l->root.empty() && !f(*l)) {
                            return false;
                        }
                    }
                    return true;
                }
                std::string prefix;
                prefix.reserve(rel.size() + 1);
                prefix += rel;
                prefix += '/';
                for (auto it = _by_root.lower_bound(Key{prefix, std::string_view()}); it != _by_root.end(); ++it) {
                    ++_steps;
                    if ((*it)->root.compare(0, prefix.size(), prefix) != 0) {
                        break;
                    }
                    if (!f(**it)) {
                        return false;
                    }
                }
                return true;
            }

            // The index's lookups and the locks they walked, so far: the
            // work of the lock operations, as a test counts it
            uint64_t steps() const noexcept {
                return _steps;
            }

        private:
            using Key = pair<std::string_view, std::string_view>;

            // (root, token): a path's locks lie together, those under a
            // path right after its prefix "rel/"
            struct ByRoot {
                using is_transparent = void;

                static Key key(const DavLock* l) noexcept {
                    return Key(l->root, l->token);
                }

                static const Key& key(const Key& k) noexcept {
                    return k;
                }

                template<class A, class B>
                bool operator()(const A& a, const B& b) const noexcept {
                    return key(a) < key(b);
                }
            };

            // (deadline, token): the soonest first
            struct ByDeadline {
                bool operator()(const DavLock* a, const DavLock* b) const noexcept {
                    return a->expires != b->expires ? a->expires < b->expires : a->token < b->token;
                }
            };

            // f(lock) for the locks whose root is root (with deep_only, the deep ones)
            template<class F>
            bool _each_at(std::string_view root, bool deep_only, F& f) const {
                ++_steps;
                for (auto it = _by_root.lower_bound(Key(root, std::string_view())); it != _by_root.end() && (*it)->root == root; ++it) {
                    ++_steps;
                    if ((!deep_only || (*it)->deep) && !f(**it)) {
                        return false;
                    }
                }
                return true;
            }

            std::map<std::string, DavLock, std::less<>> _by_token;
            std::set<const DavLock*, ByRoot> _by_root;
            std::set<const DavLock*, ByDeadline> _by_deadline;    // the locks with a deadline (expires != 0)
            std::map<std::string, size_t, std::less<>> _held;     // a client's locks; a client without any out
            size_t _deep = 0;                                      // the deep locks: none, no ancestor looked up
            mutable uint64_t _steps = 0;
        };

        struct DavSettings {
            std::string prefix;              // the URL path the root is served under ("/dav"), "" for "/"
            bool read_only = false;
            size_t max_body = size_t(1) << 30;
            size_t max_xml_body = size_t(1) << 20;
            uint64_t max_copy_bytes = uint64_t(1) << 30;
            size_t max_copy_entries = 100000;
            size_t max_property_bytes = size_t(16) << 20;
            size_t max_locks_per_client = 1024;
            size_t max_property_bytes_per_client = (size_t(16) << 20) / 10;   // zero: none
            function<bool(const http::request&)> authorize;
            function<string(const http::request&)> principal;
            bool allow_anonymous = false;    // without authorize: false refuses every request (401), true serves every one
        };

        // What one client holds of the dead properties (DESIGN 1248): its
        // properties' bytes, and what its COPYs at work will add
        struct DavClientBytes {
            size_t bytes = 0;
            size_t held = 0;
        };

        // Each client's row, by its key (DavRequest::client); a tree, whose
        // rows stay where they are while others come and go
        using DavClients = std::map<std::string, DavClientBytes, std::less<>>;

        // A dead property: the element PROPFIND gives, and whose share of
        // max_property_bytes_per_client it counts in (the client that set
        // it, or that made it by a COPY): its client's row, never a copy of
        // the key (review D2). The row lives while the property does: the
        // property's bytes (its name, at least "{}" and one character, and
        // its element) are in the row's, and a row is dropped only at zero.
        // A PROPPATCH's new properties have the table's end() until they
        // are the resource's (the request's client's row then)
        struct DavDead {
            std::string xml;
            DavClients::iterator owner;
        };

        using DavProps = std::map<std::string, DavDead>;   // a resource's dead properties: "{ns}name" → its property

        struct DavState {
            DavFairLock lock;                // the tree's calls, the locks, the dead properties
            sd::Tree fs;                     // the tree served (an io::fs) and its files open by number
            DavLockTable locks;              // by token, root and deadline
            std::map<std::string, DavProps> dead;   // dead properties: rel → {"{ns}name" → its property}
            size_t dead_bytes = 0;           // the names' and values' bytes of dead
            // each client's share of the dead properties' bytes (DESIGN 1248):
            // a row while it holds or holds back any, dropped at zero, so at
            // most a row a property and a COPY at work; ordered, never
            // hashed (the clients' keys come from the peers, bounded by
            // net::detail::client_key). The properties refer to their rows
            DavClients dead_clients;
            // the paths a COPY, a MOVE or a DELETE at work holds while it gives
            // the lock up between steps (DavHold): another request that would
            // change one of them, or anything under it, gets 423
            std::vector<std::string> busy;
            size_t dead_held = 0;            // the dead properties' bytes a COPY at work will add, counted against the limit
        };

        // The paths of a request held from its first pause to its end (in
        // DavState::busy), and the dead properties' bytes it will add; let
        // go when it ends, the lock held then (it is declared after the guard)
        struct DavHold {
            DavState& s;
            std::vector<std::string> paths;
            size_t bytes = 0;
            DavClients::iterator row;   // whose share the bytes are held in (hold_bytes; its row, kept while bytes are held)

            explicit DavHold(DavState& state) noexcept
            : s(state) {
            }

            DavHold(const DavHold&) = delete;
            DavHold& operator=(const DavHold&) = delete;

            SGCL_API void add(const std::string& rel);

            // n bytes held against max_property_bytes and against the
            // share of `who` (a COPY's client, whose the copies will be)
            SGCL_API void hold_bytes(size_t n, const std::string& who);

            // What hold_bytes held given back (counted in dead_bytes now)
            SGCL_API void release_bytes() noexcept;

            SGCL_API ~DavHold();
        };

        // A resource holds at most this many dead properties
        inline constexpr size_t DavMaxProperties = 256;
        // A GET's bytes are read and sent in blocks of this size
        inline constexpr size_t DavChunk = 65536;
        // A PUT's body is written in blocks of this size, the lock given up between them
        inline constexpr size_t DavPutChunk = size_t(1) << 20;
        // dav_rel's answer for a path outside the prefix
        inline constexpr int DavOutside = -1;
        // Locks the server holds at most (a new one past them 507; a
        // client's share of them is server_options::max_locks_per_client),
        // and the bytes of a lock's owner element (past them 400): the table
        // is in memory
        inline constexpr size_t DavMaxLocks = 65536;
        inline constexpr size_t DavMaxLockOwner = 4096;
        // A LOCK's body done on the worker at most (server::State::try_handle,
        // DESIGN 1045): an owner element of DavMaxLockOwner bytes with its
        // markup escaped (each '<' or '&' of a text owner as an entity grows
        // it, so twice its bytes) and the lockinfo's envelope; a larger body,
        // up to max_xml_body, is parsed on the blocking pool
        inline constexpr size_t DavInlineLockBody = 8192;
        // A lock's timeout at most: a week (Infinite and longer ones clamped,
        // RFC 4918 §10.7 lets the server choose), so that every lock ends
        inline constexpr int64_t DavMaxLockSeconds = 7 * 24 * 3600;
        // Whether a Depth header's value is "infinity": its letters in any
        // case (RFC 4918 §10.2's literal, case-insensitive by RFC 5234 §2.3)
        SGCL_API bool dav_infinity(std::string_view depth) noexcept;

        // The names of a PUT's and a COPY's work beside a resource (dav_hidden_name), never listed
        inline bool dav_hidden(std::string_view name) noexcept {
            return name.rfind(".dav-part-", 0) == 0 || name.rfind(".dav-aside-", 0) == 0;
        }

        inline int64_t dav_now() noexcept {
#if SGCL_SIMULATION
            return sim::detail::wall_now_ns() / 1000000000;   // the run's wall clock
#else
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
#endif
        }

        SGCL_API int dav_status_of(int e) noexcept;

        // The prefix taken off a decoded path: false for a path outside it
        // ("/x/y" or "/davx/y" under "/dav")
        SGCL_API bool dav_unprefix(std::string_view prefix, std::string& p) noexcept;

        // The request's path as a rel path in the tree: the prefix taken
        // off, percent-decoding undone, resolved within the root;
        // DavOutside for a path outside the prefix
        SGCL_API int dav_rel(DavState& s, std::string_view prefix, std::string_view url_path, std::string& rel, bool follow = true);

        // A path whose last component is not there (a PUT's, a MKCOL's, a
        // Destination's): its parent resolved, the leaf checked. 0, or the
        // status: 404 outside the prefix, 409 for a parent that is not
        // there, 403 for a leaf of "." or ".."
        SGCL_API int dav_new_rel(DavState& s, std::string_view prefix, std::string_view url_path, std::string& rel);

        SGCL_API std::string dav_href(std::string_view prefix, const std::string& rel, bool collection);

        inline bool dav_is_dir(const sd::Attrs& a) noexcept {
            return (a.permissions & S_IFMT) == S_IFDIR;
        }

        // The collection a path is a member of ("" for the root's members)
        SGCL_API std::string dav_parent(const std::string& rel);

        // Whether a lock covers a path: the path is its root, or under a deep one
        SGCL_API bool dav_covers(const DavLock& l, const std::string& rel) noexcept;

        // Whether a path lies strictly under another (everything but the root under the root)
        inline bool dav_inside(const std::string& path, const std::string& rel) noexcept {
            return rel.empty() ? !path.empty() : path.size() > rel.size() && path.compare(0, rel.size(), rel) == 0 && path[rel.size()] == '/';
        }

        // Whether a path is held by a request at work (DavHold): one of its
        // paths, under one, or (subtree) above one
        SGCL_API bool dav_busy(const DavState& s, const std::string& rel, bool subtree) noexcept;

        // The expired locks dropped
        SGCL_API void dav_expire(DavState& s);

        // The locks that cover a path: those of the path, and the deep ones of its ancestors
        SGCL_API std::vector<const DavLock*> dav_locks_on(DavState& s, const std::string& rel);

        // One condition of an If header's list (RFC 4918 §10.4): a state
        // token or an entity tag, maybe negated
        struct DavCondition {
            bool negate = false;
            bool etag = false;          // [entity-tag]; else <state-token>
            std::string value;          // the token (without "<>"), or the tag with its quotes (and W/)
        };

        // An If header's lists, and the conditions of one list, at most: a
        // header past them does not read (400), so that one request cannot
        // make the server resolve thousands of paths under its lock
        inline constexpr size_t DavMaxIfLists = 64;

        // A list of conditions, all of which must hold; tagged with the
        // resource it is of, or none (the request's resources)
        struct DavIfList {
            std::string tag;
            std::vector<DavCondition> conditions;
        };

        // The If header read (RFC 4918 §10.4.2): No-tag-lists, or
        // Tagged-lists, never both. false for one that does not read
        SGCL_API bool dav_parse_if(std::string_view h, std::vector<DavIfList>& out);

        // The tokens a request submits: those of its If header's conditions that are not negated
        SGCL_API std::vector<std::string> dav_submitted(const std::vector<DavIfList>& lists);

        // Whether the If header holds (RFC 4918 §10.4.3): one of its lists
        // all of whose conditions hold. A tagged list is of its resource; a
        // list without a tag is of the request's resources: its token holds
        // when it names a current lock of the request's resource (a COPY's
        // or a MOVE's destination too), of one under it, or of the
        // collection it is a member of (whose lock guards its name, §7.4, as
        // mod_dav reads it), its entity tag when it is the request's
        // resource's. No header holds
        SGCL_API bool dav_if_holds(DavState& s, std::string_view prefix, const std::vector<DavIfList>& lists, const std::string& rel, const std::string* drel);

        // Whether the request may change a path (with subtree, everything
        // under it too): 0 when every lock that covers it (or lies under it)
        // was submitted by the principal that took it; 423 for a lock whose
        // token the request did not submit, 403 for one whose token came
        // from another principal (RFC 4918 §6.4); 423 too for a path a
        // request at work holds (dav_busy). submitted is sorted (a binary
        // search per lock); the locks are found through the table's index,
        // the work O(depth · log L) plus the locks under rel it walks, at
        // most one past those submitted
        SGCL_API int dav_lock_check(DavState& s, const std::string& rel, bool subtree, const std::vector<std::string>& submitted, const std::string& principal);

        // The locks of the path's lockdiscovery: a lock's token shown only to
        // the principal that took it, its root as an href under the prefix
        SGCL_API std::string dav_lockdiscovery(DavState& s, std::string_view prefix, const std::string& rel, const std::string& principal);

        // A property of the resource: its XML, or none when it has no such property
        SGCL_API optional<std::string> dav_live(DavState& s, std::string_view prefix, const std::string& rel, const sd::Attrs& a, std::string_view name,
                                             const std::string& principal);

        SGCL_API const std::vector<std::string_view>& dav_live_names();

        // What a PROPFIND asks: every property, their names, or these
        struct DavAsk {
            enum class kind { all, names, these } k = kind::all;
            std::vector<pair<std::string, std::string>> props;   // namespace, local name
        };

        SGCL_API void dav_response_of(DavState& s, const std::string& prefix, const std::string& rel, const sd::Attrs& a, const DavAsk& ask, const std::string& principal,
                                    std::string& out);

        // --- dead properties: rel's, and with members those of everything under it

        SGCL_API size_t dav_props_bytes(const DavProps& m) noexcept;

        // A client's row of the dead properties' bytes, made at its first
        // (with nothing counted: the caller counts in it at once)
        SGCL_API DavClients::iterator dav_client_row(DavState& s, const std::string& client);

        // bytes of a property given back to its row, dropped at zero
        SGCL_API void dav_client_sub(DavState& s, DavClients::iterator row, size_t bytes) noexcept;

        // What `client` holds and holds back of the dead properties
        SGCL_API size_t dav_client_taken(const DavState& s, const std::string& client) noexcept;

        // A resource's properties taken out of the count (dead_bytes and
        // their clients' shares), before they are erased
        SGCL_API void dav_props_drop(DavState& s, const DavProps& m) noexcept;

        // The keys of s.dead of rel (and of its members), in order
        SGCL_API std::vector<std::string> dav_dead_keys(DavState& s, const std::string& rel, bool members);

        SGCL_API size_t dav_dead_bytes_of(DavState& s, const std::string& rel, bool members);

        SGCL_API void dav_dead_erase(DavState& s, const std::string& rel, bool members);

        // rel's properties (and its members') moved or copied to the same
        // paths under to: moved ones keep their clients, copies are
        // `client`'s (the COPY's), counted in its share
        SGCL_API void dav_dead_carry(DavState& s, const std::string& rel, const std::string& to, bool members, bool move, const std::string& client);

        // --- the trees' work, the lock given up between steps

        // What a COPY may make: its entries and bytes so far against the limits
        struct DavBudget {
            uint64_t max_entries = UINT64_MAX;
            uint64_t max_bytes = UINT64_MAX;
            uint64_t entries = 0;
            uint64_t bytes = 0;

            bool entry() noexcept {
                return ++entries <= max_entries;
            }

            SGCL_API bool take(uint64_t n) noexcept;
        };

        // The entries and bytes a copy of from would make, against the
        // budget: 0, ENOSPC past it, or the tree's errno
        SGCL_API int dav_measure_tree(DavState& s, DavGuard& g, const std::string& from, bool deep, DavBudget& b, int depth = 0);

        // A file's bytes copied, or a collection's tree, within the tree,
        // the lock given up after each block and each entry; ENOSPC past
        // the budget (what was made stays for the caller to remove)
        SGCL_API int dav_copy_tree(DavState& s, DavGuard& g, const std::string& from, const std::string& to, bool deep, DavBudget& b, int depth = 0);

        // A file or a collection's tree removed, the lock given up after each entry
        SGCL_API int dav_remove_tree(DavState& s, DavGuard& g, const std::string& rel, int depth = 0);

        // A random name beside rel (".dav-<kind>-" and 16 hex digits): a
        // PUT's or a COPY's new resource made under it and renamed into
        // place at the end ("part"), a destination set aside while that is
        // done and restored when it fails ("aside")
        SGCL_API std::string dav_hidden_name(const std::string& rel, const char* kind);

        // A lock token: "urn:uuid:" and a random UUID of RFC 4122's
        // version 4 (8-4-4-4-12 hex digits, the version and variant bits set)
        SGCL_API std::string dav_new_token();

        // What a request brings: its method, path, body and the fields the
        // methods read; principal is server_options::principal's answer
        struct DavRequest {
            std::string method;
            std::string path;
            std::string body;      // the body a caller gives (a test's request), when `content` is empty
            string content;        // the body as the server read it: the request's own string, never copied
            std::string depth;
            std::string destination;
            std::string overwrite;
            std::string if_h;
            std::string timeout;
            std::string lock_token;
            std::string host;
            std::string principal;
            std::string range;
            std::string if_range;
            std::string client;    // whose share of the lock table a LOCK, and of the dead properties a PROPPATCH or a COPY, counts in: the principal, the authenticated user or the remote address ("p:", "u:", "a:"); empty: the principal
        };

        // What a request comes to: a status, the headers, the body; for a
        // GET past its first block an open handle whose bytes
        // [stream_at, stream_end) follow the body (dav_read_block, closed
        // by dav_close_stream)
        struct DavOutcome {
            int status = 200;
            std::vector<pair<std::string, std::string>> headers;
            std::string body;
            std::string content_type;
            bool head = false;
            int stream = -1;
            uint64_t stream_at = 0;
            uint64_t stream_end = 0;
            bool cut = false;   // the body short of the length declared (the file shrank): sent, then the connection broken off
        };

        inline std::string dav_multistatus(const std::string& responses) {
            return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:multistatus xmlns:D=\"DAV:\">" + responses + "</D:multistatus>";
        }

        // At most n bytes of a GET's file from at, read under the lock;
        // fewer at its end, none for an error or a file that shrank
        SGCL_API std::string dav_read_block(DavState& s, int handle, uint64_t at, size_t n);

        SGCL_API void dav_close_stream(DavState& s, DavOutcome& o);

        // One request, its tree work done under the state's lock (on a
        // thread of the blocking pool, the tree's calls may block; a short
        // request of the server's own directory on the worker, through
        // server::State::try_handle), given up between the steps of a long
        // copy, removal or write
        SGCL_API DavOutcome dav_handle(DavState& s, const DavSettings& cfg, const DavRequest& q);

        // The same with the state's lock already held by g
        SGCL_API DavOutcome dav_handle(DavState& s, const DavSettings& cfg, const DavRequest& q, DavGuard& g);

        // Whether a request's tree work is a bounded, known number of calls
        // on the tree's files and directories, a bounded parse, and never
        // gives the lock up between steps: OPTIONS, UNLOCK, and a LOCK whose
        // body is at most DavInlineLockBody bytes (the path resolved and
        // lstat'ed, the lock table in memory, at most one empty file made by
        // a LOCK of a new name, the parse of that body). A larger LOCK and
        // PROPPATCH (its body up to max_xml_body) stay on the pool (DESIGN 1045)
        SGCL_API bool dav_short(const DavRequest& q) noexcept;
    }
}

namespace sgcl::inline v1::net::webdav {
    struct server::State {
        // the tree the server made of a root (io::dir_fs), which close()
        // closes; empty for a tree the program gave, which stays its own
        io::fs own_tree;
        std::atomic<bool> closed{false};          // close() called: every request 503
        std::atomic<bool> tree_released{false};   // own_tree closed, once: by close() with none at work, or by the last request out after it
        // the requests past the closed test whose tree work has not ended,
        // on the worker (try_handle) and on the blocking pool (handle) alike:
        // close() lets own_tree go only when it reads 0, else the last of
        // them does (AtWork, server.cpp). Written twice by every request, so
        // on a line of its own, away from own_tree and closed, which every
        // request reads (RULES 6; the padding form of on_worker and on_pool
        // below, which holds whatever the object's alignment)
        [[maybe_unused]] unsigned char _pad_flags[sgcl::config::cache_line_size] = {};
        std::atomic<uint64_t> working{0};
        [[maybe_unused]] unsigned char _pad_working[sgcl::config::cache_line_size] = {};
        detail::DavState dav;   // plain: the server's locks (at most DavMaxLocks), dead properties (at most max_property_bytes) and the paths at work: within the server's limits, one per server (DESIGN 886)
        detail::DavSettings cfg;   // plain: the server's settings, the program's configuration (DESIGN 886)
        // the requests done on the worker (try_handle) and on the blocking
        // pool (handle): the tests' signal of the path taken (DESIGN 1045);
        // written by the workers and by the pool's threads, each on a line of
        // its own, away from cfg, which every request reads (RULES 6)
        [[maybe_unused]] unsigned char _pad_cfg[sgcl::config::cache_line_size] = {};
        std::atomic<uint64_t> on_worker{0};
        [[maybe_unused]] unsigned char _pad_worker[sgcl::config::cache_line_size] = {};
        std::atomic<uint64_t> on_pool{0};
        [[maybe_unused]] unsigned char _pad_pool[sgcl::config::cache_line_size] = {};

        // A request's tree work (dav_handle), counted in working; 503 after close()
        detail::DavOutcome handle(const detail::DavRequest& q);

        // The same on the calling worker, when all three hold: the method's
        // work is short (dav_short), the tree is the server's own directory
        // (own_tree; a program's io::fs may block in any call) and the
        // tree's lock is free at once (DavFairLock::try_lock: nobody holds
        // it or waits for it). Otherwise false and nothing done: the
        // request goes to the blocking pool (DESIGN 1045)
        bool try_handle(const detail::DavRequest& q, detail::DavOutcome& out);

        // own_tree closed, the first call alone
        void release_tree() noexcept;
    };
}
