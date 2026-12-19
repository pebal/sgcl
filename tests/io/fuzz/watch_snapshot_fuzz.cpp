//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::watch's rescan on any bytes (fix-watch-load): the input read as three
// lists of entries, 4 bytes each, a path of one to three names from a small
// set ("a", "a-b", "a0", "ab"...: '-' sorts below '/', '0' above, so the order
// of paths is not the order of bytes), a type, a state:
//   - `before`, what the program was told (any entries, flags Dirty, Unknown,
//     Unlisted as the bytes say),
//   - `told`, events since (a path, its ops, a directory or not),
//   - `now`, a scan (a tree: every entry's directories there, an Unlisted
//     directory with nothing under it).
// What must hold, checked against a model kept in std::map, written from the
// rules of src/io/watch_snapshot.h and not from the code:
//   - the snapshots come back in order, whole (the builder's front coding);
//   - watch_fold, over two folds (the told list split where the input's
//     last byte says: a periodic fold, then the rescan's): the paths told
//     gone (the last event of each path) dropped with the entries under
//     them, those told there kept Dirty when the program knows them made (a
//     creation told since it was last told gone, or in the snapshot as
//     known, not Unknown, and not under a directory told gone), the others
//     told there and those left open Unknown, the rest as it was; a path
//     told there, never known made in either fold and there now, reported
//     created;
//   - watch_changes: each path once, in order; the program's belief (the
//     folded `before`, then each change applied: removed alone drops a path,
//     anything else makes it there) equals `now` everywhere outside the
//     Unlisted directories of `now`; an entry the same in both (type, times,
//     size, no flag) never reported;
//   - the changes handed out a piece at a time (WatchDiff, a piece's bytes
//     from the input) are watch_changes' records, in order, each piece
//     ending at the first record that reaches its bytes;
//   - the budget: a snapshot of exactly its bytes is kept, one byte less
//     refused (checked where a buffer grows and exactly at finish()).
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/watch_snapshot_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/io/watch_snapshot.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
    namespace io = sgcl::io;
    namespace d = sgcl::io::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr uint8_t Dir = uint8_t(io::file_type::directory);
    constexpr uint8_t File = uint8_t(io::file_type::regular);
    constexpr uint8_t C = uint8_t(io::watch_op::created);
    constexpr uint8_t M = uint8_t(io::watch_op::modified);
    constexpr uint8_t R = uint8_t(io::watch_op::removed);
    constexpr uint8_t N = uint8_t(io::watch_op::renamed);
    constexpr uint8_t A = uint8_t(io::watch_op::attribute);

    struct Model {
        uint8_t type = File;
        uint8_t flags = 0;
        int64_t mtime = 0;
        int64_t ctime = 0;
        uint64_t size = 0;
    };

    using Set = std::map<std::string, Model>;

    std::string path_of(uint8_t a, uint8_t b) {
        static const char* const names[8] = {"a", "b", "a-b", "a0", "ab", "z", "a.b", "\xc3\xa9"};
        const int depth = 1 + a % 3;
        const unsigned bits = (unsigned(a) >> 2) | (unsigned(b) << 6);
        std::string p;
        for (int k = 0; k < depth; ++k) {
            if (k) {
                p += '/';
            }
            p += names[(bits >> (3 * k)) & 7];
        }
        return p;
    }

    bool under(const std::string& p, const std::string& dir) {
        return p.size() > dir.size() && p[dir.size()] == '/' && p.compare(0, dir.size(), dir) == 0;
    }

    // the entries of a set in the order of paths
    std::vector<const std::pair<const std::string, Model>*> ordered(const Set& s) {
        std::vector<const std::pair<const std::string, Model>*> order;
        for (auto& e : s) {
            order.push_back(&e);
        }
        std::sort(order.begin(), order.end(), [](auto* x, auto* y) { return d::watch_compare(x->first, y->first) < 0; });
        return order;
    }

    // the set built within `budget`: valid or not, as finish() says
    d::WatchSnapshot build_within(const Set& s, size_t budget) {
        d::WatchBuilder b(budget);
        for (auto* e : ordered(s)) {
            (void)b.add(e->first, e->second.type, e->second.flags, e->second.mtime, e->second.ctime, e->second.size);
        }
        return b.finish();
    }

    d::WatchSnapshot build(const Set& s) {
        const auto order = ordered(s);
        d::WatchBuilder b;
        for (auto* e : order) {
            check(b.add(e->first, e->second.type, e->second.flags, e->second.mtime, e->second.ctime, e->second.size));
        }
        d::WatchSnapshot snap = b.finish();
        check(snap.valid && snap.nodes.size() == s.size());
        // back whole and in order
        size_t i = 0;
        std::string prev;
        for (d::WatchCursor c(snap); !c.done(); c.next(), ++i) {
            check(std::string(c.path()) == order[i]->first);
            check(i == 0 || d::watch_compare(prev, c.path()) < 0);
            prev = c.path();
        }
        return snap;
    }

    Set set_of(const d::WatchSnapshot& snap) {
        Set s;
        for (d::WatchCursor c(snap); !c.done(); c.next()) {
            const d::WatchNode& n = c.node();
            check(s.emplace(std::string(c.path()), Model{n.type, n.flags, n.mtime, n.ctime, n.size}).second);
        }
        return s;
    }

    // what the program believes after an event's ops: 1 there, 0 gone, -1 open
    int belief(uint8_t ops) {
        if ((ops & N) || ((ops & C) && (ops & R))) {
            return -1;
        }
        return (ops & R) ? 0 : 1;
    }

    // watch_fold's model: `s` folded with `told`, written from the rules of
    // src/io/watch_snapshot.h: the last event of each path, and whether the
    // program was told it made since it was last told gone (removed,
    // renamed, created and removed in one) or told gone with nothing after;
    // the paths told gone dropped with the entries under them; those told
    // there Dirty when the program knows them made (a creation told since
    // it was last told gone, or in `s` as known — not Unknown — and not
    // under a directory told gone), the others told there and those left
    // open Unknown; the rest of `s` as it was. Returns the paths told there
    // and never known made (the rescan says created)
    std::set<std::string> fold_model(Set& s, const std::vector<d::WatchTold>& told) {
        std::map<std::string, std::pair<uint8_t, bool>> last;   // ops, a directory
        std::map<std::string, std::pair<bool, bool>> made_lost;
        for (auto& t : told) {
            last[t.path] = {t.ops, t.dir};
            auto& [made, lost] = made_lost[t.path];
            if (t.ops & (R | N)) {
                made = false;
                lost = true;
            } else if (t.ops & C) {
                made = true;
                lost = false;
            }
        }
        auto known_made = [&](const std::string& t) {
            auto [made, lost] = made_lost[t];
            if (made) {
                return true;
            }
            auto it = s.find(t);
            if (lost || it == s.end() || (it->second.flags & d::WatchNode::Unknown)) {
                return false;
            }
            for (auto& [g, w] : last) {
                if (belief(w.first) == 0 && under(t, g)) {
                    return false;
                }
            }
            return true;
        };
        std::map<std::string, bool> known;
        for (auto& [t, w] : last) {
            known[t] = known_made(t);   // against `s` as it was before this fold
        }
        Set out;
        for (auto& [q, m] : s) {
            bool dropped = last.count(q) != 0;
            for (auto& [t, w] : last) {
                dropped = dropped || (belief(w.first) == 0 && under(q, t));
            }
            if (!dropped) {
                out[q] = m;
            }
        }
        std::set<std::string> open;
        for (auto& [t, w] : last) {
            const int b = belief(w.first);
            if (b != 0) {
                out[t] = Model{w.second ? Dir : File, uint8_t(b == 1 && known[t] ? d::WatchNode::Dirty : d::WatchNode::Unknown), 0, 0, 0};
                if (b == 1 && !known[t]) {
                    open.insert(t);
                }
            }
        }
        s = std::move(out);
        return open;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3)
        return 0;
    }
    Set before;
    Set now;
    std::vector<d::WatchTold> told;
    std::vector<std::string> unlisted_now;
    for (size_t at = 0; at + 4 <= size; at += 4) {
        const uint8_t kind = data[at];
        const std::string p = path_of(data[at + 1], data[at + 2]);
        const uint8_t v = data[at + 3];
        const bool dir = kind & 4;
        switch (kind % 3) {
            case 0: {
                uint8_t flags = (v & 0x30) == 0x10 ? d::WatchNode::Dirty : (v & 0x30) == 0x20 ? d::WatchNode::Unknown : 0;
                if (dir && (v & 0x40)) {
                    flags |= d::WatchNode::Unlisted;
                }
                before.emplace(p, Model{dir ? Dir : File, flags, int64_t(v & 3), int64_t((v >> 2) & 3), dir ? 0u : uint64_t(v >> 7)});
                break;
            }
            case 1: {
                // a tree: the directories on the way there (a file in the way: not made)
                bool ok = true;
                for (size_t slash = p.find('/'); slash != std::string::npos && ok; slash = p.find('/', slash + 1)) {
                    auto it = now.find(p.substr(0, slash));
                    ok = it == now.end() || (it->second.type == Dir && !(it->second.flags & d::WatchNode::Unlisted));
                }
                auto self = now.find(p);
                if (!ok || (self != now.end() && self->second.type != (dir ? Dir : File))) {
                    break;
                }
                for (size_t slash = p.find('/'); slash != std::string::npos; slash = p.find('/', slash + 1)) {
                    now.emplace(p.substr(0, slash), Model{Dir, 0, 0, 0, 0});
                }
                const bool unread = dir && (v & 0x40);
                // the entries under p lie together, from the first at or after "p/"
                auto below = now.lower_bound(p + '/');
                const bool has_below = below != now.end() && under(below->first, p);
                now[p] = Model{dir ? Dir : File, uint8_t(unread && !has_below ? d::WatchNode::Unlisted : 0), int64_t(v & 3), int64_t((v >> 2) & 3),
                               dir ? 0u : uint64_t(v >> 7)};
                break;
            }
            default:
                told.push_back(d::WatchTold{p, uint8_t(v & (C | M | R | N | A)), dir});
                break;
        }
    }
    for (auto& [q, m] : now) {
        if (m.flags & d::WatchNode::Unlisted) {
            unlisted_now.push_back(q);
        }
    }
    d::WatchSnapshot base = build(before);
    d::WatchSnapshot scan = build(now);
    // the budget, exactly: the bytes the entries hold (nodes and paths)
    {
        const size_t held = scan.nodes.size() * sizeof(d::WatchNode) + scan.text.size();
        check(build_within(now, held).valid);
        if (held > 0) {
            check(!build_within(now, held - 1).valid);
        }
    }

    // the fold, against the model, over two folds (a periodic fold, then the
    // rescan's): the told list split where the input's last byte says, the
    // state "never told made" kept across the folds in the snapshot (a node
    // Unknown), as the code keeps it
    const size_t split = size ? size_t(data[size - 1]) % (told.size() + 1) : 0;
    std::vector<d::WatchTold> told1(told.begin(), told.begin() + std::ptrdiff_t(split));
    std::vector<d::WatchTold> told2(told.begin() + std::ptrdiff_t(split), told.end());
    Set want = before;
    std::set<std::string> told_any;
    for (auto& t : told) {
        told_any.insert(t.path);
    }
    std::set<std::string> open1 = fold_model(want, told1);
    for (auto& t : told2) {
        open1.erase(t.path);   // told again: the second fold decides
    }
    std::set<std::string> told_open = fold_model(want, told2);
    for (auto& q : open1) {
        if (want.count(q)) {   // not dropped under a directory the second fold told gone
            told_open.insert(q);
        }
    }
    check(d::watch_fold(base, told1));
    check(d::watch_fold(base, told2));
    const Set folded = set_of(base);
    check(folded.size() == want.size());
    for (auto& [q, m] : want) {
        auto it = folded.find(q);
        check(it != folded.end());
        if (told_any.count(q)) {
            check((it->second.flags & (d::WatchNode::Dirty | d::WatchNode::Unknown)) == m.flags);
            check(it->second.type == m.type || (m.type == File && it->second.type != Dir));
        } else {
            check(it->second.flags == m.flags && it->second.type == m.type && it->second.mtime == m.mtime);
        }
    }

    // the changes: each path once, in order; the belief made equal to `now`
    std::vector<sgcl::io::detail::WatchRecord> changes = d::watch_changes(base, scan);
    // a piece at a time: the same records; a piece ends at the first record
    // that reaches its bytes
    {
        const size_t bytes = size ? 1 + data[0] % 160 : 1;
        d::WatchDiff diff(base, scan);
        std::vector<sgcl::io::detail::WatchRecord> all;
        while (!diff.done()) {
            std::vector<sgcl::io::detail::WatchRecord> piece;
            diff.next(piece, bytes);
            size_t used = 0;
            for (size_t i = 0; i < piece.size(); ++i) {
                check(used < bytes);   // a record only while the piece is short of its bytes
                used += sizeof(sgcl::io::detail::WatchRecord) + piece[i].path.capacity();
                all.push_back(std::move(piece[i]));
            }
        }
        check(all.size() == changes.size());
        for (size_t i = 0; i < all.size(); ++i) {
            check(all[i].path == changes[i].path && all[i].ops == changes[i].ops && all[i].dir == changes[i].dir);
        }
        check(set_of(diff.take_now()).size() == now.size());
    }
    Set believed = folded;
    std::map<std::string, uint8_t> reported;
    for (size_t i = 0; i < changes.size(); ++i) {
        const auto& r = changes[i];
        check(r.ops != 0);
        check(i == 0 || d::watch_compare(changes[i - 1].path, r.path) < 0);
        check(reported.emplace(r.path, r.ops).second);
        if (r.ops == R) {
            check(believed.erase(r.path) == 1);
        } else {
            check(now.count(r.path) == 1);
            believed[r.path] = now[r.path];
        }
    }
    auto outside = [&](const std::string& q) {
        for (auto& u : unlisted_now) {
            if (under(q, u)) {
                return false;
            }
        }
        return true;
    };
    for (auto& [q, m] : now) {
        check(believed.count(q) == 1);
    }
    // a path there now that the program was told there only by a change,
    // never made (fix-io-load-failures: its creation's event lost), is
    // reported created
    for (auto& t : told_open) {
        if (now.count(t) && outside(t)) {
            check(reported.count(t) == 1 && (reported[t] & C));
        }
    }
    for (auto& [q, m] : believed) {
        check(now.count(q) == 1 || !outside(q));
    }
    for (auto& [q, m] : folded) {
        auto it = now.find(q);
        if (it != now.end() && m.flags == 0 && m.type == it->second.type && m.mtime == it->second.mtime && m.ctime == it->second.ctime
            && m.size == it->second.size) {
            check(reported.count(q) == 0);
        }
    }
    return 0;
}
