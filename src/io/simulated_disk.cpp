//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::simulated_disk (DESIGN 531 addendum, 609): a disk in memory with a
// volatile and a durable tree and the log of what lies between them.
//
// Every change a program makes is an entry (a write, a truncate, a link of
// a name, an unlink, a rename, a mode, a time), applied to the volatile tree
// at once and kept in the log until it persists: by a sync (the file's
// data and metadata; a directory's names), by an O_SYNC write, or by the
// writeback that a log past its limit makes of its oldest entries (the
// kernel writes dirty pages back whenever it likes, so any entry may
// persist early). A power loss draws, epoch by epoch (a barrier is the end
// of an epoch), which entries persist: each on a coin of the seed, the set
// closed under the entries' dependencies (a rename after the link of its
// source, a link into a directory after the directory's), a prefix of the
// epoch where options ask so, a write of several sectors kept in sectors
// on a `torn` draw; an epoch not kept whole is the last one anything
// persists from. The durable tree is then what reads see.
#include <sgcl/async/task_local.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>   // IWYU pragma: keep (needed by the simulation variant)
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/crash_kind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/lock.h>
#include <sgcl/io/simulated_disk.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/io/path.h>
#include <src/io/simulated_disk_state.h>
#include <src/io/file_state.h>
#include <src/io/detail/c_text.h>

#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io {
    namespace detail {
        constinit sgcl::async::task_local<tracked_ptr<SimDisk>> sim_current_disk;
        constinit std::atomic<bool> sim_disks_present = {false};
        thread_local SimDisk* sim_disk_scope = nullptr;

        namespace {
            // The largest offset and size of a file: off_t's range
            constexpr uint64_t MaxOffset = uint64_t(INT64_MAX);

            constinit std::atomic<uint64_t> disks_alive = {0};
            constinit std::atomic<SimDisk*> disk_installed = {nullptr};

            std::mutex& install_lock() {
                static std::mutex m;
                return m;
            }

            root_ptr<SimDisk>& installed_root() {
                static root_ptr<SimDisk>* r = new root_ptr<SimDisk>();   // never destroyed
                return *r;
            }

            // splitmix64's finalizer: a draw is a hash of what names it
            SGCL_INLINE_HOT uint64_t mix(uint64_t x) noexcept {
                x += 0x9e3779b97f4a7c15ull;
                x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
                x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
                return x ^ (x >> 31);
            }

            SGCL_INLINE_HOT uint64_t draw(uint64_t seed, uint64_t a, uint64_t b, uint64_t salt) noexcept {
                return mix(seed ^ mix(a ^ mix(b * 64 + salt)));
            }

            SGCL_INLINE_HOT double unit(uint64_t r) noexcept {
                return double(r >> 11) * 0x1.0p-53;
            }

            enum Salt : uint64_t {
                SaltRead = 1, SaltWrite, SaltSync, SaltCorrupt, SaltBit, SaltLatency, SaltSlow, SaltPersist, SaltTorn, SaltSector, SaltShort
            };

            error disk_error(int e, const char* op, const string& path) {
                return error(error_code(e, std::system_category()), op, path);
            }

            unexpected<error> fail_with(int e, const char* op, const string& path) {
                return unexpected<error>(disk_error(e, op, path));
            }

            // The wall time of a change: the manual clock's while one is
            // installed (a simulation's run installs it), the system's else
            int64_t now_ns() noexcept {
                if (sgcl::detail::manual_clock_installed.load(std::memory_order_acquire)) {
                    auto moved = sgcl::detail::manual_clock_now.load(std::memory_order_acquire) - sgcl::detail::manual_clock_origin.load(std::memory_order_relaxed);
                    return sgcl::detail::manual_clock_wall_origin.load(std::memory_order_relaxed) + std::chrono::duration_cast<std::chrono::nanoseconds>(time_point::duration(moved)).count();
                }
                return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            }

            // The bytes an inode takes of the capacity
            SGCL_INLINE_HOT uint64_t footprint(const SimInode& n) noexcept {
                return std::max<uint64_t>(n.data.size(), n.reserved);
            }

            // The data of an inode resized, the tree's use kept
            void resize_data(SimTree& t, SimInode& n, uint64_t size) {
                const uint64_t before = footprint(n);
                n.data.resize(size_t(size));
                const uint64_t after = footprint(n);
                t.used = t.used + after - before;
            }

            void erase_inode(SimTree& t, uint64_t ino) {
                if (auto* n = t.find(ino)) {
                    t.used -= footprint(*n);
                    t.inodes.erase(ino);
                }
            }

            // One name of an inode gone; a file with no name left (and, in
            // the volatile tree, no open file) gone with it. In the durable
            // tree, an inode the volatile tree still has (`alive`) or one with
            // a pending link (`links`) is kept as an orphan: that link may
            // persist later without its unlink, and its name then shows the
            // data the orphan holds (a power loss drops what no name reached)
            // lint-std-hash: ok the disk's inode numbers (open, links) (simulated_disk_state.h)
            void drop_link(SimTree& t, uint64_t ino, SimInode& parent, const std::unordered_map<uint64_t, uint64_t>* open, const SimTree* alive, const std::unordered_map<uint64_t, uint64_t>* links) {
                SimInode* n = t.find(ino);
                if (!n) {
                    return;
                }
                if (n->type == file_type::directory) {
                    if (parent.nlink > 2) {
                        --parent.nlink;
                    }
                    erase_inode(t, ino);
                    return;
                }
                if (n->nlink > 0) {
                    --n->nlink;
                }
                if (n->nlink == 0 && !(open && open->count(ino) && open->at(ino) > 0) && !(alive && alive->has(ino)) && !(links && links->count(ino))) {
                    erase_inode(t, ino);
                }
            }

            SimInode& ensure_file(SimTree& t, uint64_t ino) {
                auto [it, made] = t.inodes.try_emplace(ino);
                if (made) {
                    it->second.type = file_type::regular;
                    it->second.nlink = 0;   // an orphan until a link of it persists
                }
                return it->second;
            }

            bool is_ancestor(SimTree& t, uint64_t ancestor, uint64_t dir) {
                for (int hops = 0; hops < 100000; ++hops) {
                    if (dir == ancestor) {
                        return true;
                    }
                    SimInode* d = t.find(dir);
                    if (!d || dir == 1) {
                        return false;
                    }
                    dir = d->parent;
                }
                return false;
            }

            // An entry applied to a tree; false when the tree cannot take it
            // (what it needs is not there: an entry left out of a power
            // loss's set)
            // lint-std-hash: ok the disk's inode numbers (open, links) (simulated_disk_state.h)
            bool apply(SimTree& t, const SimPending& e, const std::unordered_map<uint64_t, uint64_t>* open, const SimTree* alive = nullptr, const std::unordered_map<uint64_t, uint64_t>* links = nullptr) {
                switch (e.op) {
                    case SimOp::write: {
                        SimInode& n = ensure_file(t, e.ino);
                        const uint64_t end = e.offset + e.bytes.size();
                        if (end > n.data.size()) {
                            resize_data(t, n, end);
                        }
                        if (!e.bytes.empty()) {
                            sgcl::detail::copy_bytes(n.data.data() + e.offset, e.bytes.data(), e.bytes.size());
                        }
                        n.mtime = e.time;
                        return true;
                    }
                    case SimOp::truncate: {
                        SimInode& n = ensure_file(t, e.ino);
                        resize_data(t, n, e.size);
                        n.mtime = e.time;
                        return true;
                    }
                    case SimOp::mode:
                        if (auto* n = t.find(e.ino)) {
                            n->mode = e.mode & 07777;
                        }
                        return true;
                    case SimOp::owner:
                        if (auto* n = t.find(e.ino)) {
                            n->uid = uint32_t(e.size >> 32);
                            n->gid = uint32_t(e.size);
                        }
                        return true;
                    case SimOp::times:
                        if (auto* n = t.find(e.ino)) {
                            n->mtime = e.time;
                        }
                        return true;
                    case SimOp::link: {
                        SimInode* d = t.find(e.dir);
                        if (!d || d->type != file_type::directory) {
                            return false;
                        }
                        SimInode* n = t.find(e.ino);
                        if (!n) {
                            SimInode made;
                            made.type = e.type;
                            made.mode = e.mode & 07777;
                            made.uid = uint32_t(e.size >> 32);   // the owner of the link that makes it (0 for a name of an inode there)
                            made.gid = uint32_t(e.size);
                            made.mtime = e.time;
                            made.target = e.target;
                            made.nlink = 0;
                            if (e.type == file_type::directory) {
                                made.parent = e.dir;
                            }
                            n = &t.inodes.emplace(e.ino, std::move(made)).first->second;
                            d = t.find(e.dir);   // the map may have moved it
                        } else if (e.creates && n->nlink == 0) {
                            // the inode's data persisted before its name (an
                            // orphan of the durable tree): made now as it was
                            // made, its mode the creating call's (the later
                            // mode, owner and times entries depend on this one)
                            n->mode = e.mode & 07777;
                            n->uid = uint32_t(e.size >> 32);
                            n->gid = uint32_t(e.size);
                        } else if (n->type == file_type::directory) {
                            return false;   // a directory has one name
                        }
                        if (auto it = d->entries.find(e.name); it != d->entries.end()) {
                            if (it->second == e.ino) {
                                return true;
                            }
                            SimInode* old = t.find(it->second);
                            if (old && old->type == file_type::directory) {
                                return false;
                            }
                            uint64_t was = it->second;
                            d->entries.erase(it);
                            drop_link(t, was, *d, open, alive, links);
                            d = t.find(e.dir);
                            n = t.find(e.ino);
                        }
                        d->entries[e.name] = e.ino;
                        d->mtime = e.time;
                        if (n->type == file_type::directory) {
                            n->nlink = 2;
                            n->parent = e.dir;
                            ++d->nlink;
                        } else {
                            ++n->nlink;
                        }
                        return true;
                    }
                    case SimOp::unlink: {
                        SimInode* d = t.find(e.dir);
                        if (!d) {
                            return false;
                        }
                        auto it = d->entries.find(e.name);
                        if (it == d->entries.end()) {
                            return false;
                        }
                        const uint64_t ino = it->second;
                        SimInode* n = t.find(ino);
                        if (n && n->type == file_type::directory && !n->entries.empty()) {
                            return false;
                        }
                        d->entries.erase(it);
                        d->mtime = e.time;
                        drop_link(t, ino, *d, open, alive, links);
                        return true;
                    }
                    case SimOp::rename: {
                        SimInode* sd = t.find(e.dir);
                        SimInode* dd = t.find(e.dir2);
                        if (!sd || !dd || dd->type != file_type::directory) {
                            return false;
                        }
                        auto it = sd->entries.find(e.name);
                        if (it == sd->entries.end()) {
                            return false;
                        }
                        const uint64_t ino = it->second;
                        SimInode* n = t.find(ino);
                        if (!n) {
                            return false;
                        }
                        const bool is_dir = n->type == file_type::directory;
                        if (is_dir && is_ancestor(t, ino, e.dir2)) {
                            return false;
                        }
                        if (auto to = dd->entries.find(e.name2); to != dd->entries.end()) {
                            if (to->second == ino) {
                                return true;
                            }
                            SimInode* old = t.find(to->second);
                            if (old) {
                                const bool old_dir = old->type == file_type::directory;
                                if (old_dir != is_dir || (old_dir && !old->entries.empty())) {
                                    return false;
                                }
                            }
                            const uint64_t was = to->second;
                            dd->entries.erase(to);
                            drop_link(t, was, *dd, open, alive, links);
                            sd = t.find(e.dir);
                            dd = t.find(e.dir2);
                            n = t.find(ino);
                        }
                        sd->entries.erase(e.name);
                        dd->entries[e.name2] = ino;
                        sd->mtime = e.time;
                        dd->mtime = e.time;
                        if (is_dir && e.dir != e.dir2) {
                            n->parent = e.dir2;
                            if (sd->nlink > 2) {
                                --sd->nlink;
                            }
                            ++dd->nlink;
                        }
                        return true;
                    }
                }
                return false;
            }

            // A fresh tree: "/" and "/tmp"
            void make_root(SimTree& t, int64_t time) {
                SimInode root;
                root.type = file_type::directory;
                root.mode = 0755;
                root.nlink = 2;
                root.parent = 1;
                root.mtime = time;
                t.inodes.emplace(1, std::move(root));
            }

            // --- paths ----------------------------------------------------

            void split_path(std::string_view p, std::deque<std::string>& out) {
                size_t i = 0;
                while (i < p.size()) {
                    while (i < p.size() && p[i] == '/') {
                        ++i;
                    }
                    size_t j = i;
                    while (j < p.size() && p[j] != '/') {
                        ++j;
                    }
                    if (j > i) {
                        out.emplace_back(p.substr(i, j - i));
                    }
                    i = j;
                }
            }

            // What a path names in a tree: the directory and the name of
            // its last element, and the inode there (0: nothing there). A
            // path that ends at a directory itself ("/", "a/..") has no
            // name. Symlinks followed on the way, and at the end when
            // `follow`; at most 40 of them (ELOOP), as Linux
            struct Where {
                uint64_t dir = 1;
                std::string name;
                uint64_t ino = 0;
            };

            int resolve(SimTree& t, std::string_view path, bool follow, Where& w) {
                if (path.empty()) {
                    return ENOENT;
                }
                if (path.size() > 4096 || path.find('\0') != std::string_view::npos) {
                    return path.size() > 4096 ? ENAMETOOLONG : EINVAL;
                }
                const bool slash = path.size() > 1 && path.back() == '/';
                std::deque<std::string> parts;
                split_path(path, parts);
                uint64_t cur = 1;
                int links = 0;
                w = Where{1, std::string(), 1};
                while (!parts.empty()) {
                    std::string name = std::move(parts.front());
                    parts.pop_front();
                    SimInode* d = t.find(cur);
                    if (!d || d->type != file_type::directory) {
                        return ENOTDIR;
                    }
                    if (name.size() > 255) {
                        return ENAMETOOLONG;
                    }
                    const bool last = parts.empty();
                    uint64_t next;
                    if (name == ".") {
                        next = cur;
                    } else if (name == "..") {
                        next = d->parent ? d->parent : 1;
                    } else {
                        auto it = d->entries.find(name);
                        if (it == d->entries.end()) {
                            if (last) {
                                w = Where{cur, std::move(name), 0};
                                return 0;
                            }
                            return ENOENT;
                        }
                        next = it->second;
                        SimInode* n = t.find(next);
                        if (n && n->type == file_type::symlink && (!last || follow || slash)) {
                            if (++links > 40) {
                                return ELOOP;
                            }
                            std::deque<std::string> more;
                            split_path(n->target, more);
                            for (auto i = more.rbegin(); i != more.rend(); ++i) {
                                parts.push_front(*i);
                            }
                            if (!n->target.empty() && n->target[0] == '/') {
                                cur = 1;
                            }
                            if (parts.empty()) {   // a link to "/" (or to nothing)
                                w = Where{1, std::string(), 1};
                                return n->target.empty() ? ENOENT : 0;
                            }
                            continue;
                        }
                        if (last) {
                            if (slash && n && n->type != file_type::directory) {
                                return ENOTDIR;
                            }
                            w = Where{cur, std::move(name), next};
                            return 0;
                        }
                        cur = next;
                        continue;
                    }
                    cur = next;
                    if (last) {
                        SimInode* at = t.find(cur);
                        w = Where{at ? at->parent : 1, std::string(), cur};
                        return 0;
                    }
                }
                w = Where{1, std::string(), cur};
                if (SimInode* at = t.find(cur)) {
                    w.dir = at->parent;
                }
                return 0;
            }

            // --- the log --------------------------------------------------

            uint64_t dep_if_pending(SimDisk& d, uint64_t seq) {
                return seq && d.pending.count(seq) ? seq : 0;
            }

            uint64_t creator_of(SimDisk& d, uint64_t ino) {
                auto it = d.creator.find(ino);
                return it == d.creator.end() ? 0 : dep_if_pending(d, it->second);
            }

            uint64_t namer_of(SimDisk& d, uint64_t dir, const std::string& name) {
                auto it = d.namer.find({dir, name});
                return it == d.namer.end() ? 0 : dep_if_pending(d, it->second);
            }

            // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
            void persist_marked(SimDisk& d, const std::unordered_set<uint64_t>& marked);

            // A persisted entry no longer a dependency: its name's and its
            // inode's records dropped when they are its (both maps stay as
            // large as the pending log)
            void forget(SimDisk& d, const SimPending& p) {
                auto drop = [&](uint64_t dir, const std::string& name) {
                    if (auto it = d.namer.find({dir, name}); it != d.namer.end() && it->second == p.seq) {
                        d.namer.erase(it);
                    }
                };
                if (p.op == SimOp::link || p.op == SimOp::unlink || p.op == SimOp::rename) {
                    drop(p.dir, p.name);
                    d.in_dir.erase({p.dir, p.seq});
                }
                if (p.op == SimOp::rename) {
                    drop(p.dir2, p.name2);
                    d.in_dir.erase({p.dir2, p.seq});
                }
                if (p.creates) {
                    if (auto it = d.creator.find(p.ino); it != d.creator.end() && it->second == p.seq) {
                        d.creator.erase(it);
                    }
                }
                if (p.op == SimOp::link) {
                    if (auto it = d.links.find(p.ino); it != d.links.end() && --it->second == 0) {
                        d.links.erase(it);
                    }
                }
            }

            // The writeback's limit: 64 MiB of entries, or the capacity,
            // never under 1 MiB (an entry's words alone would make a small
            // disk's log durable at once)
            uint64_t writeback_limit(const SimDisk& d) noexcept {
                return std::max<uint64_t>(std::min<uint64_t>(d.o.capacity, uint64_t(64) << 20), uint64_t(1) << 20);
            }

            // Every pending entry persisted, in the log's order: what
            // persist_marked does with all of them marked (no dependency
            // can be missing), without the sets
            void persist_all(SimDisk& d) {
                for (auto& p : d.log) {
                    const bool inode_op = p.op == SimOp::write || p.op == SimOp::truncate || p.op == SimOp::mode || p.op == SimOp::owner || p.op == SimOp::times;
                    if (!inode_op || d.durable.find(p.ino) || d.live.find(p.ino)) {
                        (void)apply(d.durable, p, nullptr, &d.live, &d.links);
                    }
                    if (p.op == SimOp::link) {   // persisted: no longer a reason to keep the inode (as forget)
                        if (auto it = d.links.find(p.ino); it != d.links.end() && --it->second == 0) {
                            d.links.erase(it);
                        }
                    }
                }
                d.log.clear();
                d.pending.clear();
                d.namer.clear();
                d.creator.clear();
                d.links.clear();
                d.in_dir.clear();
                d.log_bytes = 0;
            }

            // The bytes the durable tree holds beyond the volatile tree's
            SGCL_INLINE_HOT uint64_t durable_excess(const SimDisk& d) noexcept {
                return d.durable.used > d.live.used ? d.durable.used - d.live.used : 0;
            }

            // The durable tree bounded by the volatile one: data a sync made
            // durable whose file is gone, or shorter, in the volatile tree
            // (a file synced and removed before its name persisted, a
            // truncate pending) waits there for its pending link, unlink or
            // truncate. A file system frees those blocks only when that
            // entry commits, and commits when space runs short: here, when
            // such bytes pass the writeback's limit, the whole log persists
            // (after which the durable tree holds no more than the volatile
            // one; the floor, what a full persist left, keeps a remainder
            // from making every later call persist the log again)
            void relieve(SimDisk& d) {
                const uint64_t excess = durable_excess(d);
                d.excess_floor = std::min(d.excess_floor, excess);
                if (excess - d.excess_floor > writeback_limit(d)) {
                    persist_all(d);
                    d.excess_floor = durable_excess(d);
                }
            }

            // An inode gone from the volatile tree (its last close, a
            // process crash): its durable orphan (data a sync persisted
            // before any name of it, or after its last name's unlink did)
            // goes too, unless a link of it is still pending: a power loss
            // may keep that link and not the unlink after it, and the name
            // then shows the synced data (link(2), fsync(2))
            void drop_closed_orphan(SimDisk& d, uint64_t ino) {
                if (SimInode* o = d.durable.find(ino); o && o->nlink == 0 && o->type != file_type::directory && !d.links.count(ino)) {
                    erase_inode(d.durable, ino);
                }
            }

            // What a pending entry holds of memory: its own words, a node of
            // the pending set and its maps' (a bound for them), a node of the
            // directory index per directory it names in (48 bytes), a link's
            // share of its inode's pending count (32), and its bytes and
            // names. The writeback counts these, so one-byte writes and
            // metadata alone (a chmod loop) reach the bound as data does
            uint64_t entry_bytes(const SimPending& e) noexcept {
                const uint64_t index = e.op == SimOp::link ? 48 + 32 : e.op == SimOp::unlink ? 48 : e.op == SimOp::rename ? 2 * 48 : 0;
                return sizeof(SimPending) + 64 + index + e.bytes.size() + e.name.size() + e.name2.size() + e.target.size() + e.more.size() * sizeof(uint64_t);
            }

            // An entry of the program: applied to the volatile tree, then
            // pending (or, `durable`, persisted with the file's earlier
            // entries: an O_SYNC write). False when the tree refused it
            bool record(SimDisk& d, SimPending e, bool durable = false) {
                e.seq = ++d.seq;
                e.epoch = d.epoch;
                switch (e.op) {
                    // the entries of one name persist in the program's order:
                    // each depends on the last pending one of each name it
                    // touches (a link after an unlink of the name, a rename
                    // over a name after its link or unlink; found by the
                    // disk's fuzzing)
                    case SimOp::link:
                        e.dep1 = creator_of(d, e.dir);
                        if (d.live.find(e.ino)) {
                            e.dep2 = creator_of(d, e.ino);
                        }
                        e.dep3 = namer_of(d, e.dir, e.name);
                        break;
                    case SimOp::unlink:
                        e.dep1 = namer_of(d, e.dir, e.name);
                        if (const SimInode* n = d.live.find(e.ino); n && n->type == file_type::directory) {
                            // a directory removed after everything done in it
                            // (empty in the volatile tree, it may not be in the
                            // durable one until those persist; found by the
                            // disk's fuzzing): its own entries, by the index
                            for (auto it = d.in_dir.lower_bound({e.ino, 0}); it != d.in_dir.end() && it->first == e.ino; ++it) {
                                ++d.visited;
                                e.more.push_back(it->second);
                            }
                        }
                        break;
                    case SimOp::rename:
                        e.dep1 = namer_of(d, e.dir, e.name);
                        e.dep2 = creator_of(d, e.dir2);
                        e.dep3 = namer_of(d, e.dir2, e.name2);
                        break;
                    case SimOp::mode:
                    case SimOp::owner:
                    case SimOp::times:
                        // an inode's metadata after the inode: never dropped
                        // for an inode the durable tree does not have yet
                        e.dep1 = creator_of(d, e.ino);
                        break;
                    default:
                        break;
                }
                const bool made = e.op == SimOp::link && !d.live.find(e.ino);
                e.creates = made;
                if (!apply(d.live, e, &d.open_count)) {
                    return false;
                }
                switch (e.op) {
                    case SimOp::link:
                        d.namer[{e.dir, e.name}] = e.seq;
                        if (made) {
                            d.creator[e.ino] = e.seq;
                        }
                        ++d.links[e.ino];
                        d.in_dir.insert({e.dir, e.seq});
                        break;
                    case SimOp::unlink:
                        d.namer[{e.dir, e.name}] = e.seq;
                        d.in_dir.insert({e.dir, e.seq});
                        break;
                    case SimOp::rename:
                        d.namer[{e.dir, e.name}] = e.seq;
                        d.namer[{e.dir2, e.name2}] = e.seq;
                        d.in_dir.insert({e.dir, e.seq});
                        d.in_dir.insert({e.dir2, e.seq});
                        break;
                    default:
                        break;
                }
                const uint64_t seq = e.seq;
                const uint64_t ino = e.ino;
                d.log_bytes += entry_bytes(e);
                d.pending.insert(seq);
                d.log.push_back(std::move(e));
                if (durable) {
                    // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
                    std::unordered_set<uint64_t> marked;
                    for (auto& p : d.log) {
                        if (p.ino == ino && (p.op == SimOp::write || p.op == SimOp::truncate)) {
                            marked.insert(p.seq);
                        }
                    }
                    persist_marked(d, marked);
                }
                // the writeback: the kernel writes the oldest dirty data out
                // when there is too much of it (any entry may persist early)
                const uint64_t limit = writeback_limit(d);
                if (d.log_bytes > limit) {
                    // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
                    std::unordered_set<uint64_t> marked;
                    uint64_t bytes = d.log_bytes;
                    for (auto& p : d.log) {
                        if (bytes <= limit / 2) {
                            break;
                        }
                        marked.insert(p.seq);
                        bytes -= entry_bytes(p);
                    }
                    persist_marked(d, marked);
                }
                relieve(d);
                return true;
            }

            // The marked entries persisted, in the log's order, with what
            // they need first
            // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
            void persist_marked(SimDisk& d, const std::unordered_set<uint64_t>& given) {
                if (given.empty()) {
                    return;
                }
                // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
                std::unordered_set<uint64_t> marked = given;
                // the dependencies of what is marked, back to front: an
                // entry's dependency is always earlier in the log
                for (auto it = d.log.rbegin(); it != d.log.rend(); ++it) {
                    if (marked.count(it->seq)) {
                        if (it->dep1 && d.pending.count(it->dep1)) {
                            marked.insert(it->dep1);
                        }
                        if (it->dep2 && d.pending.count(it->dep2)) {
                            marked.insert(it->dep2);
                        }
                        if (it->dep3 && d.pending.count(it->dep3)) {
                            marked.insert(it->dep3);
                        }
                        for (uint64_t dep : it->more) {
                            if (d.pending.count(dep)) {
                                marked.insert(dep);
                            }
                        }
                    }
                }
                std::deque<SimPending> rest;
                for (auto& p : d.log) {
                    if (marked.count(p.seq)) {
                        // an inode gone from both trees (a file unlinked and
                        // closed, its unlink persisted) takes nothing more:
                        // its data would be an orphan no name reaches
                        const bool inode_op = p.op == SimOp::write || p.op == SimOp::truncate || p.op == SimOp::mode || p.op == SimOp::owner || p.op == SimOp::times;
                        if (!inode_op || d.durable.find(p.ino) || d.live.find(p.ino)) {
                            (void)apply(d.durable, p, nullptr, &d.live, &d.links);
                        }
                        forget(d, p);
                        d.pending.erase(p.seq);
                        d.log_bytes -= entry_bytes(p);
                    } else {
                        rest.push_back(std::move(p));
                    }
                }
                d.log = std::move(rest);
            }

            // The orphans of a durable tree dropped: files no name reaches
            void drop_orphans(SimTree& t) {
                std::vector<uint64_t> gone;
                for (auto& [ino, n] : t.inodes) {
                    if (ino != 1 && n.nlink == 0) {
                        gone.push_back(ino);
                    }
                }
                for (auto ino : gone) {
                    erase_inode(t, ino);
                }
            }

            // A power loss: the persisted set drawn epoch by epoch, the
            // durable tree what reads see from now on
            void lose_power(SimDisk& d) {
                const uint64_t crash = d.stats.crashes;
                // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
                std::unordered_set<uint64_t> kept;
                // lint-std-hash: ok the disk's inode numbers of directories (simulated_disk_state.h)
                std::unordered_set<uint64_t> missed_dirs;
                size_t i = 0;
                while (i < d.log.size()) {
                    const uint64_t epoch = d.log[i].epoch;
                    bool whole = true;
                    for (; i < d.log.size() && d.log[i].epoch == epoch; ++i) {
                        SimPending& e = d.log[i];
                        const bool names = e.op == SimOp::link || e.op == SimOp::unlink || e.op == SimOp::rename;
                        auto met = [&](uint64_t dep) {
                            return !dep || kept.count(dep) || !d.pending.count(dep);
                        };
                        bool ok = met(e.dep1) && met(e.dep2) && met(e.dep3) && std::all_of(e.more.begin(), e.more.end(), met);
                        if (ok && !d.o.reorder && !whole) {
                            ok = false;
                        }
                        if (ok && !d.o.any_namespace_order && names && (missed_dirs.count(e.dir) || (e.op == SimOp::rename && missed_dirs.count(e.dir2)))) {
                            ok = false;
                        }
                        if (ok) {
                            ok = (draw(d.o.seed, crash, e.seq, SaltPersist) & 1) != 0;
                        }
                        bool applied = false;
                        if (ok && e.op == SimOp::write && e.bytes.size() > d.o.sector && d.o.sector > 0 && unit(draw(d.o.seed, crash, e.seq, SaltTorn)) < d.o.torn) {
                            // torn: some of its sectors, never a part of one
                            bool all = true;
                            uint64_t at = e.offset;
                            const uint64_t end = e.offset + e.bytes.size();
                            uint64_t k = 0;
                            while (at < end) {
                                const uint64_t next = std::min<uint64_t>(end, (at / d.o.sector + 1) * d.o.sector);
                                if (draw(d.o.seed, crash ^ e.seq, k++, SaltSector) & 1) {
                                    SimPending part;
                                    part.op = SimOp::write;
                                    part.ino = e.ino;
                                    part.offset = at;
                                    part.time = e.time;
                                    part.bytes.assign(e.bytes.begin() + ptrdiff_t(at - e.offset), e.bytes.begin() + ptrdiff_t(next - e.offset));
                                    (void)apply(d.durable, part, nullptr, &d.live, &d.links);
                                } else {
                                    all = false;
                                }
                                at = next;
                            }
                            ++d.stats.torn_writes;
                            ok = all;
                            applied = true;
                        }
                        if (ok && !applied) {
                            ok = apply(d.durable, e, nullptr, &d.live, &d.links);
                        }
                        if (ok) {
                            kept.insert(e.seq);
                        } else {
                            whole = false;
                            if (names) {
                                missed_dirs.insert(e.dir);
                                if (e.op == SimOp::rename) {
                                    missed_dirs.insert(e.dir2);
                                }
                            }
                            if (e.op == SimOp::write && !applied) {
                                ++d.stats.lost_writes;
                            }
                        }
                    }
                    if (!whole) {
                        // the barrier: no later epoch persists anything
                        for (; i < d.log.size(); ++i) {
                            if (d.log[i].op == SimOp::write) {
                                ++d.stats.lost_writes;
                            }
                        }
                    }
                }
                d.log.clear();
                d.pending.clear();
                d.namer.clear();
                d.creator.clear();
                d.links.clear();
                d.in_dir.clear();
                d.log_bytes = 0;
                drop_orphans(d.durable);
                d.live = d.durable;
                d.excess_floor = 0;
            }

            // --- faults and the simulation's devices ----------------------

            bool rate(const SimDisk& d, double p, uint64_t a, uint64_t b, uint64_t salt) noexcept {
                return p > 0 && unit(draw(d.o.seed, a, b, salt)) < p;
            }

            // One operation's device time and trace event under a
            // simulation's run; nothing in a standalone disk
            void device(SimDisk& d, [[maybe_unused]] std::string_view op, [[maybe_unused]] const string& path, [[maybe_unused]] uint64_t a, [[maybe_unused]] uint64_t b, [[maybe_unused]] int result) {
#if SGCL_SIMULATION
                if (!sim::detail::running()) {
                    return;
                }
                duration l = d.o.latency;
                if (d.o.jitter > duration::zero()) {
                    l = l + duration(std::chrono::nanoseconds(int64_t(draw(d.o.seed, a, b, SaltLatency) % uint64_t(d.o.jitter.nanoseconds() + 1))));
                }
                if (rate(d, d.o.slow, a, b, SaltSlow) || buggify(fault::slow_io)) {
                    l = d.o.slow_latency;
                }
                sim::detail::charge(l);
                std::string text = "\"op\":\"";
                text += op;
                text += "\",\"path\":\"";
                text += path.as_string_view();
                text += "\",\"r\":";
                text += std::to_string(result);
                sim::detail::trace_device("disk", text);
#else
                (void)d;
#endif
            }

            SimInode* open_inode(SimFile& f, const char* op, int& e) {
                SimDisk& d = *f.disk;
                if (f.closed) {
                    e = EBADF;
                    return nullptr;
                }
                if (f.generation != d.generation) {
                    e = EIO;   // the disk crashed since the file was opened
                    return nullptr;
                }
                SimInode* n = d.live.find(f.ino);
                if (!n) {
                    e = EIO;
                }
                (void)op;
                return n;
            }

            file_info info_of_inode(const SimInode& n, uint64_t ino, const string& path) {
                file_info i;
                i.name = io::path::base(path);
                i.size = n.type == file_type::symlink ? n.target.size() : n.type == file_type::directory ? 64 : n.data.size();
                i.type = n.type;
                i.mode = static_cast<permissions>(n.mode & 07777);
                i.modified = file_time(std::chrono::nanoseconds(n.mtime));
                i.links = n.nlink;
                i.uid = n.uid;
                i.gid = n.gid;
                i.device = 1;       // one simulated disk: one device
                i.inode = ino;
                return i;
            }

            // A new inode linked at the place found
            bool create_at(SimDisk& d, const Where& w, file_type type, unsigned mode, const std::string& target, uint64_t& ino) {
                ino = d.next_ino++;
                SimPending e;
                e.op = SimOp::link;
                e.dir = w.dir;
                e.name = w.name;
                e.ino = ino;
                e.type = type;
                e.mode = mode;
                e.size = d.owner;   // what the program makes belongs to the disk's owner: a machine's account (DESIGN 1585)
                e.target = target;
                e.time = now_ns();
                return record(d, std::move(e));
            }

            void release_locks(SimDisk& d, uint64_t owner) {
                for (auto it = d.locks.begin(); it != d.locks.end();) {
                    std::erase_if(it->second, [owner](const SimLock& l) { return l.owner == owner; });
                    it = it->second.empty() ? d.locks.erase(it) : std::next(it);
                }
            }

            // Setup by the test (add_file, import, the constructor): applied
            // to both trees, durable at once
            bool setup(SimDisk& d, SimPending e) {
                e.seq = 0;
                if (!apply(d.live, e, &d.open_count)) {
                    return false;
                }
                (void)apply(d.durable, e, nullptr);
                return true;
            }

            // The directories of a path made in both trees, as mkdir -p
            int setup_dirs(SimDisk& d, std::string_view path, uint64_t& dir) {
                std::deque<std::string> parts;
                split_path(path, parts);
                dir = 1;
                for (auto& name : parts) {
                    SimInode* n = d.live.find(dir);
                    if (!n || n->type != file_type::directory) {
                        return ENOTDIR;
                    }
                    auto it = n->entries.find(name);
                    if (it != n->entries.end()) {
                        dir = it->second;
                        continue;
                    }
                    SimPending e;
                    e.op = SimOp::link;
                    e.dir = dir;
                    e.name = name;
                    e.ino = d.next_ino++;
                    e.type = file_type::directory;
                    e.mode = 0755;
                    e.time = now_ns();
                    const uint64_t ino = e.ino;
                    if (!setup(d, std::move(e))) {
                        return EIO;
                    }
                    dir = ino;
                }
                return 0;
            }

            int setup_file(SimDisk& d, std::string_view path, const std::byte* data, size_t n, unsigned mode, file_type type = file_type::regular, std::string target = {}) {
                std::string p(path);
                const auto cut = p.find_last_of('/');
                const std::string dir_part = cut == std::string::npos ? std::string() : p.substr(0, cut);
                const std::string name = cut == std::string::npos ? p : p.substr(cut + 1);
                if (name.empty() || name == "." || name == "..") {
                    return EINVAL;
                }
                uint64_t dir;
                if (int e = setup_dirs(d, dir_part, dir)) {
                    return e;
                }
                SimInode* parent = d.live.find(dir);
                uint64_t ino;
                if (auto it = parent->entries.find(name); it != parent->entries.end()) {
                    SimInode* old = d.live.find(it->second);
                    if (!old || old->type != type || type != file_type::regular) {
                        return EEXIST;
                    }
                    ino = it->second;
                    SimPending t;
                    t.op = SimOp::truncate;
                    t.ino = ino;
                    t.size = 0;
                    t.time = now_ns();
                    (void)setup(d, std::move(t));
                } else {
                    SimPending e;
                    e.op = SimOp::link;
                    e.dir = dir;
                    e.name = name;
                    e.ino = ino = d.next_ino++;
                    e.type = type;
                    e.mode = mode;
                    e.target = std::move(target);
                    e.time = now_ns();
                    if (!setup(d, std::move(e))) {
                        return EIO;
                    }
                }
                if (type == file_type::regular && n > 0) {
                    SimPending w;
                    w.op = SimOp::write;
                    w.ino = ino;
                    w.offset = 0;
                    w.bytes.assign(data, data + n);
                    w.time = now_ns();
                    (void)setup(d, std::move(w));
                }
                return 0;
            }

            expected<file, error> make_file(SimDisk& d, const tracked_ptr<SimDisk>& self, const string& path, uint64_t ino, open_flags flags, bool dir) {
                tracked_ptr<SimFile> f = make_tracked<SimFile>();
                f->disk = self;
                f->path = path;
                f->ino = ino;
                f->generation = d.generation;
                f->id = d.next_open++;
                f->read = (flags & open_flags::read) || !(flags & open_flags::write);
                f->write = flags & open_flags::write;
                f->append = flags & open_flags::append;
                f->sync = flags & open_flags::sync;
                f->dir = dir;
                ++d.open_count[ino];
                return FileAccess::make(make_tracked<FileState>(f, path));
            }

            tracked_ptr<SimDisk> self_of(SimDisk& d) {
                return tracked_ptr<SimDisk>(&d);
            }
        }

        tracked_ptr<SimDisk> sim_disk_lookup() noexcept {
            if (SimDisk* s = sim_disk_scope) {
                return tracked_ptr<SimDisk>(s);   // a blocking job's: its submitter's
            }
            if (auto t = sim_current_disk.get(); t && *t) {
                return *t;
            }
            if (disk_installed.load(std::memory_order_acquire)) {
                std::lock_guard lock(install_lock());
                return tracked_ptr<SimDisk>(installed_root().ptr());
            }
            return tracked_ptr<SimDisk>();
        }

        tracked_ptr<SimFile> sim_file_of(const file& f) noexcept {
            if (!f) {
                return tracked_ptr<SimFile>();
            }
            return FileAccess::state(f)->sim();
        }

        // --- an open file ---------------------------------------------------

        expected<size_t, error> sim_read(SimFile& f, span<byte> buffer, const uint64_t* at) {
            SimDisk& d = *f.disk;
            std::unique_lock lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "read", e);
            if (!n) {
                return fail_with(e, at ? "read_at" : "read", f.path);
            }
            const uint64_t k = f.ops++;
            if (f.dir || n->type == file_type::directory) {
                return fail_with(EISDIR, "read", f.path);
            }
            if (!f.read) {
                return fail_with(EBADF, "read", f.path);
            }
            ++d.stats.reads;
            if (rate(d, d.o.read_error, f.id, k, SaltRead) || buggify(fault::io_error)) {
                ++d.stats.faults;
                device(d, "read", f.path, f.id, k, EIO);
                return fail_with(EIO, at ? "read_at" : "read", f.path);
            }
            const uint64_t from = at ? *at : f.pos;
            if (from > MaxOffset) {   // pread(2): an offset past off_t's range
                return fail_with(EINVAL, "read_at", f.path);
            }
            size_t take = 0;
            if (from < n->data.size()) {
                take = size_t(std::min<uint64_t>(buffer.size(), n->data.size() - from));
            }
            if (take > 1 && buggify(fault::short_io)) {
                take = 1 + size_t(draw(d.o.seed, f.id, k, SaltShort) % (take - 1));   // a read interrupted by a signal: fewer bytes than there are
                ++d.stats.faults;
            }
            if (take > 0) {
                sgcl::detail::copy_bytes(buffer.data(), n->data.data() + from, take);
                if (d.o.corruption > 0 && d.o.sector > 0) {
                    // a latent sector error: a bit of a sector read flipped, in
                    // what is given only
                    const uint64_t first = from / d.o.sector;
                    const uint64_t last = (from + take - 1) / d.o.sector;
                    for (uint64_t s = first; s <= last; ++s) {
                        if (rate(d, d.o.corruption, f.ino * 1000003u + s, k, SaltCorrupt)) {
                            const uint64_t lo = std::max<uint64_t>(from, s * d.o.sector);
                            const uint64_t hi = std::min<uint64_t>(from + take, (s + 1) * d.o.sector);
                            const uint64_t bit = draw(d.o.seed, s, k, SaltBit) % ((hi - lo) * 8);
                            auto* p = reinterpret_cast<unsigned char*>(buffer.data()) + (lo - from) + bit / 8;
                            *p = static_cast<unsigned char>(*p ^ (1u << (bit % 8)));
                            ++d.stats.faults;
                        }
                    }
                }
            }
            if (!at) {
                f.pos += take;
            }
            device(d, "read", f.path, f.id, k, 0);
            return take;
        }

        expected<size_t, error> sim_write(SimFile& f, span<const byte> data, const uint64_t* at) {
            SimDisk& d = *f.disk;
            std::unique_lock lock(d.m);
            const char* op = at ? "write_at" : "write";
            int e = 0;
            SimInode* n = open_inode(f, op, e);
            if (!n) {
                return fail_with(e, op, f.path);
            }
            const uint64_t k = f.ops++;
            if (f.dir || n->type == file_type::directory) {
                return fail_with(EISDIR, op, f.path);
            }
            if (!f.write) {
                return fail_with(EBADF, op, f.path);
            }
            // off_t's range, as pwrite(2) and write(2) check it: an offset
            // past it EINVAL, a write that would end past it short, and EFBIG
            // when not one byte fits (offset + size never wraps below)
            const uint64_t offset = at ? *at : (f.append ? n->data.size() : f.pos);
            if (offset > MaxOffset) {
                return fail_with(EINVAL, op, f.path);
            }
            if (data.empty()) {
                return size_t(0);
            }
            if (offset == MaxOffset) {
                return fail_with(EFBIG, op, f.path);
            }
            ++d.stats.writes;
            if (rate(d, d.o.write_error, f.id, k, SaltWrite) || buggify(fault::io_error)) {
                ++d.stats.faults;
                device(d, op, f.path, f.id, k, EIO);
                return fail_with(EIO, op, f.path);
            }
            if (buggify(fault::no_space)) {
                ++d.stats.faults;
                device(d, op, f.path, f.id, k, ENOSPC);
                return fail_with(ENOSPC, op, f.path);
            }
            uint64_t take = std::min<uint64_t>(data.size(), MaxOffset - offset);
            if (take > 1 && buggify(fault::short_io)) {
                take = 1 + draw(d.o.seed, f.id, k, SaltShort) % (take - 1);   // a partial write: the caller's loop writes the rest
                ++d.stats.faults;
            }
            // the capacity: the write that crosses it is short, the next one ENOSPC
            const uint64_t have = footprint(*n);
            const uint64_t end = offset + take;
            if (end > have) {
                const uint64_t grow = end - have;
                const uint64_t space = d.o.capacity > d.live.used ? d.o.capacity - d.live.used : 0;
                if (grow > space) {
                    const uint64_t over = grow - space;
                    if (over >= take) {
                        device(d, op, f.path, f.id, k, ENOSPC);
                        return fail_with(ENOSPC, op, f.path);
                    }
                    take -= over;
                }
            }
            SimPending w;
            w.op = SimOp::write;
            w.ino = f.ino;
            w.offset = offset;
            w.bytes.assign(data.data(), data.data() + take);
            w.time = now_ns();
            (void)record(d, std::move(w), f.sync);
            if (!at) {
                f.pos = offset + take;
            }
            device(d, op, f.path, f.id, k, 0);
            return size_t(take);
        }

        expected<uint64_t, error> sim_seek(SimFile& f, int64_t offset, seek_from from) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "seek", e);
            if (!n) {
                return fail_with(e, "seek", f.path);
            }
            // lseek(2): a position before the beginning EINVAL, one off_t
            // cannot hold EOVERFLOW (the sum checked, never wrapped)
            const int64_t base = from == seek_from::begin ? 0 : from == seek_from::current ? int64_t(f.pos) : int64_t(n->data.size());
            int64_t to = 0;
            if (__builtin_add_overflow(base, offset, &to)) {
                return fail_with(EOVERFLOW, "seek", f.path);   // base is never negative: only a sum past INT64_MAX
            }
            if (to < 0) {
                return fail_with(EINVAL, "seek", f.path);
            }
            f.pos = uint64_t(to);
            return f.pos;
        }

        expected<void, error> sim_close(SimFile& f) noexcept {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            if (f.closed) {
                return {};
            }
            f.closed = true;
            release_locks(d, f.id);
            if (f.generation == d.generation) {
                if (auto it = d.open_count.find(f.ino); it != d.open_count.end() && --it->second == 0) {
                    d.open_count.erase(it);
                    if (SimInode* n = d.live.find(f.ino); n && n->nlink == 0 && n->type != file_type::directory) {
                        erase_inode(d.live, f.ino);   // unlinked while open: gone with its last open file
                        drop_closed_orphan(d, f.ino);
                        relieve(d);
                    }
                }
            }
            return {};
        }

        bool sim_closed(const SimFile& f) noexcept {
            std::lock_guard lock(f.disk->m);
            return f.closed;
        }

        expected<void, error> sim_sync(SimFile& f, int kind) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            const char* op = kind == 0 ? "sync" : kind == 1 ? "sync_data" : "barrier";
            int e = 0;
            SimInode* n = open_inode(f, op, e);
            if (!n) {
                return fail_with(e, op, f.path);
            }
            const uint64_t k = f.ops++;
            ++d.stats.syncs;
            if (rate(d, d.o.sync_error, f.id, k, SaltSync) || buggify(fault::io_error)) {
                // the write-back failed: the file's pending writes stay
                // visible but never become durable (fsync(2), "fsyncgate");
                // its truncates, metadata, stay pending, as a journal still
                // commits them (dropped, they would leave the durable tree
                // larger than the volatile one for good)
                ++d.stats.faults;
                std::deque<SimPending> rest;
                for (auto& p : d.log) {
                    if (p.ino == f.ino && p.op == SimOp::write) {
                        d.pending.erase(p.seq);
                        d.log_bytes -= entry_bytes(p);
                        ++d.stats.lost_writes;
                    } else {
                        rest.push_back(std::move(p));
                    }
                }
                d.log = std::move(rest);
                device(d, op, f.path, f.id, k, EIO);
                return fail_with(EIO, op, f.path);
            }
            // sync_data: the data and the size durable, as io documents it on
            // every system (fdatasync, F_FULLFSYNC); barrier() orders alone
            const bool data_only = kind == 1;
            if (kind == 2) {
                ++d.epoch;   // a barrier: what came before persists before anything after
                device(d, op, f.path, f.id, k, 0);
                return {};
            }
            // lint-std-hash: ok the disk's seqs (simulated_disk_state.h)
            std::unordered_set<uint64_t> marked;
            if (n->type == file_type::directory) {
                // its names: the entries naming in it, by the index
                for (auto it = d.in_dir.lower_bound({f.ino, 0}); it != d.in_dir.end() && it->first == f.ino; ++it) {
                    ++d.visited;
                    marked.insert(it->second);
                }
            } else {
                for (auto& p : d.log) {
                    ++d.visited;
                    if (p.ino == f.ino) {
                        const bool data = p.op == SimOp::write || p.op == SimOp::truncate;
                        if (data || (!data_only && (p.op == SimOp::mode || p.op == SimOp::owner || p.op == SimOp::times))) {
                            marked.insert(p.seq);
                        }
                    }
                }
            }
            persist_marked(d, marked);
            relieve(d);
            ++d.epoch;
            device(d, op, f.path, f.id, k, 0);
            return {};
        }

        expected<void, error> sim_allocate(SimFile& f, uint64_t size) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "allocate", e);
            if (!n) {
                return fail_with(e, "allocate", f.path);
            }
            if (!f.write || n->type != file_type::regular) {
                return fail_with(EBADF, "allocate", f.path);
            }
            if (size > MaxOffset) {   // posix_fallocate(3): past the largest file
                return fail_with(EFBIG, "allocate", f.path);
            }
            const uint64_t have = footprint(*n);
            if (size > have) {
                const uint64_t space = d.o.capacity > d.live.used ? d.o.capacity - d.live.used : 0;
                if (size - have > space) {
                    return fail_with(ENOSPC, "allocate", f.path);
                }
                d.live.used += size - have;
                n->reserved = size;
            }
            if (size > n->data.size()) {
                SimPending t;
                t.op = SimOp::truncate;
                t.ino = f.ino;
                t.size = size;
                t.time = now_ns();
                (void)record(d, std::move(t));
            }
            device(d, "allocate", f.path, f.id, f.ops++, 0);
            return {};
        }

        expected<void, error> sim_truncate(SimFile& f, uint64_t size) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "truncate", e);
            if (!n) {
                return fail_with(e, "truncate", f.path);
            }
            if (!f.write || n->type != file_type::regular) {
                return fail_with(n->type == file_type::directory ? EISDIR : EINVAL, "truncate", f.path);
            }
            if (size > MaxOffset) {   // ftruncate(2): a length past off_t's range
                return fail_with(EINVAL, "truncate", f.path);
            }
            if (size > footprint(*n) && size - footprint(*n) > (d.o.capacity > d.live.used ? d.o.capacity - d.live.used : 0)) {
                return fail_with(ENOSPC, "truncate", f.path);
            }
            SimPending t;
            t.op = SimOp::truncate;
            t.ino = f.ino;
            t.size = size;
            t.time = now_ns();
            (void)record(d, std::move(t));
            device(d, "truncate", f.path, f.id, f.ops++, 0);
            return {};
        }

        expected<file_info, error> sim_fstat(SimFile& f) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "stat", e);
            if (!n) {
                return fail_with(e, "stat", f.path);
            }
            return info_of_inode(*n, f.ino, f.path);
        }

        expected<void, error> sim_fchmod(SimFile& f, permissions p) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            if (!open_inode(f, "chmod", e)) {
                return fail_with(e, "chmod", f.path);
            }
            SimPending m;
            m.op = SimOp::mode;
            m.ino = f.ino;
            m.mode = static_cast<unsigned>(p);
            (void)record(d, std::move(m));
            return {};
        }

        expected<void, error> sim_fchown(SimFile& f, int uid, int gid) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            SimInode* n = open_inode(f, "chown", e);
            if (!n) {
                return fail_with(e, "chown", f.path);
            }
            SimPending m;
            m.op = SimOp::owner;
            m.ino = f.ino;
            m.size = (uint64_t(uid < 0 ? n->uid : uint32_t(uid)) << 32) | (gid < 0 ? n->gid : uint32_t(gid));
            (void)record(d, std::move(m));
            return {};
        }

        int sim_lock(SimFile& f, const lock_options& o, bool) {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            int e = 0;
            if (!open_inode(f, "lock", e)) {
                return e;
            }
            const bool range = lock_is_range(o);
            if (range && (o.offset > uint64_t(INT64_MAX) || o.length > uint64_t(INT64_MAX))) {
                return EINVAL;
            }
            const bool exclusive = o.mode == lock_mode::exclusive;
            auto& held = d.locks[f.ino];
            auto overlaps = [&](const SimLock& l) {
                if (l.range != range) {
                    return false;   // flock and ranges are separate families
                }
                if (!range) {
                    return true;
                }
                const uint64_t a_end = o.length ? o.offset + o.length : UINT64_MAX;
                const uint64_t b_end = l.length ? l.offset + l.length : UINT64_MAX;
                return o.offset < b_end && l.offset < a_end;
            };
            for (auto& l : held) {
                if (l.owner != f.id && overlaps(l) && (exclusive || l.exclusive)) {
                    return EWOULDBLOCK;
                }
            }
            if (!range) {
                std::erase_if(held, [&](const SimLock& l) { return l.owner == f.id && !l.range; });   // a second flock converts the first
            }
            held.push_back(SimLock{f.id, exclusive, range, o.offset, o.length});
            return 0;
        }

        int sim_unlock(SimFile& f, bool range, uint64_t offset, uint64_t length) noexcept {
            SimDisk& d = *f.disk;
            std::lock_guard lock(d.m);
            auto it = d.locks.find(f.ino);
            if (it == d.locks.end()) {
                return 0;
            }
            std::erase_if(it->second, [&](const SimLock& l) {
                return l.owner == f.id && l.range == range && (!range || (l.offset == offset && l.length == length));
            });
            if (it->second.empty()) {
                d.locks.erase(it);
            }
            return 0;
        }

        // --- paths ------------------------------------------------------------

        expected<file, error> sim_open(SimDisk& d, const string& path, open_flags flags, permissions p) {
            std::unique_lock lock(d.m);
            const uint64_t k = d.ops++;
            if (buggify(fault::too_many_files)) {
                ++d.stats.faults;
                device(d, "open", path, 0, k, EMFILE);
                return fail_with(EMFILE, "open", path);
            }
            const bool create = flags & open_flags::create;
            const bool exclusive = create && (flags & open_flags::exclusive);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), !exclusive, w)) {
                return fail_with(e, "open", path);
            }
            uint64_t ino = w.ino;
            if (ino == 0) {
                if (!create) {
                    return fail_with(ENOENT, "open", path);
                }
                if (!create_at(d, w, file_type::regular, static_cast<unsigned>(p) & 07777, std::string(), ino)) {
                    return fail_with(EIO, "open", path);
                }
            } else {
                if (exclusive) {
                    return fail_with(EEXIST, "open", path);
                }
                SimInode* n = d.live.find(ino);
                if (n->type == file_type::directory) {
                    if (flags & open_flags::write) {
                        return fail_with(EISDIR, "open", path);
                    }
                    device(d, "open", path, 0, k, 0);
                    return make_file(d, self_of(d), path, ino, flags, true);
                }
                if (n->type == file_type::symlink) {
                    return fail_with(ELOOP, "open", path);
                }
                if ((flags & open_flags::truncate) && (flags & open_flags::write) && !n->data.empty()) {
                    SimPending t;
                    t.op = SimOp::truncate;
                    t.ino = ino;
                    t.size = 0;
                    t.time = now_ns();
                    (void)record(d, std::move(t));
                }
            }
            device(d, "open", path, 0, k, 0);
            return make_file(d, self_of(d), path, ino, flags, false);
        }

        expected<file_info, error> sim_stat(SimDisk& d, const string& path, bool follow) {
            std::lock_guard lock(d.m);
            const char* op = follow ? "stat" : "lstat";
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), follow, w)) {
                return fail_with(e, op, path);
            }
            SimInode* n = w.ino ? d.live.find(w.ino) : nullptr;
            if (!n) {
                return fail_with(ENOENT, op, path);
            }
            return info_of_inode(*n, w.ino, path);
        }

        expected<void, error> sim_mkdir(SimDisk& d, const string& path, permissions p) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), false, w)) {
                return fail_with(e, "mkdir", path);
            }
            if (w.ino) {
                return fail_with(EEXIST, "mkdir", path);
            }
            uint64_t ino;
            if (!create_at(d, w, file_type::directory, static_cast<unsigned>(p) & 07777, std::string(), ino)) {
                return fail_with(EIO, "mkdir", path);
            }
            device(d, "mkdir", path, 0, d.ops++, 0);
            return {};
        }

        expected<void, error> sim_remove(SimDisk& d, const string& path) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), false, w)) {
                return fail_with(e, "remove", path);
            }
            if (!w.ino) {
                return fail_with(ENOENT, "remove", path);
            }
            if (w.name.empty()) {
                return fail_with(w.ino == 1 ? EBUSY : EINVAL, "remove", path);
            }
            SimInode* n = d.live.find(w.ino);
            if (n && n->type == file_type::directory && !n->entries.empty()) {
                return fail_with(ENOTEMPTY, "remove", path);
            }
            SimPending e;
            e.op = SimOp::unlink;
            e.dir = w.dir;
            e.name = w.name;
            e.ino = w.ino;
            e.time = now_ns();
            if (!record(d, std::move(e))) {
                return fail_with(EIO, "remove", path);
            }
            device(d, "remove", path, 0, d.ops++, 0);
            return {};
        }

        expected<void, error> sim_rename(SimDisk& d, const string& from, const string& to) {
            std::lock_guard lock(d.m);
            const string both = from + " " + to;
            Where a, b;
            if (int e = resolve(d.live, from.as_string_view(), false, a)) {
                return fail_with(e, "rename", both);
            }
            if (!a.ino) {
                return fail_with(ENOENT, "rename", both);
            }
            if (int e = resolve(d.live, to.as_string_view(), false, b)) {
                return fail_with(e, "rename", both);
            }
            if (a.name.empty() || b.name.empty()) {
                return fail_with(EBUSY, "rename", both);
            }
            if (buggify(fault::io_error)) {
                ++d.stats.faults;
                device(d, "rename", both, 0, d.ops++, EIO);
                return fail_with(EIO, "rename", both);
            }
            SimInode* n = d.live.find(a.ino);
            const bool is_dir = n->type == file_type::directory;
            if (is_dir && is_ancestor(d.live, a.ino, b.dir)) {
                return fail_with(EINVAL, "rename", both);
            }
            if (b.ino && b.ino != a.ino) {
                SimInode* old = d.live.find(b.ino);
                const bool old_dir = old && old->type == file_type::directory;
                if (old_dir && !is_dir) {
                    return fail_with(EISDIR, "rename", both);
                }
                if (!old_dir && is_dir) {
                    return fail_with(ENOTDIR, "rename", both);
                }
                if (old_dir && !old->entries.empty()) {
                    return fail_with(ENOTEMPTY, "rename", both);
                }
            }
            if (b.ino == a.ino) {
                // two names of the same file (or one name twice): rename(2)
                // does nothing and succeeds; nothing pending either, which
                // replayed on the durable tree, where the target may not yet
                // name the file, would move the source
                device(d, "rename", both, 0, d.ops++, 0);
                return {};
            }
            SimPending e;
            e.op = SimOp::rename;
            e.dir = a.dir;
            e.name = a.name;
            e.dir2 = b.dir;
            e.name2 = b.name;
            e.ino = a.ino;
            e.time = now_ns();
            if (!record(d, std::move(e))) {
                return fail_with(EIO, "rename", both);
            }
            device(d, "rename", both, 0, d.ops++, 0);
            return {};
        }

        expected<void, error> sim_symlink(SimDisk& d, const string& target, const string& link) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, link.as_string_view(), false, w)) {
                return fail_with(e, "symlink", link);
            }
            if (w.ino) {
                return fail_with(EEXIST, "symlink", link);
            }
            uint64_t ino;
            if (target.empty() || !create_at(d, w, file_type::symlink, 0777, target.str(), ino)) {
                return fail_with(target.empty() ? ENOENT : EIO, "symlink", link);
            }
            return {};
        }

        expected<void, error> sim_link(SimDisk& d, const string& target, const string& link) {
            std::lock_guard lock(d.m);
            Where t, w;
            if (int e = resolve(d.live, target.as_string_view(), false, t)) {
                return fail_with(e, "link", link);
            }
            if (!t.ino) {
                return fail_with(ENOENT, "link", link);
            }
            if (d.live.find(t.ino)->type == file_type::directory) {
                return fail_with(EPERM, "link", link);
            }
            if (int e = resolve(d.live, link.as_string_view(), false, w)) {
                return fail_with(e, "link", link);
            }
            if (w.ino) {
                return fail_with(EEXIST, "link", link);
            }
            SimPending e;
            e.op = SimOp::link;
            e.dir = w.dir;
            e.name = w.name;
            e.ino = t.ino;
            e.time = now_ns();
            if (!record(d, std::move(e))) {
                return fail_with(EIO, "link", link);
            }
            return {};
        }

        expected<string, error> sim_read_link(SimDisk& d, const string& link) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, link.as_string_view(), false, w)) {
                return fail_with(e, "read_link", link);
            }
            SimInode* n = w.ino ? d.live.find(w.ino) : nullptr;
            if (!n) {
                return fail_with(ENOENT, "read_link", link);
            }
            if (n->type != file_type::symlink) {
                return fail_with(EINVAL, "read_link", link);
            }
            return string(n->target);
        }

        expected<void, error> sim_chmod(SimDisk& d, const string& path, permissions p) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), true, w)) {
                return fail_with(e, "chmod", path);
            }
            if (!w.ino) {
                return fail_with(ENOENT, "chmod", path);
            }
            SimPending m;
            m.op = SimOp::mode;
            m.ino = w.ino;
            m.mode = static_cast<unsigned>(p);
            (void)record(d, std::move(m));
            return {};
        }

        expected<void, error> sim_chown(SimDisk& d, const string& path, int uid, int gid, bool follow) {
            std::lock_guard lock(d.m);
            const char* op = follow ? "chown" : "lchown";
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), follow, w)) {
                return fail_with(e, op, path);
            }
            SimInode* n = w.ino ? d.live.find(w.ino) : nullptr;
            if (!n) {
                return fail_with(ENOENT, op, path);
            }
            SimPending m;
            m.op = SimOp::owner;
            m.ino = w.ino;
            m.size = (uint64_t(uid < 0 ? n->uid : uint32_t(uid)) << 32) | (gid < 0 ? n->gid : uint32_t(gid));
            (void)record(d, std::move(m));
            return {};
        }

        int sim_setup_directory(SimDisk& d, std::string_view path, unsigned mode, uint32_t uid, uint32_t gid) {
            // a path resolve would refuse (a name longer than 255 bytes, the
            // whole longer than 4096) is no directory io could reach: not made
            if (path.size() > 4096) {
                return ENAMETOOLONG;
            }
            for (size_t i = 0; i < path.size();) {
                size_t j = path.find('/', i);
                j = j == std::string_view::npos ? path.size() : j;
                if (j - i > 255) {
                    return ENAMETOOLONG;
                }
                i = j + 1;
            }
            std::lock_guard lock(d.m);
            std::string p(path);
            while (p.size() > 1 && p.back() == '/') {
                p.pop_back();
            }
            const auto cut = p.find_last_of('/');
            const std::string name = cut == std::string::npos ? p : p.substr(cut + 1);
            if (name.empty() || name == "." || name == "..") {
                return EINVAL;
            }
            uint64_t dir;
            if (int e = setup_dirs(d, cut == std::string::npos ? std::string_view() : std::string_view(p).substr(0, cut), dir)) {
                return e;
            }
            SimInode* parent = d.live.find(dir);
            if (auto it = parent->entries.find(name); it != parent->entries.end()) {
                const SimInode* there = d.live.find(it->second);
                return there && there->type == file_type::directory ? 0 : EEXIST;
            }
            SimPending e;
            e.op = SimOp::link;
            e.dir = dir;
            e.name = name;
            e.ino = d.next_ino++;
            e.type = file_type::directory;
            e.mode = mode & 07777;
            e.size = (uint64_t(uid) << 32) | gid;
            e.time = now_ns();
            return setup(d, std::move(e)) ? 0 : EIO;
        }

        expected<void, error> sim_set_modified(SimDisk& d, const string& path, file_time t) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), true, w)) {
                return fail_with(e, "set_modified", path);
            }
            if (!w.ino) {
                return fail_with(ENOENT, "set_modified", path);
            }
            SimPending m;
            m.op = SimOp::times;
            m.ino = w.ino;
            m.time = t.time_since_epoch().count();
            (void)record(d, std::move(m));
            return {};
        }

        expected<void, error> sim_read_dir_into(SimDisk& d, const string& path, vector<directory_entry>& entries, bool with_paths) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), true, w)) {
                return fail_with(e, "read_dir", path);
            }
            SimInode* n = w.ino ? d.live.find(w.ino) : nullptr;
            if (!n) {
                return fail_with(ENOENT, "read_dir", path);
            }
            if (n->type != file_type::directory) {
                return fail_with(ENOTDIR, "read_dir", path);
            }
            for (auto& [name, ino] : n->entries) {   // in the order of the names, as io's listing sorts
                directory_entry e;
                e.name = string(name);
                if (with_paths) {
                    e.path = io::path::join(path, e.name);
                }
                SimInode* c = d.live.find(ino);
                e.type = c ? c->type : file_type::unknown;
                entries.push_back(std::move(e));
            }
            device(d, "read_dir", path, 0, d.ops++, 0);
            return {};
        }

        expected<void, error> sim_copy_file(SimDisk& d, const string& from, const string& to) {
            const tracked_ptr<SimDisk> self = self_of(d);
            auto in = sim_open(d, from, open_flags::read, permissions(0666));
            if (!in) {
                return unexpected<error>(in.error());
            }
            auto info = in->stat();
            if (!info) {
                (void)in->close();
                return unexpected<error>(info.error());
            }
            if (!info->is_regular()) {
                (void)in->close();
                return fail_with(EINVAL, "copy_file", from);
            }
            auto out = sim_open(d, to, open_flags::write | open_flags::create | open_flags::truncate, info->mode);
            if (!out) {
                (void)in->close();
                return unexpected<error>(out.error());
            }
            vector<byte> buf;
            buf.resize(64 * 1024);
            for (;;) {
                auto n = in->read(buf.as_slice());
                if (!n) {
                    (void)in->close();
                    (void)out->close();
                    return unexpected<error>(n.error());
                }
                if (*n == 0) {
                    break;
                }
                size_t done = 0;
                while (done < *n) {
                    auto w = out->write(buf.as_slice().subspan(done, *n - done));
                    if (!w) {
                        (void)in->close();
                        (void)out->close();
                        return unexpected<error>(w.error());
                    }
                    done += *w;
                }
            }
            (void)in->close();
            return out->close();
        }

        // write_file(..., {.atomic = true}) on a simulated disk: its own
        // steps through the model (a temporary beside the file, written,
        // synced, renamed over the path, the directory synced), so that its
        // atomicity is the model's to prove, not assumed
        expected<void, error> sim_replace_file(SimDisk& d, const string& path, span<const byte> data, permissions p) {
            string dir = io::path::dir(path);
            string temp;
            {
                std::lock_guard lock(d.m);
                temp = io::path::join(dir, string("." + io::path::base(path).str() + ".tmp" + std::to_string(++d.temps)));
            }
            auto f = sim_open(d, temp, open_flags::write | open_flags::create | open_flags::exclusive, permissions(static_cast<unsigned>(p) & 07777));
            if (!f) {
                return unexpected<error>(f.error());
            }
            auto undo = [&](error e) -> expected<void, error> {
                (void)f->close();
                (void)sim_remove(d, temp);
                return unexpected<error>(std::move(e));
            };
            size_t done = 0;
            while (done < data.size()) {
                auto w = f->write(data.subspan(done));
                if (!w) {
                    return undo(w.error());
                }
                done += *w;
            }
            if (auto s = f->sync(); !s) {
                return undo(s.error());
            }
            if (auto c = f->close(); !c) {
                (void)sim_remove(d, temp);
                return c;
            }
            if (auto r = sim_rename(d, temp, path); !r) {
                (void)sim_remove(d, temp);
                return r;
            }
            auto dirf = sim_open(d, dir, open_flags::read, permissions(0));
            if (!dirf) {
                return unexpected<error>(dirf.error());
            }
            auto s = dirf->sync();
            (void)dirf->close();
            return s;
        }

        expected<disk_space, error> sim_disk_usage(SimDisk& d, const string& path) {
            std::lock_guard lock(d.m);
            Where w;
            if (int e = resolve(d.live, path.as_string_view(), true, w); e || !w.ino) {
                return fail_with(e ? e : ENOENT, "disk_usage", path);
            }
            disk_space s;
            s.total = d.o.capacity;
            s.used = std::min(d.live.used, d.o.capacity);
            s.available = s.total - s.used;
            return s;
        }
        // remove_all: the tree below the path removed deepest first, on an
        // explicit stack; nothing there is no error (Go's RemoveAll)
        expected<void, error> sim_remove_all(SimDisk& d, const string& path) {
            auto top = sim_stat(d, path, false);
            if (!top) {
                return top.error().is_not_found() ? expected<void, error>() : unexpected<error>(top.error());
            }
            struct Item {
                string path;
                bool listed;
            };
            vector<Item> stack;   // managed: its items hold strings (tracked words)
            stack.push_back(Item{path, false});
            while (!stack.empty()) {
                Item it = std::move(stack.back());
                stack.pop_back();
                auto info = sim_stat(d, it.path, false);
                if (!info) {
                    if (info.error().is_not_found()) {
                        continue;
                    }
                    return unexpected<error>(info.error());
                }
                if (info->is_directory() && !it.listed) {
                    vector<directory_entry> entries;
                    if (auto r = sim_read_dir_into(d, it.path, entries, true); !r) {
                        return r;
                    }
                    stack.push_back(Item{it.path, true});
                    for (auto& e : entries) {
                        stack.push_back(Item{e.path, false});
                    }
                    continue;
                }
                if (auto r = sim_remove(d, it.path); !r && !r.error().is_not_found()) {
                    return r;
                }
            }
            return {};
        }

        // copy_dir: directories made, files copied, links made again (or
        // followed), on an explicit stack
        expected<void, error> sim_copy_dir(SimDisk& d, const string& from, const string& to, bool overwrite, bool follow) {
            auto top = sim_stat(d, from, follow);
            if (!top) {
                return unexpected<error>(top.error());
            }
            if (!top->is_directory()) {
                return fail_with(ENOTDIR, "copy_dir", from);
            }
            vector<pair<string, string>> stack;   // managed: strings (tracked words)
            stack.emplace_back(from, to);
            while (!stack.empty()) {
                auto [src, dst] = std::move(stack.back());
                stack.pop_back();
                auto info = sim_stat(d, src, follow);
                if (!info) {
                    return unexpected<error>(info.error());
                }
                auto there = sim_stat(d, dst, false);
                if (info->is_directory()) {
                    if (!there) {
                        if (auto r = sim_mkdir(d, dst, info->mode); !r) {
                            return r;
                        }
                    } else if (!there->is_directory() || !overwrite) {
                        return fail_with(EEXIST, "copy_dir", dst);
                    }
                    vector<directory_entry> entries;
                    if (auto r = sim_read_dir_into(d, src, entries, false); !r) {
                        return r;
                    }
                    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
                        stack.emplace_back(io::path::join(src, it->name), io::path::join(dst, it->name));
                    }
                    continue;
                }
                if (there) {
                    if (!overwrite || there->is_directory()) {
                        return fail_with(EEXIST, "copy_dir", dst);
                    }
                    if (auto r = sim_remove(d, dst); !r) {
                        return r;
                    }
                }
                if (info->is_symlink()) {
                    auto target = sim_read_link(d, src);
                    if (!target) {
                        return unexpected<error>(target.error());
                    }
                    if (auto r = sim_symlink(d, *target, dst); !r) {
                        return r;
                    }
                } else if (auto r = sim_copy_file(d, src, dst); !r) {
                    return r;
                }
            }
            return {};
        }
    }

    // --- simulated_disk ---------------------------------------------------------

    simulated_disk::simulated_disk()
    : simulated_disk(options()) {
    }

    simulated_disk::simulated_disk(const options& o)
    : _disk(make_tracked<detail::SimDisk>()) {
        _disk->o = o;
        if (_disk->o.sector == 0) {
            _disk->o.sector = 1;
        }
        const int64_t now = detail::now_ns();
        detail::make_root(_disk->live, now);
        detail::make_root(_disk->durable, now);
        uint64_t tmp;
        (void)detail::setup_dirs(*_disk, "/tmp", tmp);
        if (detail::disks_alive.fetch_add(1, std::memory_order_acq_rel) == 0) {
            detail::sim_disks_present.store(true, std::memory_order_release);
        }
    }

    simulated_disk::~simulated_disk() {
        uninstall();
        if (detail::disks_alive.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            detail::sim_disks_present.store(false, std::memory_order_release);
        }
    }

    void simulated_disk::install() noexcept {
        std::lock_guard lock(detail::install_lock());
        assert((!detail::installed_root() || detail::installed_root().get() == _disk.get()) && "one simulated disk installed at a time");
        detail::installed_root() = _disk;
        detail::disk_installed.store(_disk.get(), std::memory_order_release);
    }

    void simulated_disk::uninstall() noexcept {
        std::lock_guard lock(detail::install_lock());
        if (detail::installed_root().get() != _disk.get()) {
            return;
        }
        detail::disk_installed.store(nullptr, std::memory_order_release);
        detail::installed_root() = nullptr;
    }

    bool simulated_disk::installed() const noexcept {
        std::lock_guard lock(detail::install_lock());
        return detail::installed_root().get() == _disk.get();
    }

    expected<void, error> simulated_disk::add_file(string_view path, span<const byte> data, permissions p) {
        std::lock_guard lock(_disk->m);
        if (int e = detail::setup_file(*_disk, path, reinterpret_cast<const std::byte*>(data.data()), data.size(), static_cast<unsigned>(p) & 07777)) {
            return detail::fail_with(e, "add_file", string(path));
        }
        return {};
    }

    expected<void, error> simulated_disk::add_file(string_view path, string_view text, permissions p) {
        return add_file(path, span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()), p);
    }

    // A real tree read with the system's calls (never io's, which may route
    // to this very disk), level by level on an explicit stack
    expected<void, error> simulated_disk::import(string_view real_dir, string_view at) {
        if (io::detail::nul_inside(real_dir)) [[unlikely]] {   // opendir would read the directory cut at the NUL (DESIGN 997, 1512)
            return io::detail::nul_refused("import", real_dir);
        }
        struct Level {
            std::string real;
            std::string sim;
        };
        std::vector<Level> stack;
        stack.push_back(Level{std::string(real_dir), std::string(at)});
        {
            std::lock_guard lock(_disk->m);
            uint64_t dir;
            if (int e = detail::setup_dirs(*_disk, at, dir)) {
                return detail::fail_with(e, "import", string(at));
            }
        }
        while (!stack.empty()) {
            Level level = std::move(stack.back());
            stack.pop_back();
            DIR* dir = ::opendir(level.real.c_str());
            if (!dir) {
                return unexpected<error>(last_error("import", string(level.real)));
            }
            std::vector<std::string> names;
            while (auto* ent = ::readdir(dir)) {
                std::string name = ent->d_name;
                if (name != "." && name != "..") {
                    names.push_back(std::move(name));
                }
            }
            ::closedir(dir);
            std::sort(names.begin(), names.end());
            for (auto& name : names) {
                const std::string real = level.real + "/" + name;
                const std::string sim = (level.sim == "/" ? std::string() : level.sim) + "/" + name;
                struct ::stat st;
                if (::lstat(real.c_str(), &st) != 0) {
                    return unexpected<error>(last_error("import", string(real)));
                }
                std::lock_guard lock(_disk->m);
                if (S_ISDIR(st.st_mode)) {
                    uint64_t made;
                    if (int e = detail::setup_dirs(*_disk, sim, made)) {
                        return detail::fail_with(e, "import", string(sim));
                    }
                    stack.push_back(Level{real, sim});
                } else if (S_ISLNK(st.st_mode)) {
                    char target[4096];
                    const ssize_t n = ::readlink(real.c_str(), target, sizeof target);
                    if (n < 0) {
                        return unexpected<error>(last_error("import", string(real)));
                    }
                    if (int e = detail::setup_file(*_disk, sim, nullptr, 0, 0777, file_type::symlink, std::string(target, size_t(n)))) {
                        return detail::fail_with(e, "import", string(sim));
                    }
                } else if (S_ISREG(st.st_mode)) {
                    const int fd = ::open(real.c_str(), O_RDONLY | O_CLOEXEC);
                    if (fd < 0) {
                        return unexpected<error>(last_error("import", string(real)));
                    }
                    std::vector<std::byte> data(size_t(st.st_size));
                    size_t got = 0;
                    while (got < data.size()) {
                        const ssize_t n = ::read(fd, data.data() + got, sgcl::detail::os::io_count(data.size() - got));   // the loop goes on from a short count
                        if (n < 0 && errno == EINTR) {
                            continue;
                        }
                        if (n <= 0) {
                            break;
                        }
                        got += size_t(n);
                    }
                    ::close(fd);
                    if (int e = detail::setup_file(*_disk, sim, data.data(), got, unsigned(st.st_mode & 07777))) {
                        return detail::fail_with(e, "import", string(sim));
                    }
                }
            }
        }
        return {};
    }

    expected<vector<byte>, error> simulated_disk::durable(string_view path) const {
        std::lock_guard lock(_disk->m);
        detail::Where w;
        if (int e = detail::resolve(_disk->durable, path, true, w)) {
            return detail::fail_with(e, "durable", string(path));
        }
        detail::SimInode* n = w.ino ? _disk->durable.find(w.ino) : nullptr;
        if (!n) {
            return detail::fail_with(ENOENT, "durable", string(path));
        }
        if (n->type != file_type::regular) {
            return detail::fail_with(EISDIR, "durable", string(path));
        }
        vector<byte> out;
        out.resize(n->data.size());
        if (!n->data.empty()) {
            sgcl::detail::copy_bytes(out.data(), n->data.data(), n->data.size());
        }
        return out;
    }

    void simulated_disk::crash(crash_kind k) {
        std::lock_guard lock(_disk->m);
        detail::SimDisk& d = *_disk;
        ++d.stats.crashes;
        ++d.generation;   // the files opened before: EIO from now on
        d.locks.clear();
        d.open_count.clear();
        if (k == crash_kind::power) {
            detail::lose_power(d);
        } else {
            // the processes' files closed: the files unlinked while open go
            std::vector<uint64_t> gone;
            for (auto& [ino, n] : d.live.inodes) {
                if (ino != 1 && n.nlink == 0) {
                    gone.push_back(ino);
                }
            }
            for (auto ino : gone) {
                detail::erase_inode(d.live, ino);
                detail::drop_closed_orphan(d, ino);
            }
            detail::relieve(d);
        }
#if SGCL_SIMULATION
        if (sim::detail::running()) {
            sim::detail::trace_device("disk", k == crash_kind::power ? "\"op\":\"crash\",\"kind\":\"power\"" : "\"op\":\"crash\",\"kind\":\"process\"");
        }
#endif
    }

    auto simulated_disk::get_statistics() const noexcept -> statistics {
        std::lock_guard lock(_disk->m);
        statistics s = _disk->stats;
        s.files = 0;
        s.bytes = 0;
        for (auto& [ino, n] : _disk->live.inodes) {
            if (n.type == file_type::regular && n.nlink > 0) {
                ++s.files;
                s.bytes += n.data.size();
            }
        }
        return s;
    }
}
