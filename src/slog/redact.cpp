//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's redaction by key and the attribute hook (DESIGN 625): the keys
// compiled, the hook called with an attribute and its groups, the records a
// handler of the program gets with both applied (a copy made only when
// something in the record is redacted or touched by the hook, or the look
// stopped short of a described type where the logging thread's stack ran low).
#include <sgcl/core/aliases.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/slog/logger.h>
#include <sgcl/slog/record.h>
#include <src/core/detail/stack_guard.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog {
    namespace {
        // The OWASP Logging Cheat Sheet's data never to log, as attribute keys
        constexpr std::string_view DefaultKeys[] = {"password", "passwd", "secret", "token", "api_key", "apikey", "authorization", "cookie",
                                                    "set-cookie", "private_key", "client_secret", "access_token", "refresh_token"};
    }

    vector<string> default_redact() {
        vector<string> out;
        out.reserve(std::size(DefaultKeys));
        for (std::string_view k : DefaultKeys) {
            out.push_back(string(k));
        }
        return out;
    }

    bool detail::is_default_redact(const vector<string>& keys) noexcept {
        if (keys.size() != std::size(DefaultKeys)) {
            return false;
        }
        for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i].as_string_view() != DefaultKeys[i]) {
                return false;
            }
        }
        return true;
    }

    namespace {
        // An attribute made by the program (slog::attr(key, value)) and its
        // copy in one managed object: First holds a key and a short text
        // (a hook's replacement, "status" and a number, takes 6 bytes;
        // "user" and "[hidden]" 12), a longer one goes on into a block
        // sized to it
        struct Owned {
            static constexpr size_t First = 32;

            detail::Arena arena;
            detail::Attr a;
            alignas(16) char first[First];

            Owned() noexcept {
                arena.start(first, First);
            }
        };
    }

    void attr::_own(const detail::Attr& made, std::string_view key, const detail::Redact* redact) {
        tracked_ptr<Owned> o = make_tracked<Owned>();
        detail::Lines w;
        w.redact = redact;   // made of a record's values: with its logger's list (DESIGN 1005)
        detail::copy_attr(o->arena, w, made, o->a, detail::Tail{}, 0);
        if (!key.empty()) {
            o->a.key = o->arena.copy(key.data(), key.size());
            o->a.key_n = key.size();
        }
        _a = &o->a;
        _owner = static_pointer_cast<const void>(o);
    }

    // A copy of an attribute that owns its key and value (a hook's replace(a))
    slog::attr detail::Access::own(const Attr& a, const Redact* redact) {
        slog::attr r;
        r._own(a, std::string_view(), redact);
        return r;
    }
}

namespace sgcl::inline v1::slog::detail {
    namespace {
        char lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        using Hook = function<decision<slog::attr>(const slog::attr_path&, const slog::attr&)>;
    }

    bool Redact::matches(const char* k, size_t n) const noexcept {
        auto it = std::lower_bound(keys.begin(), keys.end(), n, [](const std::string& key, size_t len) { return key.size() < len; });
        for (; it != keys.end() && it->size() == n; ++it) {
            size_t i = 0;
            while (i < n && lower(k[i]) == (*it)[i]) {
                ++i;
            }
            if (i == n) {
                return true;
            }
        }
        return false;
    }

    tracked_ptr<Redact> compile_redact(const vector<string>& keys) noexcept {
        if (keys.empty()) {
            return nullptr;
        }
        tracked_ptr<Redact> r = make_tracked<Redact>();
        for (const string& k : keys) {
            if (k.empty()) {
                continue;
            }
            std::string lowered(k.as_string_view());
            for (char& c : lowered) {
                c = lower(c);
            }
            r->filter[lowered.size() & 63] |= uint64_t(1) << Redact::bit(lowered.data(), lowered.size());
            r->longest = std::max(r->longest, lowered.size());
            r->keys.push_back(std::move(lowered));
        }
        if (r->keys.empty()) {
            return nullptr;
        }
        std::stable_sort(r->keys.begin(), r->keys.end(), [](const std::string& a, const std::string& b) { return a.size() < b.size(); });
        return r;
    }

    namespace {
        // made once, a root of the library (as the default logger's word),
        // never freed: a record may come from a static's destructor
        root_ptr<Redact>& default_root() noexcept {
            static root_ptr<Redact>* made = new root_ptr<Redact>(compile_redact(slog::default_redact()));
            return *made;
        }
    }

    tracked_ptr<Redact> default_redact_state() noexcept {
        return default_root().ptr();
    }

    const Redact* default_redact_address() noexcept {
        static const Redact* address = default_root().ptr().get();
        return address;
    }

    namespace {
        // call_hook with what it reads of a writer's Lines: a record's scan
        // for a handler keeps no Lines (three Bufs it never writes, made and
        // freed per record)
        HookOutcome hook_outcome(const Redact* redact, const void* fn, const std::vector<GroupName>* groups, const Attr& a) {
            HookOutcome o;
            const Hook& hook = *static_cast<const Hook*>(fn);
            const slog::attr_path path = groups ? Access::path(groups->data(), groups->size()) : Access::path(nullptr, 0);
            try {
                decision<slog::attr> d = hook(path, Access::view(&a, nullptr, redact));   // its value read with the look (DESIGN 1005)
                switch (d.verdict) {
                    case verdict::allow:
                        o.k = HookOutcome::kind::allow;
                        break;
                    case verdict::deny:
                        o.k = HookOutcome::kind::deny;
                        break;
                    case verdict::replace:
                        o.k = HookOutcome::kind::replace;
                        o.keep = Access::owner(d.value);
                        o.replacement = Access::of(d.value);
                        if (!o.keep) {
                            // the hook's own view given back (replace(a)): a
                            // copy of its own now, while the attribute lives (a
                            // described type's field lives only for the walk;
                            // the copy a handler gets reads it later), with the
                            // list as an attribute made of a.value()
                            slog::attr own = Access::own(*o.replacement, redact);
                            o.keep = Access::owner(own);
                            o.replacement = Access::of(own);
                        }
                        break;
                }
            } catch (const std::exception& e) {
                o.k = HookOutcome::kind::threw;
                o.error = e.what();
            } catch (...) {
                o.k = HookOutcome::kind::threw;
                o.error = "an exception";
            }
            return o;
        }
    }

    HookOutcome call_hook(const Lines& w, const Attr& a) {
        return hook_outcome(w.redact, w.hook, w.groups, a);
    }

    namespace {
        // The hook's answer for the leaf-th leaf of a record's scan
        struct LeafOutcome {
            size_t leaf = 0;
            HookOutcome o;
        };

        // The hook's answers other than allow, by leaf in the scan's order:
        // the first Inline in handle_applied's frame (their `keep` words are
        // roots there, as any word of a thread's stack is), the rest in an
        // sgcl::vector, managed memory (a std::vector's elements the
        // collector never sees). A hook that replaces or denies one or two
        // attributes of a record allocates nothing here (the vector's
        // buffer was about a quarter of what a replacing hook cost a record)
        // The inline ones are constructed as they come (a hook that allows
        // every attribute constructs none: two made ahead measured +4 % on
        // handler_info5_hook)
        struct Outcomes {
            static constexpr size_t Inline = 2;

            Outcomes() noexcept = default;
            Outcomes(const Outcomes&) = delete;
            Outcomes& operator=(const Outcomes&) = delete;

            ~Outcomes() {
                for (size_t i = 0; i < n && i < Inline; ++i) {
                    std::launder(at(i))->~LeafOutcome();
                }
            }

            void push(LeafOutcome&& o) {
                if (n < Inline) {
                    new (at(n)) LeafOutcome(std::move(o));
                } else {
                    more.push_back(std::move(o));
                }
                ++n;
            }

            size_t size() const noexcept {
                return n;
            }

            const LeafOutcome& operator[](size_t i) const noexcept {
                return i < Inline ? *std::launder(at(i)) : more[i - Inline];
            }

        private:
            LeafOutcome* at(size_t i) noexcept {
                return reinterpret_cast<LeafOutcome*>(first + i * sizeof(LeafOutcome));
            }

            const LeafOutcome* at(size_t i) const noexcept {
                return reinterpret_cast<const LeafOutcome*>(first + i * sizeof(LeafOutcome));
            }

            alignas(LeafOutcome) unsigned char first[Inline * sizeof(LeafOutcome)];
            size_t n = 0;
            vector<LeafOutcome> more;
        };

        // A named group on the way to a leaf of a scan, and a leaf: by the
        // group it is in (a node's index + 1, 0 the top) and its key, both
        // pointing into the record scanned, which lives for the handler's call
        struct PathNode {
            size_t up;
            size_t key_n;
            const char* key;
        };
        struct LeafId {
            size_t path;
            size_t key_n;
            const char* key;
        };

        // The walk of a record's attributes the copy of clone() makes, in
        // its order (copy_children's: a Splice the call's, a described type
        // past the limit left out, a value on the way a leaf): what a
        // handler of the program gets, with redaction and the hook
        struct RuleScan {
            const Redact* redact = nullptr;
            const void* hook = nullptr;          // the logger's replace_attr, or null
            std::vector<GroupName> groups;       // the hook's path
            // the hook's answers other than allow (a record the hook allows
            // whole keeps none), where the collector sees them, so that
            // `keep` holds a replacement until RuleApply copies it (a
            // collection may run in a later leaf's hook or in the copy).
            // Made by handle_applied only when a hook is set: a record
            // without one constructs nothing for them
            Outcomes* outcomes = nullptr;
            size_t leaves = 0;
            bool touched = false;
            // Every leaf given to the hook, in the scan's order, by its group
            // path and key, so that the copy's leaves find the hook's answers
            // by what they are and never by their position: the copy runs the
            // program's code again (a getter, an emptiness test) and may give
            // another set of leaves (the review of package 1522, R10). Kept
            // only with a hook: the first ones on this frame, past them plain
            // memory of this call (a record whose groups were met past the
            // inline room allocates: the re-review of package 1522, N3c)
            sgcl::detail::SmallVector<PathNode, 8> nodes;   // the named groups met, each with its parent
            sgcl::detail::SmallVector<LeafId, 16> ids;      // the leaves, by index
            size_t node = 0;                                // the group the walk is in: a node's index + 1, 0 the top

            void leaf(const Attr& a) {
                const bool hit = redact && redact->hit(a.key, a.key_n);
                if (hit) {
                    touched = true;
                }
                if (hook) {
                    hooked(a, hit);
                }
            }

            // The hook's call for a leaf, out of line: a scan without a hook
            // keeps leaf() as small as it was (no outcome on its frame)
            SGCL_NOINLINE void hooked(const Attr& a, bool hit) {
                ids.push_back(LeafId{node, a.key_n, a.key});
                // after redaction: the hook never sees the value of a key on the list
                HookOutcome o = hook_outcome(redact, hook, &groups, hit ? redacted_group(a) : a);
                if (o.k != HookOutcome::kind::allow) {
                    touched = true;
                    outcomes->push(LeafOutcome{leaves, std::move(o)});
                }
                ++leaves;
            }

            // depth and path as copy_children has them for a's children
            void walk(const Attr& a, const Tail& t, int depth, const RecordPath* path) {
                if (is_empty_attr(a)) {
                    return;
                }
                if (on_path(a.value, path) || !is_groupish(a.value) || (a.key_n && redact && redact->hit(a.key, a.key_n))) {
                    leaf(a);   // a group under a key on the list: one attribute, [REDACTED]
                    return;
                }
                const int d = child_depth(a.value, depth);
                // as copy_children cuts (DESIGN 1622). A cut by the count is
                // every walk's, at the same level wherever it runs; a cut by
                // the stack is this thread's alone: a read of the record on
                // another stack (the handler's, a thread it starts) would go
                // on below it. So a described type left out by the stack
                // alone marks the record touched: the handler gets the copy,
                // whose every leaf the rules judge (RuleApply: redacted by
                // key, a leaf the scan never gave the hook given now), and
                // nothing the scan did not look at reaches it uncopied
                const bool deep = d > MaxDepth;
                const bool low = !deep && sgcl::detail::stack_low();
                const bool cut = deep || low;
                RecordPath here;
                const RecordPath* below = path_below(a.value, path, here);
                const bool named = a.key_n != 0 && hook;
                const size_t was = node;
                if (named) {
                    groups.push_back(GroupName{a.key, a.key_n});
                    nodes.push_back(PathNode{was, a.key_n, a.key});
                    node = nodes.size();
                }
                for_each_child(a.value, t, below, [&](const Attr& c) {
                    if (on_path(c.value, below)) {
                        leaf(c);
                    } else if (!(cut && c.value.kind == Kind::Record)) {
                        walk(c, t, d, below);
                    } else if (low) {
                        touched = true;   // left unlooked at by the stack alone: the copy, as above
                    }
                });
                if (named) {
                    groups.pop_back();
                    node = was;
                }
            }
        };

        // The copy's attributes changed in its own memory, in the scan's
        // order: a redacted value [REDACTED], a denied attribute empty, a
        // replaced one the hook's (copied, redacted again by key); what a
        // hook threw added at the top as "!replace_attr"
        struct RuleApply {
            Arena& arena;
            Lines w;
            const Redact* redact;
            const Outcomes* outcomes;   // null without a hook
            std::vector<std::string> threw;
            // With a hook: the scan's leaves, and the copy's way to a leaf (its
            // named groups, the hook's path). A copy whose leaves are the scan's
            // in its order (nothing changed between the two walks) finds each
            // by position, the next of the scan, checked by its key and its
            // groups; at the first leaf that is not the next, the scan's leaves
            // are indexed by the hash of their path and key (sorted once) and
            // every later leaf of the copy takes the first unused one that is
            // it. The two agree leaf by leaf since the re-review of package
            // 1522 (N3a, N3b): a record whose reading runs the program's code
            // is scanned in its copy (handle_scanned_copy), and the reading of
            // any other runs none of it between the walks; the index stays the
            // answer to a copy that would not agree, at no cost to one that does
            const RuleScan* scan = nullptr;
            std::vector<GroupName> groups;
            size_t next = 0;        // the scan's leaf the copy's next one is, while they agree
            size_t answered_to = 0; // the answers passed while they agree
            bool indexed = false;   // they stopped agreeing: the index below
            struct Slot {
                uint64_t h;
                size_t leaf;
            };
            std::vector<Slot> sorted;      // the scan's leaves by the hash of their path and key, then by index
            std::vector<size_t> cursor;    // a hash's first slot: its first one not yet used
            std::vector<uint8_t> used;     // a leaf of the scan given to a leaf of the copy

            static constexpr uint64_t Top = 0x736c6f67;   // the hash of the top's path

            static uint64_t step(uint64_t up, const char* key, size_t n) noexcept {
                return sgcl::detail::KeyedHash::combine(up, sgcl::detail::KeyedHash()(std::string_view(key, n)));
            }

            // Two keys equal: a key is a few bytes, compared in place (a
            // memcmp call cost the copy a call per leaf)
            static bool same_key(const char* p, size_t n, const char* q, size_t m) noexcept {
                if (n != m) {
                    return false;
                }
                for (size_t i = 0; i < n; ++i) {
                    if (p[i] != q[i]) {
                        return false;
                    }
                }
                return true;
            }

            // Whether the scan's leaf s is a's: its key, and its groups those
            // of the copy's way to a, compared up from the leaf
            bool same(size_t s, const Attr& a) const noexcept {
                const LeafId& l = scan->ids[s];
                if (!same_key(l.key, l.key_n, a.key, a.key_n)) {
                    return false;
                }
                size_t node = l.path;
                for (size_t g = groups.size(); g-- > 0;) {
                    if (!node) {
                        return false;
                    }
                    const PathNode& n = scan->nodes[node - 1];
                    if (!same_key(n.key, n.key_n, groups[g].p, groups[g].n)) {
                        return false;
                    }
                    node = n.up;
                }
                return node == 0;
            }

            // Whether the scan's leaf s went to a leaf of the copy
            bool consumed(size_t s) const noexcept {
                return indexed ? used[s] != 0 : s < next;
            }

            // The scan's leaf that is a; npos: one the scan never gave the hook
            size_t match(const Attr& a) {
                if (!indexed) [[likely]] {
                    if (next < scan->ids.size() && same(next, a)) [[likely]] {
                        return next++;
                    }
                    index();
                }
                return match_indexed(a);
            }

            // The scan's leaves indexed: their hashes from the nodes, made in
            // the order the scan met them (a parent before its children); the
            // leaves already given by position marked used
            SGCL_NOINLINE void index() {
                indexed = true;
                std::vector<uint64_t> node_hash(scan->nodes.size());
                for (size_t i = 0; i < scan->nodes.size(); ++i) {
                    const PathNode& n = scan->nodes[i];
                    node_hash[i] = step(n.up ? node_hash[n.up - 1] : Top, n.key, n.key_n);
                }
                sorted.resize(scan->ids.size());
                for (size_t i = 0; i < scan->ids.size(); ++i) {
                    const LeafId& l = scan->ids[i];
                    sorted[i] = Slot{step(l.path ? node_hash[l.path - 1] : Top, l.key, l.key_n), i};
                }
                std::sort(sorted.begin(), sorted.end(), [](const Slot& a, const Slot& b) {
                    return a.h != b.h ? a.h < b.h : a.leaf < b.leaf;
                });
                cursor.resize(sorted.size());
                for (size_t i = 0; i < sorted.size(); ++i) {
                    cursor[i] = i;
                }
                used.assign(scan->ids.size(), 0);
                for (size_t i = 0; i < next; ++i) {
                    used[i] = 1;
                }
            }

            // The first leaf of the scan not yet used that is a, by the index
            SGCL_NOINLINE size_t match_indexed(const Attr& a) {
                uint64_t h = Top;
                for (const GroupName& g : groups) {
                    h = step(h, g.p, g.n);
                }
                h = step(h, a.key, a.key_n);
                const auto first = std::lower_bound(sorted.begin(), sorted.end(), h, [](const Slot& x, uint64_t v) {
                    return x.h < v;
                });
                if (first == sorted.end() || first->h != h) {
                    return size_t(-1);
                }
                const size_t at = size_t(first - sorted.begin());
                size_t i = cursor[at];
                while (i < sorted.size() && sorted[i].h == h && used[sorted[i].leaf]) {
                    ++i;
                }
                cursor[at] = i;   // the used ones at the range's head passed once
                for (; i < sorted.size() && sorted[i].h == h; ++i) {
                    if (!used[sorted[i].leaf] && same(sorted[i].leaf, a)) {
                        used[sorted[i].leaf] = 1;
                        return sorted[i].leaf;
                    }
                }
                return size_t(-1);
            }

            // The hook's answer of the scan for its leaf s; null: it allowed.
            // While the copy agrees with the scan the leaves come in the
            // scan's order, and so do the answers: the next one is looked at
            const HookOutcome* answer_of(size_t s) noexcept {
                if (!indexed) [[likely]] {
                    while (answered_to < outcomes->size() && (*outcomes)[answered_to].leaf < s) {
                        ++answered_to;
                    }
                    if (answered_to < outcomes->size() && (*outcomes)[answered_to].leaf == s) {
                        return &(*outcomes)[answered_to].o;
                    }
                    return nullptr;
                }
                size_t lo = 0;
                size_t hi = outcomes->size();
                while (lo < hi) {
                    const size_t mid = lo + (hi - lo) / 2;
                    if ((*outcomes)[mid].leaf < s) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                if (lo == outcomes->size() || (*outcomes)[lo].leaf != s) {
                    return nullptr;
                }
                return &(*outcomes)[lo].o;
            }

            // A leaf of the copy the scan never gave the hook (the program's
            // code gave the copy another set): given now, after redaction as
            // in the scan, never passed unseen; out of line, as rare
            SGCL_NOINLINE HookOutcome unseen(const Attr& a, const void* hook) {
                const bool hit = redact && redact->hit(a.key, a.key_n);
                return hook_outcome(redact, hook, &groups, hit ? redacted_group(a) : a);
            }

            const void* hook = nullptr;   // the logger's, for unseen()

            void leaf(Attr& a) {
                if (outcomes) {
                    HookOutcome fresh;
                    const HookOutcome* o = nullptr;
                    const size_t s = match(a);
                    if (s != size_t(-1)) [[likely]] {
                        o = answer_of(s);
                    } else {
                        fresh = unseen(a, hook);
                        o = &fresh;
                    }
                    if (o && o->k == HookOutcome::kind::deny) {
                        a = Attr{};
                        return;
                    }
                    if (o && o->k == HookOutcome::kind::replace && o->replacement) {
                        copy_attr(arena, w, *o->replacement, a, Tail{}, 0);
                        redact_all(a);
                        return;
                    }
                    if (o && o->k == HookOutcome::kind::threw) {
                        threw.push_back(o->error);
                    }
                }
                if (redact && redact->hit(a.key, a.key_n)) {
                    set_string(a.value, Redacted.data(), Redacted.size());
                }
            }

            // What the hook threw for a leaf of the scan the copy no longer
            // has: still said, after the rest
            void unanswered_throws() {
                if (!outcomes) {
                    return;
                }
                for (size_t i = 0; i < outcomes->size(); ++i) {
                    if ((*outcomes)[i].o.k == HookOutcome::kind::threw && !consumed((*outcomes)[i].leaf)) {
                        threw.push_back((*outcomes)[i].o.error);
                    }
                }
            }

            // a replacement's own attributes (a group the hook gave):
            // redacted, never given to the hook
            void redact_all(Attr& a) {
                if (a.value.kind == Kind::Group && !(a.key_n && redact && redact->hit(a.key, a.key_n))) {
                    Attr* g = const_cast<Attr*>(a.value.g);
                    for (uint32_t i = 0; i < a.value.count; ++i) {
                        redact_all(g[i]);
                    }
                } else if (redact && redact->hit(a.key, a.key_n)) {
                    set_string(a.value, Redacted.data(), Redacted.size());
                }
            }

            void walk(Attr& a) {
                if (is_empty_attr(a)) {
                    return;
                }
                if (a.value.kind != Kind::Group || (a.key_n && redact && redact->hit(a.key, a.key_n))) {
                    leaf(a);   // a group under a key on the list: written whole as [REDACTED]
                    return;
                }
                Attr* g = const_cast<Attr*>(a.value.g);   // the copy's own memory (its arena)
                const bool named = outcomes && a.key_n != 0;
                if (named) {
                    groups.push_back(GroupName{a.key, a.key_n});
                }
                for (uint32_t i = 0; i < a.value.count; ++i) {
                    walk(g[i]);
                }
                if (named) {
                    groups.pop_back();
                }
                a.value.count = uint32_t(compact(g, a.value.count));
            }

            // The attributes a deny emptied taken out, the rest in order: their count
            static size_t compact(Attr* a, size_t n) noexcept {
                size_t k = 0;
                for (size_t i = 0; i < n; ++i) {
                    if (!is_empty_attr(a[i])) {
                        a[k++] = a[i];
                    }
                }
                return k;
            }
        };
    }

    std::atomic<uint64_t> rules_copies{0};

    namespace {
        // The copy a handler of the program gets, the redaction and the hook
        // applied, handed to it: valid for the call, as the record it is made
        // from (record.h), so its first block is on this frame (RecordCopy's
        // size: a record of five attributes whole) and only a larger one goes
        // on into managed blocks, which the arena holds (a root here) until
        // the handler returns. A record copied to a handler cost a RecordCopy
        // and a 4 KB malloc block (review fix-g1-handles 2026-10-19: 2-8 GB
        // resident under a burst); a handler that keeps it clones it, as it
        // keeps any record. Out of line: the record nothing touches passes
        // without this frame.
        // The redaction and the hook's answers applied to the copy c, in
        // the scan's order
        void apply_rules(RecordData& c, Arena& arena, const LoggerState& st, const RuleScan& scan) {
            RuleApply apply{arena, Lines{}, st.redact.get(), scan.outcomes};   // null without a hook
            apply.w.redact = st.redact.get();   // a replacement that is the record's own attribute (replace(a)) copied with the look (DESIGN 1005)
            if (scan.outcomes) {
                apply.scan = &scan;
                apply.hook = &st.replace;
            }
            Attr* top = const_cast<Attr*>(c.attrs);
            for (size_t i = 0; i < c.n; ++i) {
                apply.walk(top[i]);
            }
            apply.unanswered_throws();
            c.n = RuleApply::compact(top, c.n);
            if (!apply.threw.empty()) {
                Attr* more = arena.attrs(c.n + apply.threw.size());
                for (size_t i = 0; i < c.n; ++i) {
                    more[i] = top[i];
                }
                for (size_t k = 0; k < apply.threw.size(); ++k) {
                    Attr& e = more[c.n + k];
                    e.key = "!replace_attr";
                    e.key_n = 13;
                    const char* p = arena.copy(apply.threw[k].data(), apply.threw[k].size());
                    set_string(e.value, p, apply.threw[k].size());
                }
                c.attrs = more;
                c.n += apply.threw.size();
            }
        }

        SGCL_NOINLINE void handle_copy(const record& r, const LoggerState& st, const RuleScan& scan) {
            rules_copies.fetch_add(1, std::memory_order_relaxed);
            alignas(16) char first[RecordCopy::First];
            Arena arena;
            arena.start(first, sizeof first);
            RecordData c;
            copy_record(r, arena, c);
            apply_rules(c, arena, st, scan);
            st.out->custom.handle(Access::make(c));
        }

        // A record whose reading runs the program's code, with a hook set
        // (the re-review of package 1522, N3b): copied first, and the hook
        // given the copy's leaves, so that the handler gets what the hook
        // saw; a second reading of the program's value (a getter giving
        // another set of leaves, an emptiness test answering otherwise) can
        // put no leaf before the handler that the hook never saw, nor take a
        // decision to another leaf (N3a): the scan and the copy are one
        SGCL_NOINLINE void handle_scanned_copy(const record& r, const LoggerState& st) {
            rules_copies.fetch_add(1, std::memory_order_relaxed);
            alignas(16) char first[RecordCopy::First];
            Arena arena;
            arena.start(first, sizeof first);
            RecordData c;
            copy_record(r, arena, c);
            RuleScan scan;
            Outcomes outcomes;
            scan.redact = st.redact.get();
            scan.hook = &st.replace;
            scan.outcomes = &outcomes;
            for (size_t i = 0; i < c.n; ++i) {
                scan.walk(c.attrs[i], c.tail, 0, nullptr);
            }
            if (scan.touched) {
                apply_rules(c, arena, st, scan);
            }
            st.out->custom.handle(Access::make(c));
        }
    }

    void handle_applied(const record& r, const LoggerState& st) {
        const RecordData& d = Access::data(r);
        // one look at the attributes: whether they hold a value whose walk
        // reads the thread's chains, and with a hook whether reading them
        // runs the program's code
        const AttrsHold holds = attrs_hold(d.attrs, d.n, d.tail, bool(st.replace));
        const WalkChains chains = holds.values ? WalkChains() : WalkChains(WalkChains::Skip{});   // a log call inside another's walk looks at none of its optionals (DESIGN 1522, N2)
        if (holds.code) [[unlikely]] {
            handle_scanned_copy(r, st);
            return;
        }
        RuleScan scan;
        optional<Outcomes> outcomes;   // only with a hook (RuleScan::outcomes)
        scan.redact = st.redact.get();
        scan.hook = st.replace ? &st.replace : nullptr;
        if (scan.hook) {
            scan.outcomes = &outcomes.emplace();
        }
        for (size_t i = 0; i < d.n; ++i) {
            if (d.attrs[i].value.kind == Kind::Splice) {
                for (size_t k = 0; k < d.tail.n; ++k) {
                    scan.walk(d.tail.a[k], d.tail, 0, nullptr);
                }
            } else {
                scan.walk(d.attrs[i], d.tail, 0, nullptr);
            }
        }
        if (!scan.touched) {
            st.out->custom.handle(r);   // nothing to change: the record as it is, no copy
            return;
        }
        handle_copy(r, st, scan);
    }
}
