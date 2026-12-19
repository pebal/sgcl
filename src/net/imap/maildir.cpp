//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/maildir.h (DESIGN 570: the compiled library; tools/move_bodies.py)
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
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/lock.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/maildir.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/imap/detail/syntax.h>
#include <src/net/imap/detail/maildir_names.h>
#include <src/net/imap/maildir_state.h>
#include <sgcl/core/detail/bytes.h>   // IWYU pragma: keep (needed by the simulation variant)
#include <sgcl/core/detail/park.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <dirent.h>
#include <fcntl.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        bool dir_empty(const std::string& dir) noexcept {
            DIR* d = ::opendir(dir.c_str());
            if (!d) {
                return false;
            }
            bool empty = true;
            while (struct dirent* de = ::readdir(d)) {
                if (de->d_name[0] != '.') {
                    empty = false;
                    break;
                }
            }
            ::closedir(d);
            return empty;
        }

        uint64_t MdSpan::after(const std::string& dir, MdFolder& f) const noexcept {
            const MdStamp s = stamp_of(dir);
            if (moved || s.fresh != fresh || !dir_empty(dir + "/new")) {
                f.stamp.fresh = -2;   // the next sync reads the folder
                return 0;
            }
            return revision_of(s);
        }

        MdLock::MdLock(const std::string& dir, const char* name) noexcept {
            const std::string path = dir + "/" + name;
            auto f = io::open(string(path), io::open_flags::read | io::open_flags::write | io::open_flags::create, io::permissions(0600));
            if (!f) {
                _failure = f.error();
                return;
            }
            auto held = io::lock_file(*f);
            if (!held) {
                _failure = held.error();
                (void)f->close();
                return;
            }
            _held = std::move(*held);
        }

        MdLock::~MdLock() {
            if (_held) {
                io::file f = _held.file();
                (void)_held.unlock();
                (void)f.close();
            }
        }

        uint64_t crlf_size(std::string_view s) noexcept {
            uint64_t bare = 0;
            for (size_t i = 0; i < s.size(); ++i) {
                bare += uint64_t(s[i] == '\n') & uint64_t(i == 0 || s[i - 1] != '\r');
            }
            return s.size() + bare;
        }

        void fsync_dir(const std::string& path) noexcept {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                sgcl::detail::parked([&] { ::fsync(fd); });   // waits for the medium: parked (DESIGN 598)
                ::close(fd);
            }
        }

        std::string unique_base(uint64_t size, uint64_t crlf) {
            static std::atomic<uint64_t> counter{0};
#if SGCL_SIMULATION
            // a run's: its wall clock, its process id, its own count and its
            // machine's name (the same seed, the same names); on a thread
            // outside the run the process's count and host name, the clock
            // still the run's (DESIGN 909)
            const bool run = sim::detail::running() && sim::detail::on_world_thread();
            const int64_t ns = sim::detail::wall_now_ns();
            struct timeval tv;
            tv.tv_sec = time_t(ns / 1000000000);
            tv.tv_usec = suseconds_t(ns / 1000 % 1000000);
            const int pid = sim::detail::process_id();
            const uint64_t q = run ? sim::detail::count_next(sim::detail::KeyMaildir) : counter.fetch_add(1) + 1;
            char host[256] = {0};
            if (run) {
                const std::string m = sim::detail::machine_hostname();
                sgcl::detail::copy_bytes(host, m.data(), std::min(m.size(), sizeof(host) - 1));
            } else {
                ::gethostname(host, sizeof(host) - 1);
            }
#else
            struct timeval tv;
            ::gettimeofday(&tv, nullptr);
            const int pid = ::getpid();
            const uint64_t q = counter.fetch_add(1) + 1;
            char host[256] = {0};
            ::gethostname(host, sizeof(host) - 1);
#endif
            std::string h;
            for (const char* p = host; *p; ++p) {
                if (*p == '/') {
                    h += "\\057";
                } else if (*p == ':') {
                    h += "\\072";
                } else {
                    h += *p;
                }
            }
            if (h.empty()) {
                h = "localhost";
            }
            return std::to_string(tv.tv_sec) + ".M" + std::to_string(tv.tv_usec) + "P" + std::to_string(pid) + "Q" + std::to_string(q) + "." + h +
                   ",S=" + std::to_string(size) + ",W=" + std::to_string(crlf);
        }

        bool md_letters(const vector<string>& flags, std::vector<std::string>& keywords, bool& keywords_changed, std::string& out) {
            out.clear();
            for (const auto& f : flags) {
                std::string_view v = f.as_string_view();
                char c = 0;
                if (iequal(v, "\\Seen")) {
                    c = 'S';
                } else if (iequal(v, "\\Answered")) {
                    c = 'R';
                } else if (iequal(v, "\\Flagged")) {
                    c = 'F';
                } else if (iequal(v, "\\Deleted")) {
                    c = 'T';
                } else if (iequal(v, "\\Draft")) {
                    c = 'D';
                } else if (!v.empty() && v[0] != '\\') {
                    size_t i = 0;
                    while (i < keywords.size() && !iequal(keywords[i], v)) {
                        ++i;
                    }
                    if (i == keywords.size()) {
                        if (keywords.size() >= 26) {
                            return false;
                        }
                        keywords.emplace_back(v);
                        keywords_changed = true;
                    }
                    c = char('a' + i);
                }
                if (c && out.find(c) == std::string::npos) {
                    out += c;
                }
            }
            std::sort(out.begin(), out.end());
            return true;
        }
    }

    maildir_backend::maildir_backend(string_view root)
    : _s(make_tracked<detail::MaildirState>()) {
        _s->root = std::string(root);
        while (_s->root.size() > 1 && _s->root.back() == '/') {
            _s->root.pop_back();
        }
        ::mkdir(_s->root.c_str(), 0700);
    }

    auto maildir_backend::add_user(string_view user, string_view password) const -> expected<void, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(detail::imap_error(errc::cannot, "add_user", string(user)));
        }
        const std::string dir = _user_dir(user);
        if (int e = detail::make_maildir(dir)) {
            return unexpected(detail::sys_error(e, "mkdir", dir));
        }
        std::lock_guard<std::mutex> g(_s->m);
        auto& u = _s->users[std::string(user)];
        u.password = crypto::secret_text(password);   // the one kept before is zeroed by the move
        u.has_password = !password.empty();
        return {};
    }

    void maildir_backend::set_quota(string_view user, uint64_t storage_kib, uint64_t messages) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto& u = _s->users[std::string(user)];
        u.storage_limit = storage_kib;
        u.message_limit = messages;
    }

    bool maildir_backend::authenticate(string_view user, string_view password) const {
        std::lock_guard<std::mutex> g(_s->m);
        auto it = _s->users.find(std::string(user));
        return it != _s->users.end() && it->second.has_password && detail::password_equal(password, it->second.password.as_string_view());
    }

    auto maildir_backend::remove(string_view user, string_view name) const -> expected<void, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("delete", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "delete", string(name)));
        }
        if (name == "INBOX") {
            return unexpected(detail::imap_error(errc::cannot, "delete", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "delete", string(name)));
        }
        // out of sight first (a rename), then removed
#if SGCL_SIMULATION
        const std::string gone = _user_dir(user) + "/..DELETED." + std::to_string(sim::detail::process_id()) + "." + std::to_string(sim::detail::wall_now_ns() / 1000000000) + "." + std::to_string(_count());
#else
        const std::string gone = _user_dir(user) + "/..DELETED." + std::to_string(::getpid()) + "." + std::to_string(std::time(nullptr)) + "." + std::to_string(_count());
#endif
        if (::rename(dir.c_str(), gone.c_str()) != 0) {
            return unexpected(detail::sys_error(errno, "rename", dir));
        }
        auto removed = io::remove_all(string(gone));   // through descriptors: no depth left behind (DESIGN 545, 550)
        _forget(dir);
        _s->watchers.fire(user, name);
        if (!removed) {
            // the folder is gone from the store, but something in it
            // stayed on the disk under the name it was renamed to
            return unexpected(detail::sys_error(removed.error().code().value(), "delete", gone));
        }
        return {};
    }

    auto maildir_backend::rename(string_view user, string_view from, string_view to) const -> expected<void, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("rename", user));
        }
        if (!_name_ok(from)) {
            return unexpected(detail::imap_error(errc::nonexistent, "rename", string(from)));
        }
        if (!detail::valid_mailbox_name(to) || to == "INBOX" || detail::folder_dir_name(to).size() >= 255) {
            return unexpected(detail::imap_error(to == "INBOX" ? errc::already_exists : errc::cannot, "rename", string(to)));
        }
        const std::string src = _folder_dir(user, from);
        const std::string dst = _folder_dir(user, to);
        if (!detail::is_dir(src + "/cur") && !_has_children(user, from)) {
            return unexpected(detail::imap_error(errc::nonexistent, "rename", string(from)));
        }
        if (detail::is_dir(dst)) {
            return unexpected(detail::imap_error(errc::already_exists, "rename", string(to)));
        }
        if (from == "INBOX") {
            // INBOX's messages into a new folder, INBOX left empty; the
            // lock and the read first, so that a refusal leaves nothing
            // made; the watchers told once the locks are let go (a
            // server's watcher reads INBOX again)
            {
                auto f = _folder(src);
                std::lock_guard<std::mutex> g(f->m);
                detail::MdLock lock(src);
                if (!lock.ok()) {
                    return unexpected(lock.failure());
                }
                if (auto e = _sync(*f, lock); !e) {
                    return unexpected(e.error());
                }
                if (int e = detail::make_maildir(dst)) {
                    return unexpected(detail::sys_error(e, "mkdir", dst));
                }
                detail::write_file(dst + "/maildirfolder", "", false);
                for (const auto& m : f->msgs) {
                    const std::string a = src + (m.in_new ? "/new/" : "/cur/") + m.base + (m.in_new ? "" : ":2," + m.letters);
                    const std::string b = dst + "/cur/" + m.base + ":2," + m.letters;
                    ::rename(a.c_str(), b.c_str());
                }
                if (!f->keywords.empty()) {
                    _write_keywords(dst, f->keywords);
                }
                f->msgs.clear();
                f->modseq += 1;
                _write_uidlist(*f);
            }
            _s->watchers.fire(user, from);
            return {};
        }
        // the folder and those under it: every ".from" and ".from.*"
        const std::string user_dir = _user_dir(user);
        const std::string from_dir = detail::folder_dir_name(from);
        const std::string to_dir = detail::folder_dir_name(to);
        DIR* d = ::opendir(user_dir.c_str());
        std::vector<std::string> moving;
        if (d) {
            while (struct dirent* de = ::readdir(d)) {
                std::string n = de->d_name;
                if (n == "." + from_dir || n.rfind("." + from_dir + ".", 0) == 0) {
                    moving.push_back(n);
                }
            }
            ::closedir(d);
        }
        for (const auto& n : moving) {
            const std::string renamed = "." + to_dir + n.substr(from_dir.size() + 1);
            if (renamed.size() > 255) {
                return unexpected(detail::imap_error(errc::cannot, "rename", string(to)));   // a folder under it past the name's limit: nothing moved
            }
            struct stat st;
            if (::lstat((user_dir + "/" + renamed).c_str(), &st) == 0) {
                return unexpected(detail::imap_error(errc::already_exists, "rename", string(to)));   // anything there, a file too: nothing moved
            }
        }
        // one new UIDVALIDITY for every folder moved (each new name's
        // greater than every one given before, as the rule asks), taken
        // before anything moves: refused, nothing moved, and one
        // synced record, not one per folder
        bool any_folder = false;
        for (const auto& n : moving) {
            any_folder |= detail::is_dir(user_dir + "/" + n + "/cur");
        }
        uint32_t validity = 0;
        if (any_folder) {
            auto v = detail::next_uid_validity(user_dir);
            if (!v) {
                return unexpected(v.error());
            }
            validity = *v;
        }
        // one folder moved, its locks let go on return (the watchers
        // are told after, outside them): the error, or none
        auto move_one = [&](const std::string& n) -> optional<io::error> {
            const std::string renamed = "." + to_dir + n.substr(from_dir.size() + 1);
            const std::string a = user_dir + "/" + n, b = user_dir + "/" + renamed;
            // both folders' mutexes (a session that opens the new name
            // meanwhile waits on them, not on the file lock), then the
            // lock taken before the rename: it goes with the folder, and
            // a refusal leaves this folder where it was
            auto fa = _folder(a);
            std::lock_guard<std::mutex> ga(fa->m);
            _forget(a);   // before b's is taken: b may be under a ("A" to "A/x")
            auto fb = _folder(b);
            // rules-lint: ok two folders, never one: the source a's lock, then the target b's, b another name whose absence rename checked before it moved anything (already_exists), the source always taken first
            std::lock_guard<std::mutex> gb(fb->m);
            const bool folder = detail::is_dir(a + "/cur");
            optional<detail::MdLock> lock;   // a folder's (a directory that is none has no list to guard)
            if (folder) {
                lock.emplace(a);
                if (!lock->ok()) {
                    return lock->failure();
                }
            }
            // the new UIDVALIDITY (the UIDs of the old name do not carry
            // over) written into the folder's list before it moves, so
            // that the list moves with it: not written, this folder
            // stays where it was; a move that then fails writes the old
            // one back. A directory of the name that is no folder (a
            // level without mail of its own) just moves
            uint32_t old_validity = 0;
            if (folder) {
                if (auto e = _sync(*fa, *lock); !e) {
                    return e.error();
                }
                old_validity = fa->validity;
                fa->validity = validity;
                if (auto e = _write_uidlist(*fa); !e) {
                    fa->validity = old_validity;
                    fa->loaded = false;   // read again from its list
                    return e.error();
                }
            }
            if (::rename(a.c_str(), b.c_str()) != 0) {
                const int e = errno;
                if (folder) {
                    // the UIDs and messages under the old one as they were
                    fa->validity = old_validity;
                    if (!_write_uidlist(*fa)) {
                        fa->loaded = false;
                    }
                }
                return detail::sys_error(e, "rename", a);
            }
            {
                // an entry another call made for the old name meanwhile
                // (only that name: b may be under it)
                std::lock_guard<std::mutex> gs(_s->m);
                _s->folders.erase(a);
            }
            return nullopt;
        };
        size_t moved = 0;
        for (const auto& n : moving) {
            if (auto e = move_one(n)) {
                if (moved) {
                    _s->watchers.fire(user, from);   // the folders moved before it stay moved: a server reads them again
                }
                return unexpected(*e);
            }
            ++moved;
        }
        _s->watchers.fire(user, from);
        return {};
    }

    auto maildir_backend::subscribe(string_view user, string_view name, bool on) const -> expected<void, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("subscribe", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::cannot, "subscribe", string(name)));
        }
        const std::string dir = _user_dir(user);
        std::lock_guard<std::mutex> g(_s->m);
        std::vector<std::string> subs = _subscriptions(dir);
        subs.erase(std::remove(subs.begin(), subs.end(), std::string(name)), subs.end());
        if (on) {
            subs.emplace_back(name);
        }
        std::string text;
        for (const auto& s : subs) {
            text += s;
            text += '\n';
        }
        if (int e = detail::write_file(dir + "/subscriptions", text, false)) {
            return unexpected(detail::sys_error(e, "write", dir + "/subscriptions"));
        }
        return {};
    }

    auto maildir_backend::uid_validity(string_view user, string_view name) const -> expected<uint32_t, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("status", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "status", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "status", string(name)));
        }
        auto f = _folder(dir);
        std::lock_guard<std::mutex> g(f->m);
        if (!_fresh(*f)) {
            detail::MdLock lock(dir);
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
        }
        return f->validity;
    }

    auto maildir_backend::append(string_view user, string_view name, string_view message, const vector<string>& flags,
                                               const time::datetime& date) const -> expected<stored_message, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("append", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "append", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            if (name == "INBOX") {
                if (int e = detail::make_maildir(dir)) {
                    return unexpected(detail::sys_error(e, "mkdir", dir));
                }
            } else {
                return unexpected(detail::imap_error(errc::nonexistent, "append", string(name)));
            }
        }
        const std::string text = detail::crlf(message);
        if (auto q = _check_quota(user, 1, text.size()); !q) {
            return unexpected(q.error());
        }
        const std::string base = detail::unique_base(text.size(), text.size());   // written with CRLF
        const std::string tmp = dir + "/tmp/" + base;
        if (int e = detail::write_file(tmp + ".part", text, true)) {
            return unexpected(detail::sys_error(e, "write", tmp));
        }
        ::rename((tmp + ".part").c_str(), tmp.c_str());
        struct timeval tv[2];
        tv[0].tv_sec = tv[1].tv_sec = time_t(date.unix_seconds());
        tv[0].tv_usec = tv[1].tv_usec = 0;
        ::utimes(tmp.c_str(), tv);
        stored_message out;
        {
            auto f = _folder(dir);
            std::lock_guard<std::mutex> g(f->m);
            detail::MdLock lock(dir);
            if (!lock.ok()) {
                ::unlink(tmp.c_str());
                return unexpected(lock.failure());
            }
            detail::MdSpan span(dir);   // the revision before (a delivery not yet taken in moves it)
            if (auto e = _sync(*f, lock); !e) {
                ::unlink(tmp.c_str());
                return unexpected(e.error());
            }
            span.synced(dir);
            std::string letters;
            bool kw_changed = false;
            if (!detail::md_letters(detail::normal_flags(flags), f->keywords, kw_changed, letters)) {
                ::unlink(tmp.c_str());
                return unexpected(detail::imap_error(errc::limit, "append", string("more than 26 keywords")));
            }
            if (f->next == UINT32_MAX) {
                ::unlink(tmp.c_str());
                return unexpected(detail::imap_error(errc::limit, "append", string(name)));
            }
            const std::string target = dir + "/cur/" + base + ":2," + letters;
            if (::rename(tmp.c_str(), target.c_str()) != 0) {
                const int e = errno;
                ::unlink(tmp.c_str());
                return unexpected(detail::sys_error(e, "rename", target));
            }
            detail::fsync_dir(dir + "/cur");
            if (kw_changed) {
                _write_keywords(dir, f->keywords);
            }
            detail::MdMessage m;
            m.uid = f->next++;
            m.modseq = ++f->modseq;
            m.base = base;
            m.letters = letters;
            m.size = text.size();
            m.mtime = date.unix_seconds();
            f->msgs.push_back(m);
            if (auto e = _write_uidlist(*f); !e) {
                return unexpected(e.error());
            }
            out.uid = m.uid;
            out.flags = detail::md_flags(letters, f->keywords);
            out.modseq = m.modseq;
            out.internal_date = date;
            out.size = m.size;
            out.uid_validity = f->validity;
            out.revision_before = span.before;
            out.revision_after = span.after(dir, *f);
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto maildir_backend::store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity) const -> expected<change_result, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("store", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "store", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "store", string(name)));   // before the lock, whose file it would make there
        }
        change_result out;
        {
            auto f = _folder(dir);
            std::lock_guard<std::mutex> g(f->m);
            detail::MdLock lock(dir);
            if (!lock.ok()) {
                return unexpected(lock.failure());
            }
            detail::MdSpan span(dir);   // the revision before (a delivery not yet taken in moves it)
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
            span.synced(dir);
            if (uid_validity && f->validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "store", string(name)));
            }
            {
                // every change's letters first (26 keywords at most): a
                // refusal leaves every file as it was
                std::vector<std::string> keywords = f->keywords;
                bool added = false;
                std::string letters;
                for (const auto& c : changes) {
                    if (f->find(c.uid) && !detail::md_letters(c.flags, keywords, added, letters)) {
                        return unexpected(detail::imap_error(errc::limit, "store", string("more than 26 keywords")));
                    }
                }
            }
            out.modseq = ++f->modseq;
            bool kw_changed = false;
            for (const auto& c : changes) {
                detail::MdMessage* m = f->find(c.uid);
                if (!m) {
                    continue;
                }
                std::string letters;
                if (!detail::md_letters(c.flags, f->keywords, kw_changed, letters)) {
                    return unexpected(detail::imap_error(errc::limit, "store", string("more than 26 keywords")));
                }
                const std::string a = dir + (m->in_new ? "/new/" + m->base : "/cur/" + m->base + ":2," + m->letters);
                const std::string b = dir + "/cur/" + m->base + ":2," + letters;
                if (a != b && ::rename(a.c_str(), b.c_str()) != 0) {
                    span.moved = true;   // gone meanwhile (another program): the folder read again at once
                    continue;
                }
                m->letters = letters;
                m->in_new = false;
                m->modseq = out.modseq;
            }
            if (kw_changed) {
                _write_keywords(dir, f->keywords);
            }
            if (auto e = _write_uidlist(*f); !e) {
                return unexpected(e.error());
            }
            out.revision_before = span.before;
            out.revision_after = span.after(dir, *f);
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto maildir_backend::expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity) const -> expected<change_result, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("expunge", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "expunge", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "expunge", string(name)));   // before the lock, whose file it would make there
        }
        change_result out;
        {
            auto f = _folder(dir);
            std::lock_guard<std::mutex> g(f->m);
            detail::MdLock lock(dir);
            if (!lock.ok()) {
                return unexpected(lock.failure());
            }
            detail::MdSpan span(dir);   // the revision before (a delivery not yet taken in moves it)
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
            span.synced(dir);
            if (uid_validity && f->validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "expunge", string(name)));
            }
            std::vector<uint32_t> gone(uids.begin(), uids.end());
            std::sort(gone.begin(), gone.end());
            std::vector<detail::MdMessage> keep;
            for (const auto& m : f->msgs) {
                if (std::binary_search(gone.begin(), gone.end(), m.uid)) {
                    const std::string p = dir + (m.in_new ? "/new/" + m.base : "/cur/" + m.base + ":2," + m.letters);
                    ::unlink(p.c_str());
                } else {
                    keep.push_back(m);
                }
            }
            f->msgs = std::move(keep);
            out.modseq = ++f->modseq;
            if (auto e = _write_uidlist(*f); !e) {
                return unexpected(e.error());
            }
            out.revision_before = span.before;
            out.revision_after = span.after(dir, *f);
        }
        _s->watchers.fire(user, name);
        return out;
    }

    auto maildir_backend::copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                     uint32_t uid_validity) const -> expected<vector<stored_message>, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("copy", user));
        }
        if (!_name_ok(from)) {
            return unexpected(detail::imap_error(errc::nonexistent, "copy", string(from)));
        }
        if (!_name_ok(to)) {
            return unexpected(detail::imap_error(errc::nonexistent, "copy", string(to)));
        }
        const std::string src = _folder_dir(user, from);
        const std::string dst = _folder_dir(user, to);
        if (!detail::is_dir(dst + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "copy", string(to)));
        }
        if (!detail::is_dir(src + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "copy", string(from)));   // before the source's lock, whose file it would make there
        }
        struct Source {
            std::string file;
            vector<string> flags;
            int64_t mtime;
            uint64_t size;      // with CRLF
            uint64_t bytes;     // the file's
        };
        vector<Source> sources;   // managed: the flags are strings
        uint64_t bytes = 0;
        {
            auto f = _folder(src);
            std::lock_guard<std::mutex> g(f->m);
            detail::MdLock lock(src);
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
            if (uid_validity && f->validity != uid_validity) {
                return unexpected(detail::imap_error(errc::validity_changed, "copy", string(from)));
            }
            for (uint32_t uid : uids) {
                const detail::MdMessage* m = f->find(uid);
                if (!m) {
                    continue;
                }
                Source s;
                s.file = src + (m->in_new ? "/new/" + m->base : "/cur/" + m->base + ":2," + m->letters);
                s.flags = detail::md_flags(m->letters, f->keywords);
                s.mtime = m->mtime;
                s.size = m->size;
                struct stat st;
                s.bytes = ::stat(s.file.c_str(), &st) == 0 ? uint64_t(st.st_size) : m->size;
                bytes += m->size;
                sources.push_back(s);
            }
        }
        if (sources.empty()) {
            return vector<stored_message>();   // nothing to copy: the target untouched (its revision stays)
        }
        if (auto q = _check_quota(user, sources.size(), bytes); !q) {
            return unexpected(q.error());
        }
        vector<stored_message> out;
        {
            auto f = _folder(dst);
            std::lock_guard<std::mutex> g(f->m);
            detail::MdLock lock(dst);
            if (!lock.ok()) {
                return unexpected(lock.failure());
            }
            detail::MdSpan span(dst);   // the target's revision before (a delivery not yet taken in moves it)
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
            span.synced(dst);
            {
                // every copy's letters first (26 keywords at most): a
                // refusal links nothing
                std::vector<std::string> keywords = f->keywords;
                bool added = false;
                std::string letters;
                for (const auto& src_msg : sources) {
                    if (!detail::md_letters(src_msg.flags, keywords, added, letters)) {
                        return unexpected(detail::imap_error(errc::limit, "copy", string("more than 26 keywords")));
                    }
                }
            }
            const uint64_t modseq = ++f->modseq;
            bool kw_changed = false;
            for (const auto& src_msg : sources) {
                const Source* s = &src_msg;
                std::string letters;
                if (!detail::md_letters(s->flags, f->keywords, kw_changed, letters)) {
                    return unexpected(detail::imap_error(errc::limit, "copy", string("more than 26 keywords")));
                }
                const std::string base = detail::unique_base(s->bytes, s->size);
                const std::string target = dst + "/cur/" + base + ":2," + letters;
                if (::link(s->file.c_str(), target.c_str()) != 0) {
                    std::string data;
                    if (!detail::read_file(s->file, data)) {
                        continue;   // expunged meanwhile
                    }
                    const std::string tmp = dst + "/tmp/" + base;
                    if (int e = detail::write_file(tmp, data, true)) {
                        return unexpected(detail::sys_error(e, "write", tmp));
                    }
                    if (::rename(tmp.c_str(), target.c_str()) != 0) {
                        const int e = errno;
                        ::unlink(tmp.c_str());
                        return unexpected(detail::sys_error(e, "copy", target));
                    }
                    struct timeval tv[2];
                    tv[0].tv_sec = tv[1].tv_sec = time_t(s->mtime);
                    tv[0].tv_usec = tv[1].tv_usec = 0;
                    ::utimes(target.c_str(), tv);
                }
                if (f->next == UINT32_MAX) {
                    ::unlink(target.c_str());
                    return unexpected(detail::imap_error(errc::limit, "copy", string(to)));
                }
                detail::MdMessage m;
                m.uid = f->next++;
                m.modseq = modseq;
                m.base = base;
                m.letters = letters;
                m.size = s->size;
                m.mtime = s->mtime;
                f->msgs.push_back(m);
                stored_message sm;
                sm.uid = m.uid;
                sm.flags = s->flags;
                sm.modseq = modseq;
                sm.internal_date = time::datetime::from_unix(s->mtime, time::zone::utc());
                sm.size = s->size;
                out.push_back(sm);
            }
            detail::fsync_dir(dst + "/cur");
            if (kw_changed) {
                _write_keywords(dst, f->keywords);
            }
            if (auto e = _write_uidlist(*f); !e) {
                return unexpected(e.error());
            }
            const uint64_t after = span.after(dst, *f);
            for (auto& sm : out) {
                sm.uid_validity = f->validity;
                sm.revision_before = span.before;
                sm.revision_after = after;
            }
        }
        _s->watchers.fire(user, to);
        return out;
    }

    auto maildir_backend::quota(string_view user) const -> expected<imap::quota, io::error> {
        imap::quota q;
        auto boxes = mailboxes(user);
        if (!boxes) {
            return unexpected(boxes.error());
        }
        for (const auto& b : *boxes) {
            if (b.has_attribute(string("\\NonExistent"))) {
                continue;
            }
            auto c = open(user, b.name);
            if (!c) {
                continue;
            }
            q.messages_used += c->messages.size();
            for (const auto& m : c->messages) {
                q.storage_used += m.size;
            }
        }
        q.storage_used = (q.storage_used + 1023) / 1024;
        std::lock_guard<std::mutex> g(_s->m);
        auto it = _s->users.find(std::string(user));
        if (it != _s->users.end()) {
            q.storage_limit = it->second.storage_limit;
            q.messages_limit = it->second.message_limit;
        }
        return q;
    }

    void maildir_backend::_watch(const detail::Watcher& w) const {
        _s->watchers.add(w);
    }

    auto maildir_backend::_user_dir(string_view user) const -> std::string {
        return _s->root + "/" + std::string(user);
    }

    bool maildir_backend::_has_children(string_view user, string_view name) const {
        const std::string prefix = "." + detail::folder_dir_name(name) + ".";
        DIR* d = ::opendir(_user_dir(user).c_str());
        bool found = false;
        if (d) {
            while (struct dirent* de = ::readdir(d)) {
                found |= std::string_view(de->d_name).substr(0, prefix.size()) == prefix;
            }
            ::closedir(d);
        }
        return found;
    }

    auto maildir_backend::_folder(const std::string& dir) const -> detail::MdFolderHold {
        std::lock_guard<std::mutex> g(_s->m);
        auto& c = _s->folders[dir];
        c.used = ++_s->clock;
        if (!c.folder) {
            c.folder = std::make_unique<detail::MdFolder>();
            c.folder->path = dir;
        }
        detail::MdFolderHold f(_s, c.folder.get());
        ++c.folder->holders;
        if (_s->folders.size() > detail::MdFolderCache) {
            // past the cache: the least recently used that nobody holds
            // dropped (this one is held: f), until the cache is within its
            // size or every folder past it is in use; one pass of at most
            // the cache's size and the folders in use
            for (;;) {
                auto oldest = _s->folders.end();
                size_t idle = 0;
                for (auto it = _s->folders.begin(); it != _s->folders.end(); ++it) {
                    if (it->second.folder->holders == 0) {
                        ++idle;
                        if (oldest == _s->folders.end() || it->second.used < oldest->second.used) {
                            oldest = it;
                        }
                    }
                }
                if (oldest == _s->folders.end() || idle <= detail::MdFolderCache) {
                    break;
                }
                _s->folders.erase(oldest);
            }
        }
        return f;
    }

    void maildir_backend::_forget(const std::string& dir) const {
        std::lock_guard<std::mutex> g(_s->m);
        for (auto it = _s->folders.begin(); it != _s->folders.end();) {
            if (it->first == dir || it->first.rfind(dir + ".", 0) == 0) {
                if (it->second.folder->holders) {
                    // held by a call: its last hold frees it
                    it->second.folder->forgotten = true;
                    _s->forgotten.push_back(std::move(it->second.folder));
                }
                it = _s->folders.erase(it);
            } else {
                ++it;
            }
        }
    }

    auto maildir_backend::_check_quota(string_view user, uint64_t messages, uint64_t bytes) const -> expected<void, io::error> {
        uint64_t storage_limit = 0, message_limit = 0;
        {
            std::lock_guard<std::mutex> g(_s->m);
            auto it = _s->users.find(std::string(user));
            if (it == _s->users.end() || (!it->second.storage_limit && !it->second.message_limit)) {
                return {};
            }
            storage_limit = it->second.storage_limit;
            message_limit = it->second.message_limit;
        }
        auto q = quota(user);
        if (!q) {
            return unexpected(q.error());
        }
        if ((message_limit && q->messages_used + messages > message_limit) || (storage_limit && q->storage_used + (bytes + 1023) / 1024 > storage_limit)) {
            return unexpected(detail::imap_error(errc::over_quota, "append", string(user)));
        }
        return {};
    }

    void maildir_backend::_write_keywords(const std::string& dir, const std::vector<std::string>& keywords) {
        std::string text;
        for (size_t i = 0; i < keywords.size(); ++i) {
            text += std::to_string(i) + " " + keywords[i] + "\n";
        }
        detail::write_file(dir + "/sgcl-keywords", text, false);
    }
}

namespace sgcl::inline v1::net::imap {
    namespace detail {
        MdStamp stamp_of(const std::string& dir) noexcept {
            MdStamp s;
            s.uidlist = stat_mtime_ns((dir + "/sgcl-uidlist").c_str(), &s.uidlist_size);
            s.cur = stat_mtime_ns((dir + "/cur").c_str());
            s.fresh = stat_mtime_ns((dir + "/new").c_str());
            return s;
        }

        uint64_t revision_of(const MdStamp& s) noexcept {
            uint64_t h = 1469598103934665603ull;
            for (int64_t v : {s.uidlist, s.uidlist_size, s.cur, s.fresh}) {
                h = (h ^ uint64_t(v)) * 1099511628211ull;
            }
            return h ? h : 1;
        }

        MdFolderHold::MdFolderHold(tracked_ptr<MaildirState> s, MdFolder* f) noexcept
        : _s(std::move(s))
        , _f(f) {
        }

        MdFolderHold::MdFolderHold(MdFolderHold&& o) noexcept
        : _s(o._s)
        , _f(o._f) {
            o._s = nullptr;
            o._f = nullptr;
        }

        MdFolderHold::~MdFolderHold() {
            if (!_f) {
                return;
            }
            std::lock_guard<std::mutex> g(_s->m);
            if (--_f->holders == 0 && _f->forgotten) {
                auto& list = _s->forgotten;
                for (size_t i = 0; i < list.size(); ++i) {
                    if (list[i].get() == _f) {
                        list[i] = std::move(list.back());
                        list.pop_back();
                        break;
                    }
                }
            }
        }

        auto MdFolder::find(uint32_t uid) noexcept -> MdMessage* {
            auto it = std::lower_bound(msgs.begin(), msgs.end(), uid, [](const MdMessage& a, uint32_t u) { return a.uid < u; });
            return it != msgs.end() && it->uid == uid ? &*it : nullptr;
        }

        MdSpan::MdSpan(const std::string& dir) noexcept
        : first(stamp_of(dir))
        , before(revision_of(first)) {
        }

        void MdSpan::synced(const std::string& dir) noexcept {
            const MdStamp s = stamp_of(dir);
            moved = !(s == first);
            fresh = s.fresh;
        }

        int64_t mtime_ns(const struct stat& st) noexcept {
#if defined(__APPLE__)
            return int64_t(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#else
            return int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#endif
        }

        bool crlf_size_of_file(const std::string& path, uint64_t& size) {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                return false;
            }
            char buf[65536];
            uint64_t total = 0, bare = 0;
            char prev = 0;   // a LF first in the file is bare
            for (;;) {
                const ssize_t n = ::read(fd, buf, sizeof(buf));
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    ::close(fd);
                    return false;
                }
                if (n == 0) {
                    break;
                }
                bare += uint64_t(buf[0] == '\n') & uint64_t(prev != '\r');
                for (ssize_t i = 1; i < n; ++i) {
                    bare += uint64_t(buf[i] == '\n') & uint64_t(buf[i - 1] != '\r');
                }
                prev = buf[n - 1];
                total += uint64_t(n);
            }
            ::close(fd);
            size = total + bare;
            return true;
        }

        int read_file_or_errno(const std::string& path, std::string& out) {
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                return errno;
            }
            struct stat st;
            if (::fstat(fd, &st) == 0 && st.st_size > 0) {
                out.reserve(size_t(st.st_size));
            }
            char buf[65536];
            for (;;) {
                const ssize_t n = ::read(fd, buf, sizeof(buf));
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    const int e = errno;
                    ::close(fd);
                    return e;
                }
                if (n == 0) {
                    break;
                }
                out.append(buf, size_t(n));
            }
            ::close(fd);
            return 0;
        }

        int write_file(const std::string& path, std::string_view data, bool sync, bool full) {
#if SGCL_SIMULATION
            const std::string tmp = path + ".tmp." + std::to_string(sim::detail::process_id());
#else
            const std::string tmp = path + ".tmp." + std::to_string(::getpid());
#endif
            const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            if (fd < 0) {
                return errno;
            }
            size_t done = 0;
            while (done < data.size()) {
                const ssize_t n = ::write(fd, data.data() + done, sgcl::detail::os::io_count(data.size() - done));   // the loop goes on from a short count
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    const int e = errno;
                    ::close(fd);
                    ::unlink(tmp.c_str());
                    return e;
                }
                done += size_t(n);
            }
            int synced = 0;
            if (sync) {
                if (full) {
                    synced = io::detail::full_sync(fd);   // parked inside (io/file.cpp)
                } else {
                    sgcl::detail::parked([&] { synced = ::fsync(fd); });   // waits for the medium: parked (DESIGN 598)
                }
            }
            if (synced != 0) {
                const int e = errno;
                ::close(fd);
                ::unlink(tmp.c_str());
                return e;
            }
            if (::close(fd) != 0 && errno != EINTR) {
                const int e = errno;
                ::unlink(tmp.c_str());
                return e;
            }
            if (::rename(tmp.c_str(), path.c_str()) != 0) {
                const int e = errno;
                ::unlink(tmp.c_str());
                return e;
            }
            return 0;
        }

        std::string user_dir_of(const std::string& folder) {
            const size_t slash = folder.rfind('/');
            if (slash != std::string::npos && slash + 1 < folder.size() && folder[slash + 1] == '.') {
                return folder.substr(0, slash);
            }
            return folder;
        }

        expected<uint32_t, io::error> next_uid_validity(const std::string& user_dir) noexcept {
            MdLock lock(user_dir, "sgcl-uidvalidity.lock");
            if (!lock.ok()) {
                return unexpected(lock.failure());
            }
            const std::string path = user_dir + "/sgcl-uidvalidity";
            uint64_t last = 0;
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                if (errno != ENOENT) {
                    return unexpected(sys_error(errno, "open", path));   // not "none": it may hold one
                }
            } else {
                char buf[32];
                size_t got = 0;
                for (;;) {
                    const ssize_t n = ::read(fd, buf + got, sizeof(buf) - got);
                    if (n < 0 && errno == EINTR) {
                        continue;
                    }
                    if (n < 0) {
                        const int e = errno;
                        ::close(fd);
                        return unexpected(sys_error(e, "read", path));
                    }
                    if (n == 0 || (got += size_t(n)) == sizeof(buf)) {
                        break;
                    }
                }
                ::close(fd);
                // the digits of one number, a line feed after them at most
                size_t i = 0;
                while (i < got && buf[i] >= '0' && buf[i] <= '9' && i < 11) {
                    last = last * 10 + uint64_t(buf[i] - '0');
                    ++i;
                }
                const bool whole = i > 0 && (i == got || (i + 1 == got && buf[i] == '\n'));
                if (!whole) {
                    return unexpected(imap_error(errc::cannot, "uid_validity", string(path + " does not read as a number")));
                }
            }
            if (last >= UINT32_MAX) {
                return unexpected(imap_error(errc::limit, "uid_validity", string("UIDVALIDITY past 32 bits")));
            }
#if SGCL_SIMULATION
            const std::time_t t = std::time_t(sim::detail::wall_now_ns() / 1000000000);   // the run's wall clock
#else
            const std::time_t t = std::time(nullptr);
#endif
            const uint64_t now = t > 0 ? uint64_t(t) : 0;   // a clock before 1970: last + 1 alone
            const uint64_t next = std::max<uint64_t>(std::max<uint64_t>(now, 1), last + 1);
            if (next > UINT32_MAX) {
                return unexpected(imap_error(errc::limit, "uid_validity", string("UIDVALIDITY past 32 bits")));
            }
            if (int e = write_file(path, std::to_string(next) + "\n", true, true)) {
                return unexpected(sys_error(e, "write", path));
            }
            // the rename into place made lasting (a crash must not bring an
            // older record back): not given when that fails; a file system
            // that syncs no directory (EINVAL, EBADF, ENOTSUP, EOPNOTSUPP:
            // some shared and network mounts) has nothing more to give
            const int dfd = ::open(user_dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dfd < 0) {
                return unexpected(sys_error(errno, "open", user_dir));
            }
            if (io::detail::full_sync(dfd) != 0 && errno != EINVAL && errno != EBADF && errno != ENOTSUP && errno != EOPNOTSUPP) {
                const int e = errno;
                ::close(dfd);
                return unexpected(sys_error(e, "fsync", user_dir));
            }
            ::close(dfd);
            return uint32_t(next);
        }

        bool is_dir(const std::string& path) noexcept {
            struct stat st;
            return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        }

        int make_maildir(const std::string& path) noexcept {
            if (::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) {
                return errno;
            }
            for (const char* sub : {"/cur", "/new", "/tmp"}) {
                const std::string p = path + sub;
                if (::mkdir(p.c_str(), 0700) != 0 && errno != EEXIST) {
                    return errno;
                }
            }
            return 0;
        }

        void list_dir(const std::string& path, std::vector<std::string>& out) {
            DIR* d = ::opendir(path.c_str());
            if (!d) {
                return;
            }
            while (struct dirent* e = ::readdir(d)) {
                if (e->d_name[0] == '.') {
                    continue;
                }
                out.emplace_back(e->d_name);
            }
            ::closedir(d);
        }

        vector<string> md_flags(std::string_view letters, const std::vector<std::string>& keywords) {
            vector<string> out;
            for (char c : letters) {
                switch (c) {
                    case 'S': out.push_back(string("\\Seen")); break;
                    case 'R': out.push_back(string("\\Answered")); break;
                    case 'F': out.push_back(string("\\Flagged")); break;
                    case 'T': out.push_back(string("\\Deleted")); break;
                    case 'D': out.push_back(string("\\Draft")); break;
                    default:
                        if (c >= 'a' && c <= 'z' && size_t(c - 'a') < keywords.size()) {
                            out.push_back(string(keywords[size_t(c - 'a')]));
                        }
                }
            }
            return out;
        }

        std::string crlf(std::string_view s) {
            size_t bare = 0;
            for (size_t i = 0; i < s.size(); ++i) {
                bare += s[i] == '\n' && (i == 0 || s[i - 1] != '\r');
            }
            if (!bare) {
                return std::string(s);
            }
            std::string out;
            out.reserve(s.size() + bare);
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) {
                    out += '\r';
                }
                out += s[i];
            }
            return out;
        }
    }

    auto maildir_backend::path(string_view user, string_view mailbox) const -> string {
        if (!detail::valid_user_name(user) || !_name_ok(mailbox)) {
            return string();
        }
        return string(_folder_dir(user, mailbox));
    }

    auto maildir_backend::mailboxes(string_view user) const -> expected<vector<list_entry>, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(detail::imap_error(errc::cannot, "list", string(user)));
        }
        const std::string dir = _user_dir(user);
        if (!detail::is_dir(dir)) {
            if (int e = detail::make_maildir(dir)) {
                return unexpected(detail::sys_error(e, "mkdir", dir));
            }
        }
        std::vector<std::string> subs = _subscriptions(dir);
        auto subscribed = [&](std::string_view n) {
            return std::find(subs.begin(), subs.end(), n) != subs.end();
        };
        vector<list_entry> out;
        auto entry = [&](const std::string& name, const std::string& folder) {
            list_entry e;
            e.name = string(name);
            std::string use;
            if (detail::read_file(folder + "/sgcl-special-use", use)) {
                while (!use.empty() && (use.back() == '\n' || use.back() == '\r')) {
                    use.pop_back();
                }
                if (!use.empty()) {
                    e.attributes.push_back(string(use));
                }
            }
            if (subscribed(name)) {
                e.attributes.push_back(string("\\Subscribed"));
            }
            out.push_back(e);
        };
        entry("INBOX", dir);
        DIR* d = ::opendir(dir.c_str());
        std::vector<std::string> names;
        if (d) {
            while (struct dirent* de = ::readdir(d)) {
                std::string_view n = de->d_name;
                if (n.size() < 2 || n[0] != '.' || n == "..") {
                    continue;
                }
                std::string decoded;
                if (!detail::folder_name_of(n.substr(1), decoded)) {
                    continue;
                }
                if (detail::is_dir(dir + "/" + std::string(n) + "/cur")) {
                    names.push_back(decoded);
                    entry(decoded, dir + "/" + std::string(n));
                }
            }
            ::closedir(d);
        }
        for (const auto& s : subs) {
            if (s != "INBOX" && std::find(names.begin(), names.end(), s) == names.end()) {
                list_entry e;
                e.name = string(s);
                e.attributes = {string("\\NonExistent"), string("\\Subscribed")};
                out.push_back(e);
            }
        }
        return out;
    }

    auto maildir_backend::create(string_view user, string_view name, string_view special_use) const -> expected<void, io::error> {
        if (!detail::valid_mailbox_name(name) || name == "INBOX" || !detail::valid_user_name(user)) {
            return unexpected(detail::imap_error(name == "INBOX" ? errc::already_exists : errc::cannot, "create", string(name)));
        }
        if (detail::folder_dir_name(name).size() >= 255) {
            return unexpected(detail::imap_error(errc::cannot, "create", string("a name too long for the file system")));
        }
        const std::string dir = _folder_dir(user, name);
        if (detail::is_dir(dir)) {
            return unexpected(detail::imap_error(errc::already_exists, "create", string(name)));
        }
        if (!detail::is_dir(_user_dir(user))) {
            if (int e = detail::make_maildir(_user_dir(user))) {
                return unexpected(detail::sys_error(e, "mkdir", _user_dir(user)));
            }
        }
        if (int e = detail::make_maildir(dir)) {
            return unexpected(detail::sys_error(e, "mkdir", dir));
        }
        detail::write_file(dir + "/maildirfolder", "", false);
        if (!special_use.empty()) {
            detail::write_file(dir + "/sgcl-special-use", std::string(special_use) + "\n", false);
        }
        return {};
    }

    auto maildir_backend::open(string_view user, string_view name) const -> expected<mailbox_contents, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("select", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "select", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            if (name == "INBOX") {
                if (int e = detail::make_maildir(dir)) {
                    return unexpected(detail::sys_error(e, "mkdir", dir));
                }
            } else {
                return unexpected(detail::imap_error(errc::nonexistent, "select", string(name)));
            }
        }
        auto f = _folder(dir);
        std::lock_guard<std::mutex> g(f->m);
        if (!_fresh(*f)) {
            detail::MdLock lock(dir);
            if (auto e = _sync(*f, lock); !e) {
                return unexpected(e.error());
            }
        }
        mailbox_contents c;
        c.uid_validity = f->validity;
        c.uid_next = f->next;
        c.highest_modseq = f->modseq;
        for (const auto& m : f->msgs) {
            stored_message s;
            s.uid = m.uid;
            s.flags = detail::md_flags(m.letters, f->keywords);
            s.modseq = m.modseq;
            s.internal_date = time::datetime::from_unix(m.mtime, time::zone::utc());
            s.size = m.size;
            c.messages.push_back(s);
        }
        return c;
    }

    uint64_t maildir_backend::revision(string_view user, string_view name) const {
        if (!detail::valid_user_name(user) || !_name_ok(name)) {
            return 0;   // no such mailbox
        }
        const std::string dir = _folder_dir(user, name);
        return detail::revision_of(detail::stamp_of(dir));
    }

    auto maildir_backend::read(string_view user, string_view name, uint32_t uid) const -> expected<string, io::error> {
        if (!detail::valid_user_name(user)) {
            return unexpected(_bad_user("read", user));
        }
        if (!_name_ok(name)) {
            return unexpected(detail::imap_error(errc::nonexistent, "read", string(name)));
        }
        const std::string dir = _folder_dir(user, name);
        if (!detail::is_dir(dir + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "read", string(name)));   // before the lock, whose file it would make there
        }
        auto f = _folder(dir);
        for (int attempt = 0; attempt < 2; ++attempt) {
            std::string file;
            {
                std::lock_guard<std::mutex> g(f->m);
                if (!f->loaded || attempt > 0 || !_fresh(*f)) {
                    detail::MdLock lock(dir);
                    if (auto e = _sync(*f, lock); !e) {
                        return unexpected(e.error());
                    }
                }
                const detail::MdMessage* m = f->find(uid);
                if (!m) {
                    return unexpected(detail::imap_error(errc::expunged, "read", string(name)));
                }
                file = dir + (m->in_new ? "/new/" + m->base : "/cur/" + m->base + ":2," + m->letters);
            }
            std::string data;
            if (detail::read_file(file, data)) {
                return string(detail::crlf(data));
            }
        }
        return unexpected(detail::imap_error(errc::expunged, "read", string(name)));
    }

    auto maildir_backend::_folder_dir(string_view user, string_view name) const -> std::string {
        if (name == "INBOX") {
            return _user_dir(user);
        }
        return _user_dir(user) + "/." + detail::folder_dir_name(name);
    }

    uint64_t maildir_backend::_count() noexcept {
        static std::atomic<uint64_t> n{0};
        return n.fetch_add(1) + 1;
    }

    auto maildir_backend::_subscriptions(const std::string& user_dir) const -> std::vector<std::string> {
        std::vector<std::string> out;
        std::string text;
        if (detail::read_file(user_dir + "/subscriptions", text)) {
            size_t i = 0;
            while (i < text.size()) {
                size_t e = text.find('\n', i);
                if (e == std::string::npos) {
                    e = text.size();
                }
                std::string line = text.substr(i, e - i);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                if (!line.empty()) {
                    out.push_back(line);
                }
                i = e + 1;
            }
        }
        return out;
    }

    bool maildir_backend::_name_ok(string_view name) noexcept {
        const std::string_view n = name;
        if (n == "INBOX") {
            return true;
        }
        if (n.empty() || n.size() > 1024 || n.front() == '/' || n.back() == '/' || n.find("//") != std::string_view::npos) {
            return false;
        }
        for (unsigned char c : n) {
            if (c < 0x20 || c == 0x7f) {
                return false;
            }
        }
        return detail::valid_utf8(n);
    }

    auto maildir_backend::_write_uidlist(detail::MdFolder& f, const std::vector<std::string>& tried) -> expected<void, io::error> {
        std::string text = "SGCL1 " + std::to_string(f.validity) + " " + std::to_string(f.next) + " " + std::to_string(f.modseq) + "\n";
        for (const auto& m : f.msgs) {
            text += std::to_string(m.uid) + " " + std::to_string(m.modseq) + " " + (m.letters.empty() ? "-" : m.letters) + " " + m.base + "\n";
        }
        if (int e = detail::write_file(f.path + "/sgcl-uidlist", text, true)) {
            return unexpected(detail::sys_error(e, "write", f.path + "/sgcl-uidlist"));
        }
        _take_stamp(f, tried);
        return {};
    }

    void maildir_backend::_take_stamp(detail::MdFolder& f, const std::vector<std::string>& tried) {
        f.stamp = detail::stamp_of(f.path);
        const std::string fresh_dir = f.path + "/new";
        DIR* d = ::opendir(fresh_dir.c_str());
        if (!d) {
            if (errno == EMFILE || errno == ENFILE || errno == ENOMEM) {
                f.stamp.fresh = -2;
            }
            return;
        }
        while (struct dirent* de = ::readdir(d)) {
            const std::string_view n = de->d_name;
            if (n.empty() || n[0] == '.' || std::find(tried.begin(), tried.end(), n) != tried.end()) {
                continue;
            }
            f.stamp.fresh = -2;
            break;
        }
        ::closedir(d);
    }

    auto maildir_backend::_sync(detail::MdFolder& f, const detail::MdLock& lock) -> expected<void, io::error> {
        const detail::MdStamp now = detail::stamp_of(f.path);
        if (f.loaded && now == f.stamp) {
            return {};
        }
        if (!detail::is_dir(f.path + "/cur")) {
            return unexpected(detail::imap_error(errc::nonexistent, "read", string(f.path)));
        }
        // the list
        std::string text;
        std::vector<detail::MdMessage> listed;
        uint32_t validity = 0, next = 1;
        uint64_t modseq = 1;
        bool dirty = false;
        // a list there but not read (EACCES, EIO, no descriptors left)
        // is refused, not rebuilt: a new one would renumber every
        // message under a new UIDVALIDITY
        if (const int e = detail::read_file_or_errno(f.path + "/sgcl-uidlist", text); e && e != ENOENT) {
            return unexpected(detail::sys_error(e, "read", f.path + "/sgcl-uidlist"));
        } else if (!e) {
            if (!detail::parse_uidlist(text, validity, next, modseq, listed)) {
                if (!lock.ok()) {
                    return unexpected(lock.failure());
                }
                // a list that does not read: kept aside, rebuilt
                ::rename((f.path + "/sgcl-uidlist").c_str(), (f.path + "/sgcl-uidlist.broken").c_str());
                listed.clear();
                validity = 0;
            }
        }
        if (!validity) {
            // a new list: a UIDVALIDITY the user's folders never had
            // (writing it needs the folder's lock as the list does)
            if (!lock.ok()) {
                return unexpected(lock.failure());
            }
            auto v = detail::next_uid_validity(detail::user_dir_of(f.path));
            if (!v) {
                return unexpected(v.error());
            }
            validity = *v;
            next = 1;
            modseq = 1;
            dirty = true;
        }
        std::vector<std::string> keywords;
        std::string kw;
        if (detail::read_file(f.path + "/sgcl-keywords", kw)) {
            detail::parse_keywords(kw, keywords);
        }
        // new/ into cur/ (its files have no UIDs yet: the list changes)
        std::vector<std::string> fresh;
        detail::list_dir(f.path + "/new", fresh);
        if (!fresh.empty() && !lock.ok()) {
            return unexpected(lock.failure());
        }
        for (const auto& n : fresh) {
            const std::string a = f.path + "/new/" + n;
            const std::string b = f.path + "/cur/" + n + (n.find(":2,") == std::string::npos ? ":2," : "");
            ::rename(a.c_str(), b.c_str());
        }
        std::vector<std::string> files;
        detail::list_dir(f.path + "/cur", files);
        struct OnDisk {
            std::string base, letters;
            bool seen = false;
        };
        std::map<std::string, OnDisk> disk;
        for (const auto& n : files) {
            OnDisk d;
            detail::split_file_name(n, d.base, d.letters);
            if (d.base.empty()) {
                continue;
            }
            disk[d.base] = d;
        }
        std::vector<detail::MdMessage> msgs;
        msgs.reserve(listed.size());
        for (auto& m : listed) {
            auto it = disk.find(m.base);
            if (it == disk.end()) {
                dirty = true;   // expunged from outside
                continue;
            }
            it->second.seen = true;
            if (it->second.letters != m.letters) {
                m.letters = it->second.letters;
                m.modseq = ++modseq;
                dirty = true;
            }
            m.in_new = false;
            msgs.push_back(m);
        }
        // files the list does not know: UIDs in the order of their times
        std::vector<detail::MdMessage> added;
        for (auto& [base, d] : disk) {
            if (d.seen) {
                continue;
            }
            detail::MdMessage m;
            m.base = base;
            m.letters = d.letters;
            added.push_back(m);
        }
        // the size of each message as IMAP reads it (CRLF): ",W=" in
        // its name when it can be the file's, else counted from its file
        // (in pieces) once and kept while the file stays the one counted
        // (inode, time, size) and the handle lives: a file from outside
        // may have LF line ends, and ",S=" is then its own size
        std::unordered_map<std::string, detail::MdSize, sgcl::detail::KeyedHash, std::equal_to<>> sizes;
        auto size_of = [&](const detail::MdMessage& m, const std::string& p, const struct stat& st) -> uint64_t {
            uint64_t named;
            if (detail::crlf_size_in_name(m.base, uint64_t(st.st_size), named)) {
                return named;
            }
            const detail::MdSize now{uint64_t(st.st_ino), detail::mtime_ns(st), uint64_t(st.st_size), 0};
            auto it = f.sizes.find(m.base);
            if (it != f.sizes.end() && it->second.inode == now.inode && it->second.mtime == now.mtime && it->second.bytes == now.bytes) {
                sizes.emplace(m.base, it->second);
                return it->second.size;
            }
            detail::MdSize counted = now;
            if (!detail::crlf_size_of_file(p, counted.size)) {
                return detail::size_in_name(m.base, uint64_t(st.st_size));
            }
            sizes.emplace(m.base, counted);
            return counted.size;
        };
        for (auto& m : added) {
            struct stat st;
            const std::string p = f.path + "/cur/" + m.base + ":2," + m.letters;
            if (::stat(p.c_str(), &st) == 0) {
                m.mtime = int64_t(st.st_mtime);
                m.size = size_of(m, p, st);
            }
        }
        std::sort(added.begin(), added.end(), [](const detail::MdMessage& a, const detail::MdMessage& b) {
            return a.mtime != b.mtime ? a.mtime < b.mtime : a.base < b.base;
        });
        for (auto& m : added) {
            if (next == UINT32_MAX) {
                break;
            }
            m.uid = next++;
            m.modseq = ++modseq;
            msgs.push_back(m);
            dirty = true;
        }
        std::sort(msgs.begin(), msgs.end(), [](const detail::MdMessage& a, const detail::MdMessage& b) { return a.uid < b.uid; });
        // sizes and dates of the listed (the list keeps neither)
        for (auto& m : msgs) {
            if (m.mtime && m.size) {
                continue;
            }
            const std::string p = f.path + "/cur/" + m.base + ":2," + m.letters;
            struct stat st;
            if (::stat(p.c_str(), &st) == 0) {
                m.mtime = int64_t(st.st_mtime);
                m.size = size_of(m, p, st);
            }
        }
        if (dirty && !lock.ok()) {
            return unexpected(lock.failure());
        }
        f.sizes = std::move(sizes);   // only the files still there
        f.validity = validity;
        f.next = next;
        f.modseq = modseq;
        f.msgs = std::move(msgs);
        f.keywords = std::move(keywords);
        f.loaded = true;
        if (dirty) {
            return _write_uidlist(f, fresh);
        }
        _take_stamp(f, fresh);
        return {};
    }
}

// The table of imap::backend for a maildir_backend's state (DESIGN 783)
namespace sgcl::inline v1::net::imap::detail {
    namespace {
        // The handle made of the state's word for each call (one tracked
        // word on the stack), its own methods called
        struct MaildirAt {
            static maildir_backend of(void* o) noexcept {
                return sgcl::detail::HandleWord::make<maildir_backend>(tracked_ptr<MaildirState>(static_cast<MaildirState*>(o)));
            }
        };
    }

    template<>
    const BackendTable& backend_table<MaildirState>() noexcept {
        static constexpr BackendTable table = make_backend_table<maildir_backend, MaildirAt>();
        return table;
    }
}
