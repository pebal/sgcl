//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::simulated_disk (DESIGN 531 addendum, 609) on sequences of operations
// the bytes choose, as many as the input holds up to 8192 (3 to 8 bytes
// a step: 25 to 65 KB of input; each step reads what it changed back): writes of up to 4 KiB at
// offsets near the start and at the edge of off_t (near 2^63 and 2^64),
// O_SYNC writes, truncates, renames, removes, hard links, a symbolic link,
// a directory made and removed, chmods, syncs, sync_data and barriers of
// files and directories, appends to a log file, process crashes and power
// losses; on a disk the first bytes configure (its seed, sector, capacity,
// ordering, and the rates of read, write and sync errors and of corrupted
// sectors). What must hold, against a model kept by the harness:
//   - between crashes, every name reads as the model says (a corrupted
//     sector differs in at most two bits, a read's EIO is skipped), with
//     the model's mode, and an operation succeeds exactly when POSIX says;
//     a write that fails leaves the file as it was, or with a prefix of the
//     write when the disk filled; an offset past off_t's range fails with
//     EINVAL, EFBIG or ENOSPC and changes nothing;
//   - a name whose data and mode a sync made durable, whose entry its
//     directory's sync made durable, and that nothing changed since, is in
//     durable() as it reads; after a power loss it reads so, with its mode;
//   - after a power loss every byte of a file is 0 or a byte some write
//     put into an inode that name ever named (each write's bytes are one
//     tag), and the log file keeps the barriers' order: a write of it that
//     persisted in part means every write of an earlier epoch persisted
//     whole (with reorder off: every earlier write);
//   - a process crash changes nothing a read sees;
//   - the same input gives the same disk: run twice, the same listing.
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/simulated_disk_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
// fuzz timeout: 20 (8192 steps run twice: 3.2 s measured under the sanitizers, 5.0 s in memory mode on a loaded machine)
#include <sgcl/io.h>
#include <sgcl/io/simulated_disk.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }


    struct Bytes {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        uint8_t next() {
            return at < n ? p[at++] : 0;
        }

        uint16_t next16() {
            return uint16_t(next() | (unsigned(next()) << 8));
        }

        bool more() const {
            return at < n;
        }
    };

    int code_of(const io::error& e) {
        return e.code().category() == std::system_category() ? e.code().value() : -1;
    }

    const char* const names[] = {"/d/a", "/d/b", "/d/s/c", "/d/s/e"};
    constexpr const char* log_name = "/d/w";
    constexpr const char* link_name = "/d/l";
    constexpr size_t log_cap = size_t(64) << 10;
    constexpr int max_steps = 8192;   // 25 to 65 KB of input

    bool in_s(const std::string& name) {
        return name.rfind("/d/s/", 0) == 0;
    }

    struct Rec {
        uint64_t at;
        uint64_t n;
        char tag;
        uint64_t epoch;
    };

    struct Model {
        std::map<std::string, int> ino;              // name -> inode
        std::map<int, std::string> data;             // inode -> bytes
        std::map<int, unsigned> mode;
        std::map<int, std::set<char>> tags;          // every tag written into the inode
        std::map<int, std::set<std::string>> namers; // every name the inode has had
        std::map<std::string, std::set<char>> shown; // the tags of every inode the name has named
        std::set<int> data_dirty;                    // written since the last sync of its data
        std::set<int> mode_dirty;                    // chmod since the last full sync
        std::set<int> poisoned;                      // a failed sync: its earlier writes never durable
        std::set<std::string> named;                 // the entry made durable by its directory's sync
        bool sdir = false;                           // /d/s exists
        bool sdir_named = false;                     // ... and its entry in /d is durable
        std::optional<std::string> link;             // /d/l's target
        std::set<std::string> link_ever;
        int next_ino = 1;
        std::string w;                               // the log file's bytes
        std::vector<Rec> recs;
        uint64_t epoch = 0;
        unsigned log_tag = 0;

        // A name of an inode: what it may show after a power loss grows
        void name_inode(const std::string& n, int i) {
            namers[i].insert(n);
            shown[n].insert(tags[i].begin(), tags[i].end());
        }

        // A tag written into an inode: every name it had may show it
        void add_tag(int i, char t) {
            tags[i].insert(t);
            for (const std::string& n : namers[i]) {
                shown[n].insert(t);
            }
        }

        bool stable(const std::string& name) const {
            auto it = ino.find(name);
            if (it == ino.end() || !named.count(name) || (in_s(name) && !sdir_named)) {
                return false;
            }
            const int i = it->second;
            return !data_dirty.count(i) && !mode_dirty.count(i) && !poisoned.count(i);
        }

        bool dir_exists(const std::string& name) const {
            return !in_s(name) || sdir;
        }
    };

    struct Run {
        Bytes in;
        io::simulated_disk::options o;
        Model m;
        char tag = 'A';

        // A read of a file: its bytes, or nothing when it is not there or
        // the read failed with EIO (a rate's fault)
        std::optional<std::string> read(const std::string& path, bool& eio) {
            sgcl_fuzz::unmetered off;   // the harness's own reading back, not the disk's memory
            eio = false;
            auto t = io::read_file(string(path));
            if (!t) {
                eio = code_of(t.error()) == EIO;
                return std::nullopt;
            }
            return std::string(reinterpret_cast<const char*>(t->data()), t->size());
        }

        // A read that must be had: tried again after an injected EIO (each
        // try a fresh open, so a fresh draw)
        std::optional<std::string> read_sure(const std::string& path) {
            for (int k = 0; k < 64; ++k) {
                bool eio;
                auto v = read(path, eio);
                if (!eio) {
                    return v;
                }
            }
            check(false);
            return std::nullopt;
        }

        // What a read gives against what is there: equal, or (corruption
        // on) at most two bits apart in each sector
        bool same(const std::string& got, const std::string& want) const {
            if (got.size() != want.size()) {
                return false;
            }
            if (o.corruption <= 0) {
                return got == want;
            }
            const size_t sector = o.sector ? o.sector : 1;
            for (size_t s = 0; s < got.size(); s += sector) {
                int bits = 0;
                for (size_t i = s; i < got.size() && i < s + sector; ++i) {
                    bits += __builtin_popcount(unsigned(uint8_t(got[i]) ^ uint8_t(want[i])));
                }
                if (bits > 2) {
                    return false;
                }
            }
            return true;
        }

        std::string durable(io::simulated_disk& d, const std::string& path) {
            sgcl_fuzz::unmetered off;
            auto b = d.durable(string(path));
            check(bool(b));
            return std::string(reinterpret_cast<const char*>(b->data()), b->size());
        }

        void check_name(const std::string& name) {
            auto st = io::lstat(string(name));
            auto it = m.ino.find(name);
            if (it == m.ino.end()) {
                check(!st && st.error().is_not_found());
                return;
            }
            check(st && st->is_regular());
            check(unsigned(st->mode) == m.mode[it->second]);
            bool eio;
            auto v = read(name, eio);
            if (eio) {
                return;
            }
            check(v && same(*v, m.data[it->second]));
        }

        void check_all() {
            for (const char* n : names) {
                check_name(n);
            }
            bool eio;
            auto v = read(log_name, eio);
            check(eio || (v && same(*v, m.w)));
            auto l = io::read_link(string(link_name));
            check(m.link ? (l && *l == string(*m.link)) : !l);
            check(io::is_directory(string("/d/s")) == m.sdir);
        }

        // The durable state of every stable name, as the model has it
        void check_durable(io::simulated_disk& d) {
            for (const char* n : names) {
                if (m.stable(n)) {
                    check(durable(d, n) == m.data[m.ino[n]]);
                }
            }
        }

        int new_inode(const std::string& name) {
            const int i = m.next_ino++;
            m.ino[name] = i;
            m.data[i] = std::string();
            m.name_inode(name, i);
            m.data_dirty.insert(i);
            m.named.erase(name);
            auto st = io::stat(string(name));
            check(bool(st));
            m.mode[i] = unsigned(st->mode);
            return i;
        }

        // The offset of a write: near the start mostly, at the edge of
        // off_t at times (EINVAL, EFBIG or ENOSPC, nothing changed)
        uint64_t offset() {
            const uint8_t kind = in.next();
            const uint64_t small = in.next16() % 16384;   // files of 20 KiB at most: every step reads two of them
            switch (kind % 8) {
                case 6:
                    return uint64_t(INT64_MAX) - (small % 16);
                case 7:
                    return UINT64_MAX - (small % 16);
                default:
                    return small;
            }
        }

        // A write that failed: the file as it was, or with a prefix of the
        // write when the disk filled (a short write, then ENOSPC or EIO)
        void adopt_failed_write(int i, const std::string& name, uint64_t at, const std::string& bytes, int code) {
            std::string& v = m.data[i];
            auto now = read_sure(name);
            check(bool(now));
            if (same(*now, v)) {
                return;
            }
            // a short write as the disk filled, then the next call's error
            // (ENOSPC, or an injected EIO that came first)
            check((code == ENOSPC || code == EIO) && at < (uint64_t(1) << 32));
            for (size_t k = 1; k < bytes.size(); ++k) {
                std::string c = v;
                if (c.size() < at + k) {
                    c.resize(size_t(at + k), '\0');
                }
                c.replace(size_t(at), k, bytes.substr(0, k));
                if (same(*now, c)) {
                    v = c;
                    m.data_dirty.insert(i);
                    return;
                }
            }
            check(false);
        }

        void write(const std::string& name, bool sync) {
            const uint64_t at = offset();
            const size_t n = 1 + in.next16() % 4096;
            const char t = tag;
            tag = tag == 'Z' ? 'a' : tag == 'z' ? 'A' : char(tag + 1);
            const bool existed = m.ino.count(name) != 0;
            auto f = io::open(string(name), io::open_flags::write | io::open_flags::create | (sync ? io::open_flags::sync : io::open_flags(0)), io::permissions(0644));
            if (!m.dir_exists(name)) {
                check(!f && code_of(f.error()) == ENOENT);
                return;
            }
            check(bool(f));
            const int i = existed ? m.ino[name] : new_inode(name);
            const std::string bytes(n, t);
            m.add_tag(i, t);
            auto w = f->write_at(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), n), at);
            (void)f->close();
            if (at > uint64_t(INT64_MAX) - 4096) {
                check(!w);
                const int c = code_of(w.error());
                check(c == EINVAL || c == EFBIG || c == ENOSPC || c == EIO);
                return;
            }
            if (!w) {
                adopt_failed_write(i, name, at, bytes, code_of(w.error()));
                return;
            }
            std::string& v = m.data[i];
            if (v.size() < at + n) {
                v.resize(size_t(at + n), '\0');
            }
            v.replace(size_t(at), n, bytes);
            if (!sync) {
                m.data_dirty.insert(i);
            }
        }

        void truncate(const std::string& name) {
            const uint8_t kind = in.next();
            const uint64_t to = kind % 8 == 7 ? uint64_t(INT64_MAX) + 1 + kind : in.next16() % 20480;
            auto f = io::open(string(name), io::open_flags::write);
            auto it = m.ino.find(name);
            if (it == m.ino.end()) {
                check(!f);
                return;
            }
            check(bool(f));
            auto r = f->truncate(to);
            (void)f->close();
            if (to > uint64_t(INT64_MAX)) {
                check(!r && code_of(r.error()) == EINVAL);
                return;
            }
            if (r) {
                m.data[it->second].resize(size_t(to), '\0');
                m.data_dirty.insert(it->second);
            } else {
                const int c = code_of(r.error());
                check(c == ENOSPC || c == EIO);
            }
        }

        void rename(const std::string& from, const std::string& to) {
            auto r = io::rename(string(from), string(to));
            const bool ok = m.ino.count(from) && m.dir_exists(to);
            check(bool(r) == ok);
            if (!ok) {
                return;
            }
            m.named.erase(from);
            m.named.erase(to);
            if (from == to || (m.ino.count(to) && m.ino[to] == m.ino[from])) {
                return;   // the same file: rename(2) does nothing
            }
            const int i = m.ino[from];
            m.ino.erase(from);
            m.ino[to] = i;
            m.name_inode(to, i);
        }

        void link(const std::string& from, const std::string& to) {
            auto r = io::link(string(from), string(to));
            const bool ok = m.ino.count(from) && !m.ino.count(to) && m.dir_exists(to);
            check(bool(r) == ok);
            if (ok) {
                m.ino[to] = m.ino[from];
                m.name_inode(to, m.ino[from]);
                m.named.erase(to);
            }
        }

        void remove(const std::string& name) {
            auto r = io::remove(string(name));
            const bool ok = m.ino.count(name) != 0;
            check(bool(r) == ok);
            if (ok) {
                m.ino.erase(name);
                m.named.erase(name);
            }
        }

        void symlink() {
            const std::string target = names[in.next() % 4];
            if (m.link) {
                check(bool(io::remove(string(link_name))));
            }
            check(bool(io::symlink(string(target), string(link_name))));
            m.link = target;
            m.link_ever.insert(target);
        }

        void directory() {
            if (!m.sdir) {
                check(bool(io::mkdir(string("/d/s"))));
                m.sdir = true;
            } else {
                auto r = io::remove(string("/d/s"));
                const bool empty = !m.ino.count("/d/s/c") && !m.ino.count("/d/s/e");
                check(bool(r) == empty);
                if (!empty) {
                    return;
                }
                m.sdir = false;
            }
            m.sdir_named = false;
        }

        void chmod(const std::string& name) {
            static const unsigned modes[] = {0600, 0640, 0644, 0400};
            const unsigned p = modes[in.next() % 4];
            auto r = io::chmod(string(name), io::permissions(p));
            auto it = m.ino.find(name);
            check(bool(r) == (it != m.ino.end()));
            if (r) {
                m.mode[it->second] = p;
                m.mode_dirty.insert(it->second);
            }
        }

        void sync_file(io::simulated_disk& d, const std::string& name) {
            const uint8_t kind = in.next() % 3;
            auto it = m.ino.find(name);
            auto f = io::open(string(name), io::open_flags::read);
            if (it == m.ino.end()) {
                check(!f);
                return;
            }
            check(bool(f));
            auto r = kind == 0 ? f->sync() : kind == 1 ? f->sync_data() : f->barrier();
            (void)f->close();
            const int i = it->second;
            if (!r) {
                check(code_of(r.error()) == EIO);
                m.poisoned.insert(i);   // fsync(2): those writes never durable now
                return;
            }
            ++m.epoch;
            if (kind != 2) {
                m.data_dirty.erase(i);
            }
            if (kind == 0) {
                m.mode_dirty.erase(i);
            }
            check_durable(d);
        }

        void sync_dir(io::simulated_disk& d) {
            const bool s = in.next() & 1;
            auto f = io::open(string(s ? "/d/s" : "/d"), io::open_flags::read);
            if (s && !m.sdir) {
                check(!f);
                return;
            }
            check(bool(f));
            auto r = f->sync();
            (void)f->close();
            if (!r) {
                check(code_of(r.error()) == EIO);
                return;
            }
            ++m.epoch;
            for (const char* n : names) {
                if (in_s(n) == s && m.ino.count(n)) {
                    m.named.insert(n);
                }
            }
            if (!s) {
                m.sdir_named = m.sdir;
            }
            check_durable(d);
        }

        void append_log() {
            if (m.w.size() >= log_cap) {
                return;
            }
            const size_t n = 1 + in.next16() % 2048;
            const char t = char(1 + m.log_tag++ % 255);
            const std::string bytes(n, t);
            auto f = io::open(string(log_name), io::open_flags::write);
            check(bool(f));
            const uint64_t at = m.w.size();
            auto w = f->write_at(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), n), at);
            (void)f->close();
            size_t done = n;
            if (!w) {
                auto now = read_sure(log_name);
                check(bool(now) && now->size() >= at && now->size() <= at + n);
                done = now->size() - size_t(at);
            }
            if (done > 0) {
                m.w += bytes.substr(0, done);
                m.recs.push_back(Rec{at, done, t, m.epoch});
            }
        }

        // After a power loss: the stable names as they were, every byte a
        // tag of an inode the name named, the log's order; then the model
        // rebuilt from what the disk kept
        void after_power_loss(io::simulated_disk& d, const std::map<std::string, std::pair<std::string, unsigned>>& stable) {
            for (auto& [n, v] : stable) {
                auto st = io::stat(string(n));
                check(st && st->is_regular() && unsigned(st->mode) == v.second);
                check(durable(d, n) == v.first);
            }
            std::map<std::string, int> ino;
            std::map<int, std::string> data;
            std::map<int, unsigned> mode;
            // what a name may show after a later power loss grows: a change made
            // after this one (the removal below among them) may be lost again
            int next = m.next_ino;
            std::vector<std::string> removed;
            m.sdir = io::is_directory(string("/d/s"));
            for (const char* n : names) {
                auto st = io::lstat(string(n));
                if (!st) {
                    continue;
                }
                check(st->is_regular());
                const std::string v = durable(d, n);
                const std::set<char> allowed = m.shown[n];
                for (char c : v) {
                    check(c == '\0' || allowed.count(c));
                }
                if (st->links > 1) {
                    // which names share its inode the model cannot tell: the
                    // name removed (a volatile change like any other)
                    check(bool(io::remove(string(n))));
                    removed.push_back(n);
                    continue;
                }
                const int i = next++;
                ino[n] = i;
                data[i] = v;
                mode[i] = unsigned(st->mode);
                m.tags[i] = allowed;
                m.name_inode(n, i);
            }
            // a removed name may come back with a later power loss, naming
            // the inode another name kept: any inode made here
            for (const std::string& r : removed) {
                for (int i = m.next_ino; i < next; ++i) {
                    m.name_inode(r, i);
                }
            }
            // the log: what persisted of a write means every write of an
            // earlier epoch (reorder off: every earlier write) persisted whole
            const std::string w = durable(d, log_name);
            std::vector<char> any(m.recs.size()), full(m.recs.size());
            for (size_t j = 0; j < m.recs.size(); ++j) {
                const Rec& r = m.recs[j];
                size_t got = 0;
                for (uint64_t k = r.at; k < r.at + r.n && k < w.size(); ++k) {
                    got += w[size_t(k)] == r.tag;
                }
                any[j] = got > 0;
                full[j] = got == r.n;
            }
            for (size_t j = 0; j < m.recs.size(); ++j) {
                if (!any[j]) {
                    continue;
                }
                for (size_t i = 0; i < j; ++i) {
                    if (!o.reorder || m.recs[i].epoch < m.recs[j].epoch) {
                        check(full[i]);
                    }
                }
            }
            bool known[256] = {};
            known[0] = true;
            for (const Rec& r : m.recs) {
                known[uint8_t(r.tag)] = true;
            }
            for (char c : m.w) {
                known[uint8_t(c)] = true;
            }
            for (char c : w) {
                check(known[uint8_t(c)]);
            }
            auto l = io::read_link(string(link_name));
            check(!l || m.link_ever.count(std::string(l->as_string_view())));
            m.ino = ino;
            m.data = data;
            m.mode = mode;
            m.next_ino = next;
            m.data_dirty.clear();
            m.mode_dirty.clear();
            m.poisoned.clear();
            m.named.clear();
            for (auto& [n, i] : m.ino) {
                m.named.insert(n);
            }
            m.sdir_named = m.sdir;
            m.link = l ? std::optional<std::string>(std::string(l->as_string_view())) : std::nullopt;
            m.w = w;
            m.recs.clear();
        }

        void crash(io::simulated_disk& d) {
            const bool power = in.next() & 1;
            if (!power) {
                d.crash(io::crash_kind::process);
                check_all();
                return;
            }
            std::map<std::string, std::pair<std::string, unsigned>> stable;
            for (const char* n : names) {
                if (m.stable(n)) {
                    stable[n] = {m.data[m.ino[n]], m.mode[m.ino[n]]};
                }
            }
            d.crash(io::crash_kind::power);
            after_power_loss(d, stable);
            check_all();
        }

        std::string listing() {
            std::string out;
            bool eio;
            for (const char* n : names) {
                auto v = read(n, eio);
                out += v ? *v : eio ? std::string("!") : std::string("-");
                out += '|';
            }
            auto v = read(log_name, eio);
            out += v ? *v : std::string("!");
            return out;
        }

        std::string go() {
            o.seed = in.next() | (uint64_t(in.next()) << 8);
            const size_t sector = size_t(1) << (in.next() % 13);   // 1 to 4096
            const uint8_t flags = in.next();
            o.reorder = flags & 1;
            o.any_namespace_order = flags & 2;
            o.torn = (flags & 4) ? 1.0 : 0.5;
            o.capacity = uint64_t(4096) << (in.next() % 11);   // 4 KiB to 4 MiB
            const uint8_t rates = in.next();
            o.read_error = (rates & 1) ? 0.02 : 0.0;
            o.write_error = (rates & 2) ? 0.02 : 0.0;
            o.sync_error = (rates & 4) ? 0.05 : 0.0;
            // a corrupted sector only where no write is ever short (the
            // model adopts a short write by reading it back)
            o.corruption = (rates & 8) && o.capacity >= (uint64_t(1) << 21) ? 0.05 : 0.0;
            // a read draws a corruption per sector: sectors of 512 bytes at
            // least then, or a byte's draw each would make a read slow
            o.sector = o.corruption > 0 ? std::max<size_t>(sector, 512) : sector;
            io::simulated_disk d(o);
            check(bool(d.add_file(string(log_name), string())));   // durable at once, its directory too
            d.install();
            int steps = 0;
            // as many steps as the input holds, up to max_steps: a step costs
            // about 0.2 ms under the sanitizers (3.2 s for 2 x 8192), and the
            // input runs twice (the `// fuzz timeout` line above has the room)
            while (in.more() && steps < max_steps) {
                const uint8_t op = in.next();
                const std::string name = names[in.next() % 4];
                const std::string other = names[in.next() % 4];
                switch (op % 16) {
                    case 0:
                    case 14:
                    case 15:
                        write(name, false);
                        break;
                    case 1:
                        write(name, true);
                        break;
                    case 2:
                        truncate(name);
                        break;
                    case 3:
                        rename(name, other);
                        break;
                    case 4:
                        remove(name);
                        break;
                    case 5:
                        link(name, other);
                        break;
                    case 6:
                        symlink();
                        break;
                    case 7:
                        directory();
                        break;
                    case 8:
                        chmod(name);
                        break;
                    case 9:
                        sync_file(d, name);
                        break;
                    case 10:
                        sync_dir(d);
                        break;
                    case 11:
                        append_log();
                        break;
                    case 12:
                        crash(d);
                        break;
                    case 13:
                        break;   // a read alone (below)
                }
                check_name(name);
                if (op % 16 == 3 || op % 16 == 5) {
                    check_name(other);   // the other name a rename or a link changed
                }
                if (++steps % 64 == 0) {
                    check_all();
                }
            }
            check_all();
            return listing();
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Run first{Bytes{data, size}};
    Run second{Bytes{data, size}};
    check(first.go() == second.go());   // the same input, the same disk
    return 0;
}
