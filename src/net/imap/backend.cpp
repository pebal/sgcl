//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/backend.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/time/datetime.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/syntax.h>
#include <src/net/imap/backend_state.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        void Watchers::fire(string_view user, string_view name) {
            vector<Watcher> copy;
            {
                std::lock_guard<std::mutex> g(m);
                copy = list;
            }
            for (auto& w : copy) {
                w(user, name);
            }
        }

        uint32_t new_uid_validity() noexcept {
            static std::atomic<uint32_t> last{0};
#if SGCL_SIMULATION
            uint32_t now = uint32_t(sim::detail::wall_now_ns() / 1000000000) & 0x7FFFFFFF;   // the run's wall clock
#else
            uint32_t now = uint32_t(std::time(nullptr)) & 0x7FFFFFFF;
#endif
            if (now == 0) {
                now = 1;
            }
            uint32_t prev = last.load();
            for (;;) {
                const uint32_t next = now > prev ? now : prev + 1;
                if (last.compare_exchange_weak(prev, next)) {
                    return next;
                }
            }
        }

        vector<string> normal_flags(const vector<string>& in) {
            uint8_t sys = 0;
            std::vector<std::string> kw;
            const bool hashed = in.size() > 8;
            std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> seen;
            for (const auto& f : in) {
                const uint8_t b = system_flag(f.as_string_view());
                if (b) {
                    sys |= b;
                    continue;
                }
                if (iequal(f.as_string_view(), "\\Recent") || f.empty() || f.as_string_view()[0] == '\\') {
                    continue;
                }
                // each keyword once whatever its case: a few against each
                // other, more through a set of their upper case (a list of
                // thousands was each against each, under the caller's lock)
                bool dup = false;
                if (hashed) {
                    dup = !seen.insert(to_upper(f.as_string_view())).second;
                } else {
                    for (const auto& k : kw) {
                        dup |= iequal(k, f.as_string_view());
                    }
                }
                if (!dup) {
                    kw.emplace_back(f.as_string_view());
                }
            }
            vector<string> out;
            for (uint8_t b : {FlagSeen, FlagAnswered, FlagFlagged, FlagDeleted, FlagDraft}) {
                if (sys & b) {
                    out.push_back(string(system_flag_name(b)));
                }
            }
            for (const auto& k : kw) {
                out.push_back(string(k));
            }
            return out;
        }

        size_t keyword_count(const vector<string>& flags) noexcept {
            size_t n = 0;
            for (const auto& f : flags) {
                n += !f.empty() && f.as_string_view()[0] != '\\';
            }
            return n;
        }

        bool password_equal(std::string_view given, std::string_view kept) noexcept {
            crypto::sha256 a, b;
            a.update(span<const byte>(reinterpret_cast<const byte*>(given.data()), given.size()));
            b.update(span<const byte>(reinterpret_cast<const byte*>(kept.data()), kept.size()));
            const auto da = a.digest();
            const auto db = b.digest();
            return crypto::constant_time::equal(span<const byte>(da.data(), da.size()), span<const byte>(db.data(), db.size()));
        }
    }

    memory_backend::memory_backend()
    : _s(make_tracked<detail::MemoryState>()) {
    }

    void memory_backend::add_user(const string& user, string_view password) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user, &user);
        u->password = crypto::secret_text(password);   // the one kept before is zeroed by the move
        u->has_password = true;
    }

    void memory_backend::set_quota(const string& user, uint64_t storage_kib, uint64_t messages) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user, &user);
        u->storage_limit = storage_kib;
        u->message_limit = messages;
    }

    bool memory_backend::authenticate(string_view user, string_view password) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto it = _s->users.find(user);
        return it != _s->users.end() && it->second->has_password && detail::password_equal(password, it->second->password.as_string_view());
    }

    auto memory_backend::mailboxes(string_view user) const -> expected<vector<list_entry>, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user);
        vector<list_entry> out;
        for (const auto& [name, mb] : u->mailboxes) {
            list_entry e;
            e.name = name;
            if (!mb->special_use.empty()) {
                e.attributes.push_back(mb->special_use);
            }
            if (_subscribed(*u, name)) {
                e.attributes.push_back(string("\\Subscribed"));
            }
            out.push_back(e);
        }
        for (const auto& s : u->subscriptions) {
            if (u->mailboxes.find(s) == u->mailboxes.end()) {
                list_entry e;
                e.name = s;
                e.attributes = {string("\\NonExistent"), string("\\Subscribed")};
                out.push_back(e);
            }
        }
        return out;
    }

    auto memory_backend::create(string_view user, const string& name, const string& special_use) const -> expected<void, io::error> {
        if (!detail::valid_mailbox_name(name.as_string_view())) {
            return unexpected(detail::imap_error(errc::cannot, "create", name));
        }
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user);
        if (u->mailboxes.find(name) != u->mailboxes.end()) {
            return unexpected(detail::imap_error(errc::already_exists, "create", name));
        }
        u->mailboxes.emplace(name, _new_mailbox(name, special_use));
        return {};
    }

    auto memory_backend::remove(string_view user, string_view name) const -> expected<void, io::error> {
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto u = _user(user);
            if (name == "INBOX") {
                return unexpected(detail::imap_error(errc::cannot, "delete", string(name)));
            }
            auto it = u->mailboxes.find(name);
            if (it == u->mailboxes.end()) {
                return unexpected(detail::imap_error(errc::nonexistent, "delete", string(name)));
            }
            u->mailboxes.erase(it);
        }
        _s->watchers.fire(user, name);
        return {};
    }

    auto memory_backend::rename(string_view user, string_view from, const string& to) const -> expected<void, io::error> {
        if (!detail::valid_mailbox_name(to.as_string_view())) {
            return unexpected(detail::imap_error(errc::cannot, "rename", to));
        }
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto u = _user(user);
            auto it = u->mailboxes.find(from);
            bool children = false;
            for (const auto& [n, mb] : u->mailboxes) {
                children |= detail::is_under(n.as_string_view(), from);
            }
            if (it == u->mailboxes.end() && !children) {
                return unexpected(detail::imap_error(errc::nonexistent, "rename", string(from)));
            }
            if (u->mailboxes.find(to) != u->mailboxes.end()) {
                return unexpected(detail::imap_error(errc::already_exists, "rename", to));
            }
            if (from == "INBOX") {
                tracked_ptr<detail::MemMailbox> inbox = it->second;
                auto moved = _new_mailbox(to, string());
                moved->messages = inbox->messages;
                moved->uid_next = inbox->uid_next;
                moved->highest_modseq = inbox->highest_modseq;
                moved->bytes = inbox->bytes;
                inbox->messages = vector<detail::MemMessage>();
                inbox->bytes = 0;
                inbox->highest_modseq += 1;
                inbox->revision += 1;
                u->mailboxes.emplace(to, moved);
            } else {
                vector<pair<string, tracked_ptr<detail::MemMailbox>>> moving;
                for (const auto& [n, mb] : u->mailboxes) {
                    if (n == from || detail::is_under(n.as_string_view(), from)) {
                        moving.push_back(pair<string, tracked_ptr<detail::MemMailbox>>(n, mb));
                    }
                }
                for (const auto& [n, mb] : moving) {
                    string renamed = to + n.as_string_view().substr(from.size());
                    if (u->mailboxes.find(renamed) != u->mailboxes.end()) {
                        return unexpected(detail::imap_error(errc::already_exists, "rename", renamed));
                    }
                }
                for (const auto& [n, mb] : moving) {
                    string renamed = to + n.as_string_view().substr(from.size());
                    u->mailboxes.erase(n);
                    mb->name = renamed;
                    mb->uid_validity = detail::new_uid_validity();
                    u->mailboxes.emplace(renamed, mb);
                }
            }
        }
        _s->watchers.fire(user, from);
        return {};
    }

    auto memory_backend::subscribe(string_view user, const string& name, bool on) const -> expected<void, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user);
        vector<string> next;
        for (const auto& s : u->subscriptions) {
            if (s != name) {
                next.push_back(s);
            }
        }
        if (on) {
            next.push_back(name);
        }
        u->subscriptions = next;
        return {};
    }

    auto memory_backend::open(string_view user, string_view name) const -> expected<mailbox_contents, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto mb = _find(user, name);
        if (!mb) {
            return unexpected(detail::imap_error(errc::nonexistent, "select", string(name)));
        }
        mailbox_contents c;
        c.uid_validity = mb->uid_validity;
        c.uid_next = mb->uid_next;
        c.highest_modseq = mb->highest_modseq;
        for (const auto& m : mb->messages) {
            c.messages.push_back(m.meta);
        }
        return c;
    }

    uint64_t memory_backend::revision(string_view user, string_view name) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto mb = _find(user, name);
        return mb ? mb->revision : 0;
    }

    auto memory_backend::uid_validity(string_view user, string_view name) const -> expected<uint32_t, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto mb = _find(user, name);
        if (!mb) {
            return unexpected(detail::imap_error(errc::nonexistent, "status", string(name)));
        }
        return mb->uid_validity;
    }

    auto memory_backend::read(string_view user, string_view name, uint32_t uid) const -> expected<string, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto mb = _find(user, name);
        if (!mb) {
            return unexpected(detail::imap_error(errc::nonexistent, "read", string(name)));
        }
        const auto* m = _message(*mb, uid);
        if (!m) {
            return unexpected(detail::imap_error(errc::expunged, "read", string(name)));
        }
        return m->content;
    }

    auto memory_backend::append(string_view user, string_view name, const string& message, const vector<string>& flags,
                                               const time::datetime& date) const -> expected<stored_message, io::error> {
        stored_message out;
        vector<string> normal = detail::normal_flags(flags);   // outside the lock
        if (detail::keyword_count(normal) > detail::memory_max_keywords) {
            return unexpected(detail::imap_error(errc::limit, "append", string("more than 128 keywords")));
        }
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto u = _user(user);
            auto it = u->mailboxes.find(name);
            if (it == u->mailboxes.end()) {
                return unexpected(detail::imap_error(errc::nonexistent, "append", string(name)));
            }
            auto mb = it->second;
            if (u->message_limit || u->storage_limit) {
                uint64_t count = 0, bytes = 0;
                for (const auto& [n, x] : u->mailboxes) {
                    count += x->messages.size();
                    bytes += x->bytes;
                }
                if ((u->message_limit && count + 1 > u->message_limit) || (u->storage_limit && (bytes + message.size() + 1023) / 1024 > u->storage_limit)) {
                    return unexpected(detail::imap_error(errc::over_quota, "append", string(name)));
                }
            }
            if (mb->uid_next == UINT32_MAX) {
                return unexpected(detail::imap_error(errc::limit, "append", string(name)));
            }
            detail::MemMessage m;
            m.meta.uid = mb->uid_next++;
            m.meta.flags = std::move(normal);
            m.meta.modseq = ++mb->highest_modseq;
            m.meta.internal_date = date;
            m.meta.size = message.size();
            m.content = message;
            mb->messages.push_back(m);
            mb->bytes += message.size();
            out = m.meta;
            out.uid_validity = mb->uid_validity;
            out.revision_before = mb->revision;
            mb->revision += 1;
            out.revision_after = mb->revision;
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto memory_backend::store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity) const -> expected<change_result, io::error> {
        change_result out;
        // every change's flags first, outside the lock: one past the
        // keywords a message keeps refuses the whole store
        vector<vector<string>> normal;   // sgcl::vector: the flags hold tracked words
        normal.reserve(changes.size());
        for (const auto& c : changes) {
            normal.push_back(detail::normal_flags(c.flags));
            if (detail::keyword_count(normal.back()) > detail::memory_max_keywords) {
                return unexpected(detail::imap_error(errc::limit, "store", string("more than 128 keywords")));
            }
        }
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto mb = _find(user, name);
            if (!mb) {
                return unexpected(detail::imap_error(errc::nonexistent, "store", string(name)));
            }
            if (uid_validity && mb->uid_validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "store", string(name)));
            }
            out.modseq = ++mb->highest_modseq;
            for (size_t i = 0; i < changes.size(); ++i) {
                auto* m = _message(*mb, changes[i].uid);
                if (m) {
                    m->meta.flags = std::move(normal[i]);
                    m->meta.modseq = out.modseq;
                }
            }
            out.revision_before = mb->revision;
            mb->revision += 1;
            out.revision_after = mb->revision;
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto memory_backend::expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity) const -> expected<change_result, io::error> {
        change_result out;
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto mb = _find(user, name);
            if (!mb) {
                return unexpected(detail::imap_error(errc::nonexistent, "expunge", string(name)));
            }
            if (uid_validity && mb->uid_validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "expunge", string(name)));
            }
            std::vector<uint32_t> gone(uids.begin(), uids.end());
            std::sort(gone.begin(), gone.end());
            vector<detail::MemMessage> keep;
            for (const auto& m : mb->messages) {
                if (std::binary_search(gone.begin(), gone.end(), m.meta.uid)) {
                    mb->bytes -= m.meta.size;
                } else {
                    keep.push_back(m);
                }
            }
            mb->messages = keep;
            out.modseq = ++mb->highest_modseq;
            out.revision_before = mb->revision;
            mb->revision += 1;
            out.revision_after = mb->revision;
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto memory_backend::copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                     uint32_t uid_validity) const -> expected<vector<stored_message>, io::error> {
        vector<stored_message> out;
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto src = _find(user, from);
            auto dst = _find(user, to);
            if (!src) {
                return unexpected(detail::imap_error(errc::nonexistent, "copy", string(from)));
            }
            if (!dst) {
                return unexpected(detail::imap_error(errc::nonexistent, "copy", string(to)));
            }
            if (uid_validity && src->uid_validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "copy", string(from)));
            }
            auto u = _user(user);
            if (u->message_limit || u->storage_limit) {
                uint64_t count = 0, bytes = 0, more = 0, more_bytes = 0;
                for (const auto& [n, x] : u->mailboxes) {
                    count += x->messages.size();
                    bytes += x->bytes;
                }
                for (uint32_t uid : uids) {
                    if (const auto* m = _message(*src, uid)) {
                        ++more;
                        more_bytes += m->meta.size;
                    }
                }
                if (more && ((u->message_limit && count + more > u->message_limit) || (u->storage_limit && (bytes + more_bytes + 1023) / 1024 > u->storage_limit))) {
                    return unexpected(detail::imap_error(errc::over_quota, "copy", string(to)));
                }
            }
            {
                // the UIDs checked first: a copy past the last one copies nothing
                uint64_t count = 0;
                for (uint32_t uid : uids) {
                    count += _message(*src, uid) != nullptr;
                }
                if (count && uint64_t(dst->uid_next) + count > UINT32_MAX) {
                    return unexpected(detail::imap_error(errc::limit, "copy", string(to)));
                }
            }
            uint64_t modseq = 0;   // given once something is copied: a copy of nothing changes nothing
            for (uint32_t uid : uids) {
                const auto* m = _message(*src, uid);
                if (!m) {
                    continue;
                }
                if (dst->uid_next == UINT32_MAX) {
                    return unexpected(detail::imap_error(errc::limit, "copy", string(to)));
                }
                if (!modseq) {
                    modseq = ++dst->highest_modseq;
                }
                detail::MemMessage c = *m;
                c.meta.uid = dst->uid_next++;
                c.meta.modseq = modseq;
                dst->messages.push_back(c);
                dst->bytes += c.meta.size;
                out.push_back(c.meta);
            }
            if (!out.empty()) {   // nothing copied: nothing changed, the revision stays
                const uint64_t before = dst->revision;
                dst->revision += 1;
                for (auto& m : out) {
                    m.revision_before = before;
                    m.revision_after = dst->revision;
                    m.uid_validity = dst->uid_validity;
                }
            }
        }
        _s->watchers.fire(user, to);
        return out;
    }

    auto memory_backend::quota(string_view user) const -> expected<imap::quota, io::error> {
        std::lock_guard<std::mutex> g(_s->m);
        auto u = _user(user);
        imap::quota q;
        uint64_t bytes = 0;
        for (const auto& [n, x] : u->mailboxes) {
            q.messages_used += x->messages.size();
            bytes += x->bytes;
        }
        q.storage_used = (bytes + 1023) / 1024;
        q.storage_limit = u->storage_limit;
        q.messages_limit = u->message_limit;
        return q;
    }

    void memory_backend::_watch(const detail::Watcher& w) const {
        _s->watchers.add(w);
    }

    auto memory_backend::_user(string_view user, const string* kept) const -> tracked_ptr<detail::MemUser> {
        auto it = _s->users.find(user);
        if (it != _s->users.end()) {
            return it->second;
        }
        tracked_ptr u = make_tracked<detail::MemUser>();
        u->mailboxes.emplace(string("INBOX"), _new_mailbox(string("INBOX"), string()));
        _s->users.emplace(kept ? *kept : string(user), u);   // the name kept once, when the user is new
        return u;
    }

    auto memory_backend::_new_mailbox(const string& name, const string& special_use) -> tracked_ptr<detail::MemMailbox> {
        tracked_ptr mb = make_tracked<detail::MemMailbox>();
        mb->name = name;
        mb->special_use = special_use;
        mb->uid_validity = detail::new_uid_validity();
        return mb;
    }

    bool memory_backend::_subscribed(const detail::MemUser& u, string_view name) noexcept {
        for (const auto& s : u.subscriptions) {
            if (s == name) {
                return true;
            }
        }
        return false;
    }

    auto memory_backend::_message(detail::MemMailbox& mb, uint32_t uid) noexcept -> detail::MemMessage* {
        auto& v = mb.messages;
        size_t lo = 0, hi = v.size();
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (v[mid].meta.uid < uid) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo < v.size() && v[lo].meta.uid == uid ? &v[lo] : nullptr;
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        void Watchers::add(const Watcher& w) {
            std::lock_guard<std::mutex> g(m);
            list.push_back(w);
        }

        bool valid_mailbox_name(std::string_view n) noexcept {
            if (n.empty() || n.size() > 1024 || n.front() == '/' || n.back() == '/' || n.find("//") != std::string_view::npos) {
                return false;
            }
            for (unsigned char c : n) {
                if (c < 0x20 || c == 0x7f || c == '%' || c == '*') {
                    return false;
                }
            }
            return valid_utf8(n);
        }
    }

    auto memory_backend::_find(string_view user, string_view name) const -> tracked_ptr<detail::MemMailbox> {
        auto u = _user(user);
        auto it = u->mailboxes.find(name);
        return it == u->mailboxes.end() ? tracked_ptr<detail::MemMailbox>() : it->second;
    }
}

// imap::backend, the value (DESIGN 783, MIXINS.md §8): its operations
// through the table of the store's type, compiled once here
namespace sgcl::inline v1::net::imap {
    namespace detail {
        expected<change_result, io::error> changed(const expected<uint64_t, io::error>& r) {
            if (!r) {
                return unexpected(r.error());
            }
            return change_result{*r, 0, 0};
        }

        namespace {
            // A memory_backend's table is made for its state: the handle
            // made of the state's word for each call (one tracked word on
            // the stack), its own methods called
            struct MemoryAt {
                static memory_backend of(void* o) noexcept {
                    return sgcl::detail::HandleWord::make<memory_backend>(tracked_ptr<MemoryState>(static_cast<MemoryState*>(o)));
                }
            };

            [[noreturn]] void without(const char* op) {
                throw std::logic_error(std::string("sgcl::net::imap::backend: ") + op + " of a store that has none (has_" + op + "() is false)");
            }
        }

        template<>
        const BackendTable& backend_table<MemoryState>() noexcept {
            static constexpr BackendTable table = make_backend_table<memory_backend, MemoryAt>();
            return table;
        }

        bool BackendAccess::has_watch(const backend& b) {
            return b._ops().has_watch;
        }

        void BackendAccess::watch(const backend& b, const Watcher& w) {
            const BackendTable& t = b._ops();
            if (t.watch) {
                t.watch(b._object, w);
            }
        }
    }

    const detail::BackendTable& backend::_ops() const {
        if (!_table) [[unlikely]] {
            io::detail::used_empty_value("net::imap::backend");
        }
        return *_table;
    }

    expected<vector<list_entry>, io::error> backend::mailboxes(string_view user) const {
        return _ops().mailboxes(_object, user);
    }

    expected<void, io::error> backend::create(string_view user, const string& name, const string& special_use) const {
        return _ops().create(_object, user, name, special_use);
    }

    expected<void, io::error> backend::remove(string_view user, string_view name) const {
        return _ops().remove(_object, user, name);
    }

    expected<void, io::error> backend::rename(string_view user, string_view from, const string& to) const {
        return _ops().rename(_object, user, from, to);
    }

    expected<void, io::error> backend::subscribe(string_view user, const string& name, bool on) const {
        return _ops().subscribe(_object, user, name, on);
    }

    expected<mailbox_contents, io::error> backend::open(string_view user, string_view name) const {
        return _ops().open(_object, user, name);
    }

    expected<uint32_t, io::error> backend::uid_validity(string_view user, string_view name) const {
        return _ops().uid_validity(_object, user, name);
    }

    expected<string, io::error> backend::read(string_view user, string_view name, uint32_t uid) const {
        return _ops().read(_object, user, name, uid);
    }

    expected<stored_message, io::error> backend::append(string_view user, string_view name, const string& message, const vector<string>& flags,
                                                       const time::datetime& date) const {
        return _ops().append(_object, user, name, message, flags, date);
    }

    expected<change_result, io::error> backend::store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity) const {
        return _ops().store(_object, user, name, changes, uid_validity);
    }

    expected<change_result, io::error> backend::expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity) const {
        return _ops().expunge(_object, user, name, uids, uid_validity);
    }

    expected<vector<stored_message>, io::error> backend::copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                             uint32_t uid_validity) const {
        return _ops().copy(_object, user, from, uids, to, uid_validity);
    }

    bool backend::has_authenticate() const {
        return _ops().has_authenticate;
    }

    bool backend::authenticate(string_view user, string_view password) const {
        const detail::BackendTable& t = _ops();
        if (!t.authenticate) {
            detail::without("authenticate");
        }
        return t.authenticate(_object, user, password);
    }

    bool backend::has_revision() const {
        return _ops().has_revision;
    }

    uint64_t backend::revision(string_view user, string_view name) const {
        const detail::BackendTable& t = _ops();
        if (!t.revision) {
            detail::without("revision");
        }
        return t.revision(_object, user, name);
    }

    bool backend::has_expunge_check() const {
        return _ops().has_expunge_check;
    }

    bool backend::has_copy() const {
        return _ops().has_copy;
    }

    bool backend::has_quota() const {
        return _ops().has_quota;
    }

    expected<imap::quota, io::error> backend::quota(string_view user) const {
        const detail::BackendTable& t = _ops();
        if (!t.quota) {
            detail::without("quota");
        }
        return t.quota(_object, user);
    }
}
