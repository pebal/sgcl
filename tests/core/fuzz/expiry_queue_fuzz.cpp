//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// expiry_queue, the list of the expired alone (DESIGN 1407, 1410), driven by a
// sequence of operations read from the input, against a model of what each
// queue watches: two queues, eight slots of objects the harness holds or
// drops. The model keeps, per list (a queue's list changes at clear() and
// when a move takes its container elsewhere), how often each object was
// watched in it. What must hold:
//   - what a queue hands out (pop, drain, a pop inside drain's function) is
//     expired, locks null, equals the weak pointer of an object no slot
//     holds and that its queue's current list watched, as often at most as
//     the list watched it; its hash is that object's;
//   - a drain returns the number its function was called; an exception of
//     the function leaves the weak pointer it was given handed out;
//   - empty() of a queue just cleared, moved from or default-constructed;
//     nothing handed out for a null pointer;
//   - at the end, every slot let go of and the collections run: every object
//     handed out was destroyed (nothing handed out lives), every destroyed
//     object a queue's current list watched was handed out by it as often as
//     it was watched, and each list handed its objects out in the order of
//     the cycles that destroyed them.
// The collector runs only when the harness steps it (collector::stepper): a
// collection is a whole cycle, full or young, and a cycle may be held at its
// flip while the next operations run, then finished by the next collection
// or at the end. A watch and a clear() or a move placed so make a node the
// cycle does not register beside a container it would sweep (DESIGN 1381,
// round 2: watch() shades the container). Had the walk kept such a node, it
// would publish into the freed slot, which the sanitizer reports (the sweep
// poisons freed slots), or into a container a later clear() or move took
// the slot for, whose queue the model's first rule refuses.
// Objects are 2048 at most an input, watches 4096 (past them the operation
// is skipped), collections 4 the harness asks for plus 3 at the end, so the
// work stays bounded whatever the input's length. An object a word of a
// stack keeps through the end's collections is left out of the completeness
// check, counted.
//
// The input: operations of two bytes (what, an argument).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/expiry_queue_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>
#include <sgcl/core/expiry_queue.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr size_t Slots = 8;
    constexpr uint32_t MaxObjects = 2048;
    constexpr size_t MaxWatches = 4096;
    constexpr int MaxCollections = 4;

    // The cycle whose sweep destroyed an object, by its serial: a ring of
    // words (serial << 32 | cycle), written by the destructor on the sweep's
    // thread; a serial is never reused in a process, so a stale object of
    // an earlier input never writes over one of this input's
    constexpr uint32_t RingSize = 1u << 20;
    std::atomic<uint64_t> ring[RingSize];
    std::atomic<uint32_t> next_serial{1};

    struct Obj {
        uint32_t serial;

        explicit Obj(uint32_t serial) noexcept
        : serial(serial) {
        }

        ~Obj() {
            auto cycle = (uint64_t)(collector::get_statistics().cycles + 1) & 0xFFFFFFFFu;
            ring[serial % RingSize].store(((uint64_t)serial << 32) | cycle, std::memory_order_release);
        }
    };

    // the cycle that destroyed the object, or 0 while it lives
    uint64_t died_at(uint32_t serial) noexcept {
        auto w = ring[serial % RingSize].load(std::memory_order_acquire);
        return (w >> 32) == serial ? (w & 0xFFFFFFFFu) : 0;
    }

    using Queue = expiry_queue<Obj>;
    using Weak = weak_ptr<Obj>;

    struct Thrown {};

    struct Harness {
        collector::stepper st;                      // first: made before the queues, gone after them
        bool held = false;                          // a cycle stands at its flip
        Queue q[2];
        sgcl::vector<tracked_ptr<Obj>> slots = sgcl::vector<tracked_ptr<Obj>>(Slots);
        sgcl::vector<Weak> weak_of;                 // per object of this input, in the order made
        std::vector<uint32_t> serial_of;            // per object of this input: its serial
        std::vector<uint8_t> held_by;               // per object: the slots that hold it (bits)
        std::map<size_t, std::vector<uint32_t>> by_hash;   // a weak pointer's hash: the objects of this input with it (their index)
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> watched;   // (list, object): watches
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> handed;    // (list, object): handed out
        std::map<uint32_t, std::vector<uint32_t>> sequence;          // per list: the objects handed out, in order
        int32_t slot_object[Slots];                 // the object each slot holds, -1 none
        uint32_t list[2] = {1, 2};
        uint32_t next_list = 3;
        size_t watches = 0;
        int collections = 0;
        size_t calls = 0;

        Harness() {
            st.helpers(0);
            for (auto& s : slot_object) {
                s = -1;
            }
        }

        // the held cycle finished, or a whole cycle of the kind asked for
        void collect(bool full) {
            collector::clear_stack();
            if (held) {
                held = false;
                st.finish_cycle();
                return;
            }
            st.full(full);
            st.finish_cycle();
        }

        // the next cycle held at its flip: what the next operations make is
        // not this cycle's, what they let go of may be swept by it
        void hold(bool full) {
            if (held) {
                return;
            }
            collector::clear_stack();
            st.full(full);
            st.advance_to(collector::stepper::phase::flipped);   // the next cycle's flip
            held = true;
        }

        // a weak pointer handed out by queue i: checked against the model and booked
        void handed_out(int i, const Weak& w) {
            check(!(w == nullptr));
            check(w.expired());
            check(!w.lock());
            auto c = by_hash.find(std::hash<Weak>{}(w));
            check(c != by_hash.end());
            int64_t found = -1;
            for (auto index : c->second) {
                if (weak_of[index] == w) {
                    check(found < 0);   // one object of this input at most
                    found = index;
                }
            }
            check(found >= 0);
            auto index = (uint32_t)found;
            check(held_by[index] == 0);   // never an object a slot holds
            auto key = std::make_pair(list[i], index);
            auto n = watched.find(key);
            check(n != watched.end());    // its queue's current list watched it
            check(handed[key] < n->second);
            ++handed[key];
            sequence[list[i]].push_back(index);
        }

        void watch(int i, size_t k) {
            if (watches >= MaxWatches) {
                return;
            }
            ++watches;
            if (slot_object[k] < 0) {
                q[i].watch(slots[k]);   // null: no node
                return;
            }
            ++watched[std::make_pair(list[i], (uint32_t)slot_object[k])];
            q[i].watch(slots[k]);
        }

        void drain(int i, uint8_t arg) {
            calls = 0;
            const bool inner = arg & 2;
            const bool throws = (arg & 12) == 12;
            size_t n = 0;
            bool threw = false;
            try {
                n = q[i].drain([&](const Weak& w) {
                    ++calls;
                    handed_out(i, w);
                    if (inner && calls == 1) {
                        Weak x = q[i].pop();
                        if (!(x == nullptr)) {
                            handed_out(i, x);
                        }
                    }
                    if (throws && calls == 2) {
                        throw Thrown{};
                    }
                });
            } catch (const Thrown&) {
                threw = true;
            }
            check(threw ? calls == 2 : n == calls);
        }

        void step(uint8_t what, uint8_t arg) {
            const int i = arg & 1;
            const int j = 1 - i;
            const size_t k = (arg >> 1) % Slots;
            switch (what % 12) {
            case 0:
            case 1: {   // a new object in the slot
                if (weak_of.size() >= MaxObjects) {
                    break;
                }
                if (slot_object[k] >= 0) {
                    held_by[(size_t)slot_object[k]] &= (uint8_t)~(1u << k);
                }
                auto serial = next_serial.fetch_add(1, std::memory_order_relaxed);
                slots[k] = make_tracked<Obj>(serial);
                auto index = (uint32_t)weak_of.size();
                weak_of.push_back(slots[k]);
                serial_of.push_back(serial);
                held_by.push_back((uint8_t)(1u << k));
                by_hash[std::hash<Weak>{}(weak_of.back())].push_back(index);
                slot_object[k] = (int32_t)index;
                break;
            }
            case 2:   // the slot let go of
                if (slot_object[k] >= 0) {
                    held_by[(size_t)slot_object[k]] &= (uint8_t)~(1u << k);
                }
                slots[k] = nullptr;
                slot_object[k] = -1;
                break;
            case 3: {   // another slot's object in this slot too
                const size_t from = (k + 1 + (arg >> 4)) % Slots;
                if (slot_object[k] >= 0) {
                    held_by[(size_t)slot_object[k]] &= (uint8_t)~(1u << k);
                }
                slots[k] = slots[from];
                slot_object[k] = slot_object[from];
                if (slot_object[k] >= 0) {
                    held_by[(size_t)slot_object[k]] |= (uint8_t)(1u << k);
                }
                break;
            }
            case 4:
            case 5:
                watch(i, k);
                break;
            case 6: {
                Weak w = q[i].pop();
                if (!(w == nullptr)) {
                    handed_out(i, w);
                }
                break;
            }
            case 7:
                drain(i, arg);
                break;
            case 8:   // clear(): every observation dropped, nothing handed out of it again
                q[i].clear();
                list[i] = next_list++;
                check(q[i].empty());
                check(q[i].pop() == nullptr);
                break;
            case 9:   // a move: the container taken over, the source a new empty queue
                if (arg & 16) {
                    q[i] = Queue(std::move(q[j]));
                } else {
                    q[i] = std::move(q[j]);
                }
                list[i] = list[j];
                list[j] = next_list++;
                check(q[j].empty());
                check(q[j].pop() == nullptr);
                break;
            case 10:   // a collection: the held cycle's end, or a whole cycle, young when bit 2 asks
                if (held || collections < MaxCollections) {
                    collections += !held;
                    collect(!(arg & 4));
                }
                break;
            case 11:   // the next cycle held at its flip, young when bit 2 asks
                if (!held && collections < MaxCollections) {
                    ++collections;
                    hold(!(arg & 4));
                }
                break;
            }
        }

        // every slot let go of, three full collections, both queues read to
        // their ends; then the completeness and the order
        void end() {
            for (size_t k = 0; k < Slots; ++k) {
                slots[k] = nullptr;
                slot_object[k] = -1;
            }
            for (auto& h : held_by) {
                h = 0;
            }
            if (held) {
                collect(true);
            }
            for (int c = 0; c < 3; ++c) {
                collect(true);
            }
            for (int i = 0; i < 2; ++i) {
                while (true) {
                    Weak w = q[i].pop();
                    if (w == nullptr) {
                        break;
                    }
                    handed_out(i, w);
                }
            }
            for (auto& [key, n] : handed) {
                check(n == 0 || died_at(serial_of[key.second]) != 0);   // nothing handed out lives
            }
            for (int i = 0; i < 2; ++i) {
                for (auto it = watched.lower_bound({list[i], 0}); it != watched.end() && it->first.first == list[i]; ++it) {
                    if (died_at(serial_of[it->first.second]) != 0) {
                        check(handed[it->first] == it->second);   // each watch of a dead object handed out once
                    }
                }
            }
            for (auto& [l, objects] : sequence) {
                uint64_t last = 0;
                for (auto index : objects) {
                    auto at = died_at(serial_of[index]);
                    check(at >= last);   // the order of the cycles that destroyed them
                    last = at;
                }
            }
            q[0].clear();
            q[1].clear();
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Harness h;
    for (size_t k = 0; k + 2 <= size; k += 2) {
        h.step(data[k], data[k + 1]);
    }
    h.end();
    return 0;
}
