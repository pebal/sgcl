//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An object a typed writer reached through a pointer, held while its value is
// written (package 1493): a chain of links written through a view, and the
// program's code run inside the writing — a getter, a value form, a to_json
// of a link deeper down — that lets go of the program's last pointer to a
// link whose fields the writer still owes, and collects. The link's
// destructor counted at that moment tells whether the writer held it; the
// text written is the one of the chain as it stood when the writing began.
// The writers by frames keep a record's place in a frame, past the eighth in
// memory the collector does not read; the walks by calls keep it on the
// stack, which the collector scans. Used by json's typed writer
// (json_typed.cpp) and cbor's graph writer (cbor_graph.cpp) alike, and by
// protobuf's two writers over a chain of its own, its fields numbered
// (pb_link, package 1502). The readers' form (namespace reading): a setter
// that drops the value it was given and collects, or one that lets go of the
// pointer leading to a link whose fields are still to read, through the
// place of its parent an earlier setter was given; used by cbor's graph
// reader and protobuf's two readers.
#pragma once

#include <tests/types.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/json.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <type_traits>

namespace held_while_written {
    using namespace sgcl;

    // What lets go of the pointer
    enum class trigger : uint8_t { getter, value_form, to_json };

    // Where the code that lets go runs: the chain's links 0 to Links - 1,
    // the victim's frame open below the first levels the walks write by
    // calls (32) and past the eight frames a walk keeps on its stack, the
    // trigger a few links under the victim, so that the frames between
    // overwrite what the walk's own locals kept of the victim
    constexpr int64_t Links = 64;
    constexpr int64_t Victim = 52;
    constexpr int64_t Trigger = 56;

    // The state of one run, plain data of the test's own: the victim's
    // parent (a raw place: the chain holds it), what fires and when
    struct state_t {
        struct held_link* drop_from = nullptr;
        trigger kind = trigger::getter;
        bool armed = false;
        int calls = 0;          // the trigger's calls at the trigger link in this writing
        int fire_at = 0;        // armed: the call that fires (the walk's, after a count pass's)
        int dead_before = 0;
        int seen_dead = -1;     // the victims dead when it fired, past dead_before
        struct pb_link* pb_drop_from = nullptr;   // protobuf's chain: the victim's parent
    };
    inline state_t state;
    inline std::atomic<int> victims_dead{0};

    inline void fire(trigger k, int64_t id) noexcept;

    // to_json's way: a type of its own JSON
    struct mark {
        int64_t id = 0;
        encoding::json to_json() const {
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            fire(trigger::to_json, id);
            return encoding::json(own);
        }
        static optional<mark> from_json(const encoding::json& j) {
            return mark{j.as_int(0)};
        }
    };

    // a value form's way: a stamp written as the number its view gives
    struct stamp {
        int64_t id = 0;
    };

    struct held_link {
        int64_t id = 0;
        stamp st;
        mark mk;
        tracked_ptr<held_link> next;
        int64_t tail = 0;
        bool watched = false;

        held_link() = default;
        held_link(const held_link&) = default;
        held_link& operator=(const held_link&) = default;
        ~held_link() {
            if (watched) {
                victims_dead.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("st", st.id);
            f.add("mk", mk);
            f.add("next", next);
            f.add("tail", tail);
        }
    };

    // protobuf's link: its fields numbered, a message whose next is not its
    // last field (a frame a link, no chain written in its caller's place),
    // no to_json (protobuf reads no type's JSON)
    struct pb_link {
        int64_t id = 0;
        stamp st;
        tracked_ptr<pb_link> next;
        int64_t tail = 0;
        bool watched = false;

        pb_link() = default;
        pb_link(const pb_link&) = default;
        pb_link& operator=(const pb_link&) = default;
        ~pb_link() {
            if (watched) {
                victims_dead.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("st", st.id).number(2);
            f.add("next", next).number(3);
            f.add("tail", tail).number(4);
        }
    };

    // The trigger's code: at the trigger link's call that fires, the
    // program's last pointer to the victim reset, a full collection waited
    // for, and the victims dead counted
    inline void fire(trigger k, int64_t id) noexcept {
        state_t& s = state;
        if (k != s.kind || id != Trigger) {
            return;
        }
        ++s.calls;
        if (!s.armed || s.calls != s.fire_at) {
            return;
        }
        s.armed = false;
        if (s.drop_from) {
            s.drop_from->next.reset();
        } else {
            s.pb_drop_from->next.reset();
        }
        collector::force_collect(true);
        s.seen_dead = victims_dead.load() - s.dead_before;
    }

    // The view every link is written through: its id by a getter, its stamp
    // by the stamp's value form, its mark by its to_json
    inline mapper_view<held_link> link_view() {
        auto stamp_view = mapper_view<stamp>([](const stamp& s) {
            const auto read_first = s.id;   // read first: the code below may destroy it (DESIGN 1667)
            fire(trigger::value_form, s.id);
            return read_first;
        });
        return mapper_view<held_link>({
            {"id", [](const held_link& l) {
                 const auto read_first = l.id;   // read first: the code below may destroy it (DESIGN 1667)
                 fire(trigger::getter, l.id);
                 return read_first;
             }},
            {"st", &held_link::st, stamp_view},
            {"mk", &held_link::mk},
            {"next", &held_link::next},
            {"tail", &held_link::tail},
        });
    }

    // The chain, built in a frame of its own: the victim watched, its parent
    // kept as a raw place in the state (held by the chain until the trigger)
    SGCL_NOINLINE inline tracked_ptr<held_link> chain() {
        tracked_ptr<held_link> head;
        for (int64_t i = Links; i-- > 0;) {
            tracked_ptr<held_link> l = make_tracked<held_link>();
            l->id = i;
            l->st.id = i;
            l->mk.id = i;
            l->tail = 1000 + i;
            l->watched = i == Victim;
            l->next = head;
            head = l;
            if (i == Victim - 1) {
                state.drop_from = l.get();
            }
        }
        return head;
    }

    struct outcome {
        std::string unchanged;   // the chain written with nothing let go
        std::string written;     // written while the trigger lets go of the victim
        bool fired = false;
        int seen_dead = -1;      // victims dead when it fired
        int dead_after = -1;     // victims dead once the writing ended and a collection ran
    };

    // One run of `write` (a link to its text, or its error's words) with the
    // trigger k; the chain made and written in frames of their own, so that
    // no word of the test's frame holds the victim
    template<class Write>
    SGCL_NOINLINE outcome run(trigger k, Write write) {
        outcome o;
        off_frame([&] {
            tracked_ptr<held_link> head = chain();
            collector::clear_stack();
            state.kind = k;
            state.armed = false;
            state.calls = 0;
            o.unchanged = write(*head);
            state.fire_at = state.calls;   // the last call: the walk's, after a count pass's
            state.calls = 0;
            state.seen_dead = -1;
            state.dead_before = victims_dead.load();
            state.armed = state.fire_at > 0;
            o.written = write(*head);
            o.fired = state.fire_at > 0 && !state.armed;
            o.seen_dead = state.seen_dead;
            state.armed = false;
        });
        collector::force_collect(true);
        o.dead_after = victims_dead.load() - state.dead_before;
        state.drop_from = nullptr;
        return o;
    }

    // protobuf's view of its link: the id by a getter, the stamp by its
    // value form, each field by its number
    inline mapper_view<pb_link> pb_link_view() {
        auto stamp_view = mapper_view<stamp>([](const stamp& s) {
            const auto read_first = s.id;   // read first: the code below may destroy it (DESIGN 1667)
            fire(trigger::value_form, s.id);
            return read_first;
        });
        return mapper_view<pb_link>({
            {"id", [](const pb_link& l) {
                 const auto read_first = l.id;   // read first: the code below may destroy it (DESIGN 1667)
                 fire(trigger::getter, l.id);
                 return read_first;
             }, {.number = 1}},
            {"st", &pb_link::st, stamp_view, {.number = 2}},
            {"next", &pb_link::next, {.number = 3}},
            {"tail", &pb_link::tail, {.number = 4}},
        });
    }

    // protobuf's chain, as chain() makes held_link's
    SGCL_NOINLINE inline tracked_ptr<pb_link> pb_chain() {
        tracked_ptr<pb_link> head;
        for (int64_t i = Links; i-- > 0;) {
            tracked_ptr<pb_link> l = make_tracked<pb_link>();
            l->id = i;
            l->st.id = i;
            l->tail = 1000 + i;
            l->watched = i == Victim;
            l->next = head;
            head = l;
            if (i == Victim - 1) {
                state.pb_drop_from = l.get();
            }
        }
        return head;
    }

    // run() over protobuf's chain: write takes a pb_link
    template<class Write>
    SGCL_NOINLINE outcome pb_run(trigger k, Write write) {
        outcome o;
        off_frame([&] {
            tracked_ptr<pb_link> head = pb_chain();
            collector::clear_stack();
            state.kind = k;
            state.armed = false;
            state.calls = 0;
            o.unchanged = write(*head);
            state.fire_at = state.calls;
            state.calls = 0;
            state.seen_dead = -1;
            state.dead_before = victims_dead.load();
            state.armed = state.fire_at > 0;
            o.written = write(*head);
            o.fired = state.fire_at > 0 && !state.armed;
            o.seen_dead = state.seen_dead;
            state.armed = false;
        });
        collector::force_collect(true);
        o.dead_after = victims_dead.load() - state.dead_before;
        state.pb_drop_from = nullptr;
        return o;
    }

    // The readers' form: what the program's setters do while a chain of
    // Link (held_link, pb_link) is read
    namespace reading {
        // A setter of a link's next drops the value it was given (the
        // victim, read whole) and collects; or the id's setter of the
        // trigger link lets go of the pointer that leads to the victim
        // (open: its tail still to read) through the place of the victim's
        // parent, which the parent's id's setter was given and the program
        // kept
        enum class setter_does : uint8_t { drops_given, lets_go_of_parent };

        template<class Link>
        struct read_state {
            setter_does what = setter_does::drops_given;
            bool armed = false;
            Link* parent = nullptr;   // the victim's parent, as its id's setter was given it
            int dead_before = 0;
            int seen_dead = -1;
        };

        template<class Link>
        inline read_state<Link> rs;

        template<class Link>
        void collected() {
            collector::force_collect(true);
            rs<Link>.seen_dead = victims_dead.load() - rs<Link>.dead_before;
        }

        // A field's number where the link's format reads by numbers
        template<class Link>
        field_options numbered(uint32_t n) {
            field_options o;
            if constexpr (std::is_same_v<Link, pb_link>) {
                o.number = n;
            }
            return o;
        }

        // The id through a setter; next through one (drops_given) or in its
        // member's place, where the reader makes the link (lets_go_of_parent)
        template<class Link>
        mapper<Link> link_mapper(setter_does what) {
            const uint32_t next_number = std::is_same_v<Link, pb_link> ? 3 : 0;
            const uint32_t tail_number = std::is_same_v<Link, pb_link> ? 4 : 0;
            auto set_id = [](Link& l, int64_t v) {
                l.id = v;
                l.watched = v == Victim;
                if (v == Victim - 1) {
                    rs<Link>.parent = &l;
                }
                if (v == Trigger && rs<Link>.armed && rs<Link>.what == setter_does::lets_go_of_parent) {
                    rs<Link>.armed = false;
                    rs<Link>.parent->next.reset();
                    collected<Link>();
                }
            };
            auto get_id = [](const Link& l) { return l.id; };
            if (what == setter_does::lets_go_of_parent) {
                return mapper<Link>({
                    {"id", set_id, get_id, numbered<Link>(1)},
                    {"next", &Link::next, &Link::next, numbered<Link>(next_number)},
                    {"tail", &Link::tail, &Link::tail, numbered<Link>(tail_number)},
                });
            }
            return mapper<Link>({
                {"id", set_id, get_id, numbered<Link>(1)},
                {"next",
                 [](Link& l, const tracked_ptr<Link>& v) {
                     if (l.id == Victim - 1 && rs<Link>.armed) {
                         rs<Link>.armed = false;
                         collected<Link>();
                         return;
                     }
                     l.next = v;
                 },
                 [](const Link& l) { return l.next; },
                 numbered<Link>(next_number)},
                {"tail", &Link::tail, &Link::tail, numbered<Link>(tail_number)},
            });
        }

        // The links read and their tails, as text: "0:1000 1:1001 ..."
        template<class Link>
        std::string shape(const Link& l) {
            std::string s;
            for (const Link* p = &l; p; p = p->next.get()) {
                s += std::to_string(p->id) + ":" + std::to_string(p->tail) + " ";
            }
            return s;
        }

        // The chain the program leaves once the victim's parent let go of
        // it: the links before the victim
        inline std::string cut() {
            std::string s;
            for (int64_t i = 0; i < Victim; ++i) {
                s += std::to_string(i) + ":" + std::to_string(1000 + i) + " ";
            }
            return s;
        }

        // A chain to write the input from: links 0 to Links - 1, each tail
        // 1000 + its id, nothing watched
        template<class Link>
        SGCL_NOINLINE tracked_ptr<Link> plain_chain() {
            tracked_ptr<Link> head;
            for (int64_t i = Links; i-- > 0;) {
                tracked_ptr<Link> l = make_tracked<Link>();
                l->id = i;
                l->tail = 1000 + i;
                l->next = head;
                head = l;
            }
            return head;
        }

        struct read_outcome {
            std::string shape;   // or the error's words
            int seen_dead = -1;
            int dead_after = -1;
        };

        // One reading (read gives the links' shape or the error's words)
        // with the setters' what armed, in a frame of its own
        template<class Link, class Read>
        SGCL_NOINLINE read_outcome run(setter_does what, Read read) {
            read_outcome o;
            off_frame([&] {
                rs<Link> = read_state<Link>{what, true, nullptr, victims_dead.load(), -1};
                o.shape = read();
                o.seen_dead = rs<Link>.seen_dead;
                rs<Link>.armed = false;
                rs<Link>.parent = nullptr;
            });
            collector::force_collect(true);
            o.dead_after = victims_dead.load() - rs<Link>.dead_before;
            return o;
        }
    }
}
