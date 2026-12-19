//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// weak_map, weak_multimap and weak_set over their expiry queues (DESIGN 1411),
// driven by a sequence of operations read from the input, against a model of
// the entries the program made and has not erased, with exact removal: an
// entry of a living object stays until the program erases it; an entry of an
// object the collector destroyed may go at any call that changes the
// container, and every one has gone after sweep(). Two of each container
// (moves and swaps between them), eight slots of objects the harness holds
// or lets go of. What must hold:
//   - for an object a slot holds: count(), find() and contains() as the
//     model has its entries, an insertion inserting exactly when the model
//     has no entry (a weak_multimap: always), an erase by the object, by an
//     iterator or by a weak pointer of it returning exactly the model's;
//   - size() never below the entries of the living objects nor above all
//     the model's; after sweep() exactly the living objects' entries; an
//     erase by the expired weak pointer of a destroyed object erasing at
//     most the model's entries of it;
//   - the iteration visits each entry of an object a slot holds, and only
//     entries of objects not destroyed;
//   - each value is destroyed once, and only by an erase, a sweep, a call
//     that changes the container after its object died, clear() or the
//     container's end (a counter per value);
//   - the nodes watching never exceed the watches the model allows (an
//     object's first entry in a container, unless the container's last
//     erase of it found it alive and it was not destroyed since): an object
//     inserted and erased again and again is watched once;
//   - at the end, every slot let go of and the collections run: sweep()
//     leaves every container empty and the nodes watching are as before the
//     input.
// How many inputs reached the deep paths is counted and checked once a run
// has 1000 inputs (printed at the process's end): a changing call that erased
// a dead object's entries, a key handed out for an object whose entries were
// already gone, an object given an entry again after an erase found it alive,
// a dead weak_multimap object of several entries erased by its one key, a
// sweep() that walked the table (more entries erased than a quarter of the
// table and 17), a held cycle finished inside a sweep() that walked, at a
// value it destroyed past the keys it looked up first (its keys taken by the
// sweep's last take of the queue), two objects or more of one container
// erased alive and living (a kept key in the set of erased keys besides the
// word), and a clear, a move or a swap while a key is kept.
// The collector runs only when the harness steps it (collector::stepper): a
// collection is a whole cycle, full or young, and a cycle may be held at its
// flip while the next operations run, then finished by the next collection
// or at the end. Objects are 512 at most an input, values 4096, clears,
// moves and swaps 256, collections 6 the harness asks for plus 3 at the end,
// so the work stays bounded whatever the input's length. An object a word of a stack keeps through
// the end's collections is left out of the end's checks, counted.
//
// The input: operations of two bytes (what, an argument).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/containers/fuzz/weak_containers_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_set.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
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
    constexpr uint32_t MaxObjects = 512;
    constexpr uint32_t MaxValues = 4096;
    constexpr int MaxCollections = 6;
    constexpr int MaxReshapes = 256;   // clears, moves and swaps: each makes new queues' containers

    // How many inputs reached each deep path; a run of 1000 inputs or more
    // that misses one fails at its end
    struct Reach {
        size_t inputs = 0;
        size_t purged = 0;          // a changing call erased a dead object's entries after its own work
        size_t key_gone = 0;        // a key handed out for an object whose entries were already gone
        size_t again = 0;           // an object given an entry again after an erase found it alive
        size_t multi_dead = 0;      // a dead weak_multimap object of several entries erased by its one key
        size_t walked = 0;          // a sweep() that walked the table
        size_t in_walk = 0;         // a held cycle finished inside a sweep() that walked
        size_t kept_set = 0;        // two living objects of one container erased alive: a key in the set
        size_t reshaped_kept = 0;   // a clear, a move or a swap while a key is kept
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr,
                     "weak_containers: %zu inputs; a purge in a changing call in %zu, a key of entries already gone in %zu, an object "
                     "inserted again after its erase in %zu, a dead multimap object of several entries erased in %zu, a sweep that "
                     "walked in %zu, a cycle ended inside a sweep's walk in %zu, a kept key in the set in %zu, a clear, move or swap "
                     "with a key kept in %zu\n",
                     reach.inputs, reach.purged, reach.key_gone, reach.again, reach.multi_dead, reach.walked, reach.in_walk,
                     reach.kept_set, reach.reshaped_kept);
        check(reach.inputs < ReachInputs || (reach.purged > 0 && reach.key_gone > 0 && reach.again > 0 && reach.multi_dead > 0 &&
                                             reach.walked > 0 && reach.in_walk > 0 && reach.kept_set > 0 && reach.reshaped_kept > 0));
    }

    // Per serial (never reused in a process): whether the object was
    // destroyed; per value id: how often the value was destroyed
    constexpr uint32_t RingSize = 1u << 20;
    std::atomic<uint32_t> died[RingSize];
    std::atomic<uint32_t> next_serial{1};
    std::atomic<uint8_t> value_destroyed[RingSize];
    std::atomic<uint32_t> next_value{1};

    struct Obj {
        uint32_t serial;

        explicit Obj(uint32_t serial) noexcept
        : serial(serial) {
        }

        ~Obj() {
            died[serial % RingSize].store(serial, std::memory_order_release);
        }
    };

    bool is_dead(uint32_t serial) noexcept {
        return died[serial % RingSize].load(std::memory_order_acquire) == serial;
    }

    // A held cycle finished by a value's destructor inside a sweep(): the
    // destructions left before it runs, and what runs it
    size_t sweep_countdown = 0;
    void (*sweep_hook)(void*) = nullptr;
    void* sweep_hook_of = nullptr;

    struct Val {
        uint32_t id;

        explicit Val(uint32_t id) noexcept
        : id(id) {
        }

        Val(const Val&) = delete;
        Val& operator=(const Val&) = delete;

        ~Val() {
            value_destroyed[id % RingSize].fetch_add(1, std::memory_order_relaxed);
            if (sweep_hook && --sweep_countdown == 0) {
                auto hook = sweep_hook;
                sweep_hook = nullptr;
                hook(sweep_hook_of);
            }
        }
    };

    using Map = weak_map<Obj, Val>;
    using Multi = weak_multimap<Obj, Val>;
    using Set = weak_set<Obj>;

    // The model of one container: per object (its index in this input), the
    // ids of its values (a set: one placeholder id 0), and the objects the
    // container's last erase found alive, whose node still watches
    struct Model {
        std::map<uint32_t, std::vector<uint32_t>> entries;
        std::set<uint32_t> erased_alive;
    };

    struct Harness {
        collector::stepper st;                      // first: made before the containers, gone after them
        bool held = false;
        Map m[2];
        Multi mm[2];
        Set s[2];
        Model model_m[2], model_mm[2], model_s[2];
        sgcl::vector<tracked_ptr<Obj>> slots = sgcl::vector<tracked_ptr<Obj>>(Slots);
        sgcl::vector<weak_ptr<Obj>> weak_of;        // per object of this input
        std::vector<uint32_t> serial_of;
        int32_t slot_object[Slots];
        std::vector<uint32_t> values;               // every value id made by this input
        size_t base_watching = 0;
        size_t watches = 0;                         // the watches the model allows, made by this input
        int collections = 0;
        int reshapes = 0;
        bool purged = false, key_gone = false, again = false, multi_dead = false;   // what this input reached
        bool walked = false, in_walk = false, kept_set = false, reshaped_kept = false;

        Harness() {
            st.helpers(0);
            for (auto& o : slot_object) {
                o = -1;
            }
            collector::clear_stack();
            st.full(true);
            st.finish_cycle();
            base_watching = collector::get_statistics().expiry_watching;
        }

        uint32_t new_value() {
            auto id = next_value.fetch_add(1, std::memory_order_relaxed);
            value_destroyed[id % RingSize].store(0, std::memory_order_relaxed);
            values.push_back(id);
            return id;
        }

        bool dead(uint32_t index) const noexcept {
            return is_dead(serial_of[index]);
        }

        // the model's living entries and all of them
        static std::pair<size_t, size_t> counts(const Harness& h, const Model& model) {
            size_t living = 0, all = 0;
            for (auto& [index, ids] : model.entries) {
                all += ids.size();
                living += h.dead(index) ? 0 : ids.size();
            }
            return {living, all};
        }

        void collect(bool full) {
            collector::clear_stack();
            if (held) {
                held = false;
                st.finish_cycle();
            } else {
                st.full(full);
                st.finish_cycle();
            }
            // the nodes watching never exceed the watches made (a node only
            // by an allowed watch; old queues' nodes are among them)
            auto now = collector::get_statistics().expiry_watching;
            check(now <= base_watching + watches);
        }

        void hold(bool full) {
            collector::clear_stack();
            st.full(full);
            st.advance_to(collector::stepper::phase::flipped);
            held = true;
        }

        // An entry made for a held object: the model's watch when it is the
        // object's first and the container's last erase did not find it alive
        void inserted(Model& model, uint32_t index, uint32_t id) {
            auto& ids = model.entries[index];
            if (ids.empty()) {
                if (model.erased_alive.erase(index)) {
                    again = true;
                } else {
                    ++watches;
                }
            }
            ids.push_back(id);
        }

        // Every entry of a held object erased: its node keeps watching
        void erased_all(Model& model, uint32_t index) {
            model.entries.erase(index);
            model.erased_alive.insert(index);
            kept_set |= living_kept(model) >= 2;
        }

        // the objects the container erased alive that live: their keys kept
        size_t living_kept(const Model& model) const {
            size_t n = 0;
            for (auto e : model.erased_alive) {
                n += !dead(e);
            }
            return n;
        }

        bool any_kept() const {
            for (int i = 0; i < 2; ++i) {
                if (living_kept(model_m[i]) || living_kept(model_mm[i]) || living_kept(model_s[i])) {
                    return true;
                }
            }
            return false;
        }

        // the held cycle finished by a value the sweep destroys, past the
        // keys it looks up before it walks
        static void finish_in_sweep(void* self) {
            auto& h = *static_cast<Harness*>(self);
            h.held = false;
            h.st.finish_cycle();
        }

        // The model's entries of destroyed objects that the container no
        // longer has: those of a weak_map or weak_set by count; the call
        // that erased them is not known, nor needed
        template<class C>
        void shapes(const C& c, const Model& model) {
            auto [living, all] = counts(*this, model);
            check(c.size() >= living && c.size() <= all);
            for (size_t k = 0; k < Slots; ++k) {
                if (slot_object[k] < 0) {
                    continue;
                }
                auto index = (uint32_t)slot_object[k];
                auto e = model.entries.find(index);
                size_t want = e == model.entries.end() ? 0 : e->second.size();
                check(c.count(slots[k]) == want);
                check(c.contains(slots[k]) == (want != 0));
                check((c.find(slots[k]) != c.end()) == (want != 0));
            }
        }

        // after sweep(): the dead entries gone from the model too
        void swept(Model& model) {
            for (auto it = model.entries.begin(); it != model.entries.end();) {
                it = dead(it->first) ? model.entries.erase(it) : std::next(it);
            }
        }

        // the iteration: every entry of a held object, nothing of a
        // destroyed one
        template<class C>
        void walk(const C& c, const Model& model) {
            std::map<uint32_t, size_t> seen;
            size_t visited = 0;
            for (auto e : c) {
                const Obj* o;
                if constexpr(std::is_same_v<C, Set>) {
                    o = e.get();
                } else {
                    o = e.key.get();
                }
                check(o != nullptr);
                check(!is_dead(o->serial));
                ++visited;
                ++seen[o->serial];
                check(visited <= c.size());
            }
            for (size_t k = 0; k < Slots; ++k) {
                if (slot_object[k] < 0) {
                    continue;
                }
                auto index = (uint32_t)slot_object[k];
                auto e = model.entries.find(index);
                size_t want = e == model.entries.end() ? 0 : e->second.size();
                check(seen[serial_of[index]] == want);
            }
        }

        // the value ids of the model's entries of one object, one removed
        void remove_value(Model& model, uint32_t index, uint32_t id) {
            auto& ids = model.entries[index];
            for (size_t i = 0; i < ids.size(); ++i) {
                if (ids[i] == id) {
                    ids.erase(ids.begin() + (long)i);
                    break;
                }
            }
        }

        void step(uint8_t what, uint8_t arg) {
            const int i = arg & 1;
            const size_t k = (arg >> 1) % Slots;
            const int32_t object = slot_object[k];
            const bool live = object >= 0;
            const auto index = (uint32_t)object;
            switch (what % 20) {
            case 0:
            case 1: {   // a new object in the slot
                if (weak_of.size() >= MaxObjects) {
                    break;
                }
                auto serial = next_serial.fetch_add(1, std::memory_order_relaxed);
                died[serial % RingSize].store(0, std::memory_order_relaxed);
                slots[k] = make_tracked<Obj>(serial);
                slot_object[k] = (int32_t)weak_of.size();
                weak_of.push_back(slots[k]);
                serial_of.push_back(serial);
                break;
            }
            case 2:   // the slot let go of
                slots[k] = nullptr;
                slot_object[k] = -1;
                break;
            case 3: {   // another slot's object in this slot too
                const size_t from = (k + 1 + (arg >> 4)) % Slots;
                slots[k] = slots[from];
                slot_object[k] = slot_object[from];
                break;
            }
            case 4: {   // weak_map: emplace (a value built only when the object has none)
                if (!live || values.size() >= MaxValues) {
                    break;
                }
                auto& model = model_m[i];
                bool had = model.entries.count(index) != 0;
                auto id = new_value();
                const size_t before = m[i].size();
                auto [it, added] = m[i].emplace(slots[k], id);
                purged |= before + added > m[i].size();
                check(added == !had);
                check(it->key == slots[k]);
                if (added) {
                    check(it->value.id == id);
                    inserted(model, index, id);
                } else {
                    value_destroyed[id % RingSize].store(1, std::memory_order_relaxed);   // never built: counted as gone
                }
                shapes(m[i], model);
                break;
            }
            case 5: {   // weak_map: erase by the object, an iterator or a weak pointer
                auto& model = model_m[i];
                if (!live) {
                    check(m[i].erase(slots[k]) == 0);
                    break;
                }
                bool had = model.entries.count(index) != 0;
                size_t n;
                if ((arg & 48) == 16 && had) {
                    m[i].erase(m[i].find(slots[k]));
                    n = 1;
                } else if ((arg & 48) == 32) {
                    n = m[i].erase(weak_of[index]);
                } else {
                    n = m[i].erase(slots[k]);
                }
                check(n == (had ? 1u : 0u));
                if (had) {
                    erased_all(model, index);
                }
                shapes(m[i], model);
                break;
            }
            case 6: {   // weak_multimap: one more value
                if (!live || values.size() >= MaxValues) {
                    break;
                }
                auto id = new_value();
                const size_t before = mm[i].size();
                auto it = mm[i].emplace(slots[k], id);
                purged |= before + 1 > mm[i].size();
                check(it->key == slots[k] && it->value.id == id);
                inserted(model_mm[i], index, id);
                shapes(mm[i], model_mm[i]);
                break;
            }
            case 7: {   // weak_multimap: one entry through an iterator, all by the object or a weak pointer
                auto& model = model_mm[i];
                if (!live) {
                    break;
                }
                auto e = model.entries.find(index);
                size_t had = e == model.entries.end() ? 0 : e->second.size();
                if ((arg & 48) == 16 && had) {
                    auto it = mm[i].find(slots[k]);
                    auto id = it->value.id;
                    mm[i].erase(it);
                    remove_value(model, index, id);
                    if (model.entries[index].empty()) {
                        erased_all(model, index);
                    }
                } else {
                    size_t n = (arg & 48) == 32 ? mm[i].erase(weak_of[index]) : mm[i].erase(slots[k]);
                    check(n == had);
                    if (had) {
                        erased_all(model, index);
                    }
                }
                shapes(mm[i], model);
                break;
            }
            case 8: {   // weak_set: insert
                if (!live) {
                    break;
                }
                auto& model = model_s[i];
                bool had = model.entries.count(index) != 0;
                const size_t before = s[i].size();
                auto [it, added] = s[i].insert(slots[k]);
                purged |= before + added > s[i].size();
                check(added == !had && *it == slots[k]);
                if (added) {
                    inserted(model, index, 0);
                }
                shapes(s[i], model);
                break;
            }
            case 9: {   // weak_set: erase
                auto& model = model_s[i];
                if (!live) {
                    break;
                }
                bool had = model.entries.count(index) != 0;
                size_t n;
                if ((arg & 48) == 16 && had) {
                    s[i].erase(s[i].find(slots[k]));
                    n = 1;
                } else {
                    n = (arg & 48) == 32 ? s[i].erase(weak_of[index]) : s[i].erase(slots[k]);
                }
                check(n == (had ? 1u : 0u));
                if (had) {
                    erased_all(model, index);
                }
                shapes(s[i], model);
                break;
            }
            case 10: {   // an erase by the weak pointer of an object of this input that was destroyed
                if (weak_of.empty()) {
                    break;
                }
                auto d = (uint32_t)((arg >> 1) % weak_of.size());
                if (!dead(d)) {
                    break;
                }
                // the key equals the keys of every destroyed object of its
                // address: it erases the entries of one of them (a weak_map)
                // or of all (a weak_multimap), the model's of those as many
                auto erase_equal = [&](Model& model, size_t n) {
                    size_t equal = 0;
                    for (auto& [e, ids] : model.entries) {
                        equal += dead(e) && weak_of[e] == weak_of[d] ? ids.size() : 0;
                    }
                    check(n <= equal);
                    for (auto it = model.entries.begin(); it != model.entries.end() && n;) {
                        if (dead(it->first) && weak_of[it->first] == weak_of[d]) {
                            auto& ids = it->second;
                            while (n && !ids.empty()) {
                                ids.pop_back();
                                --n;
                            }
                            if (ids.empty()) {
                                it = model.entries.erase(it);
                                continue;
                            }
                        }
                        ++it;
                    }
                };
                erase_equal(model_m[i], m[i].erase(weak_of[d]));
                erase_equal(model_mm[i], mm[i].erase(weak_of[d]));
                erase_equal(model_s[i], s[i].erase(weak_of[d]));
                break;
            }
            case 11: {   // sweep(): exactly the living objects' entries left
                auto& model = (arg & 6) == 0 ? model_m[i] : (arg & 6) == 2 ? model_mm[i] : model_s[i];
                if (!held) {
                    for (auto e : model.erased_alive) {
                        key_gone |= dead(e);   // its key comes, or came, and finds no entry
                    }
                    if ((arg & 6) == 2) {
                        for (auto& [e, ids] : model.entries) {
                            multi_dead |= dead(e) && ids.size() >= 2;
                        }
                    }
                }
                const bool was_held = held;
                const size_t size = (arg & 6) == 0 ? m[i].size() : (arg & 6) == 2 ? mm[i].size() : s[i].size();
                if (held && (arg & 8)) {   // the held cycle finished inside the sweep, past its first lookups
                    sweep_countdown = size / 4 + 18;
                    sweep_hook = &finish_in_sweep;
                    sweep_hook_of = this;
                }
                size_t before, after;
                if ((arg & 6) == 0) {
                    before = m[i].size();
                    after = before - m[i].sweep();
                    check(after == m[i].size());
                } else if ((arg & 6) == 2) {
                    before = mm[i].size();
                    after = before - mm[i].sweep();
                    check(after == mm[i].size());
                } else {
                    before = s[i].size();
                    after = before - s[i].sweep();
                    check(after == s[i].size());
                }
                sweep_hook = nullptr;
                // a walk: more entries erased than the keys sweep() looks
                // up first (a weak_map's or weak_set's, an entry a key)
                const bool walk = (arg & 6) != 2 && before - after > before / 4 + 17;
                walked |= walk;
                in_walk |= walk && was_held && !held;
                if (!held) {   // a held cycle has published nothing it will sweep
                    check(after == counts(*this, model).first);
                }
                break;
            }
            case 12:   // clear()
                if (++reshapes > MaxReshapes) {
                    break;
                }
                reshaped_kept |= any_kept();
                m[i].clear();
                model_m[i] = Model();
                check(m[i].empty());
                mm[i].clear();
                model_mm[i] = Model();
                s[i].clear();
                model_s[i] = Model();
                break;
            case 13:   // a move, or a swap
                if (++reshapes > MaxReshapes) {
                    break;
                }
                reshaped_kept |= any_kept();
                if (arg & 16) {
                    std::swap(m[0], m[1]);
                    std::swap(model_m[0], model_m[1]);
                    std::swap(mm[0], mm[1]);
                    std::swap(model_mm[0], model_mm[1]);
                    std::swap(s[0], s[1]);
                    std::swap(model_s[0], model_s[1]);
                } else {
                    const int j = 1 - i;
                    m[i] = std::move(m[j]);
                    model_m[i] = std::move(model_m[j]);
                    model_m[j] = Model();
                    check(m[j].empty());
                    mm[i] = Multi(std::move(mm[j]));
                    model_mm[i] = std::move(model_mm[j]);
                    model_mm[j] = Model();
                    check(mm[j].empty());
                    s[i] = std::move(s[j]);
                    model_s[i] = std::move(model_s[j]);
                    model_s[j] = Model();
                    check(s[j].empty());
                }
                break;
            case 14:   // the iteration
                walk(m[i], model_m[i]);
                walk(mm[i], model_mm[i]);
                walk(s[i], model_s[i]);
                break;
            case 15:   // a collection: the held cycle's end, or a whole cycle, young when bit 2 asks
                if (held || collections < MaxCollections) {
                    collections += !held;
                    collect(!(arg & 4));
                }
                break;
            case 16:   // the next cycle held at its flip
                if (!held && collections < MaxCollections) {
                    ++collections;
                    hold(!(arg & 4));
                }
                break;
            case 17:   // an insert and an erase of a held object, again and again: one watch at most
                if (!live) {
                    break;
                }
                for (int r = 0; r < 64 && values.size() < MaxValues; ++r) {
                    auto id = new_value();
                    bool had = model_m[i].entries.count(index) != 0;
                    if (!m[i].emplace(slots[k], id).second) {
                        value_destroyed[id % RingSize].store(1, std::memory_order_relaxed);
                    } else {
                        check(!had);
                        inserted(model_m[i], index, id);
                    }
                    check(m[i].erase(slots[k]) == 1);
                    erased_all(model_m[i], index);
                }
                shapes(m[i], model_m[i]);
                break;
            default:   // checks alone
                shapes(m[i], model_m[i]);
                shapes(mm[i], model_mm[i]);
                shapes(s[i], model_s[i]);
                break;
            }
        }

        // every slot let go of, the collections run, every container swept
        // empty; each value destroyed once
        void end() {
            ++reach.inputs;
            reach.purged += purged;
            reach.key_gone += key_gone;
            reach.again += again;
            reach.multi_dead += multi_dead;
            reach.walked += walked;
            reach.in_walk += in_walk;
            reach.kept_set += kept_set;
            reach.reshaped_kept += reshaped_kept;
            for (size_t k = 0; k < Slots; ++k) {
                slots[k] = nullptr;
                slot_object[k] = -1;
            }
            if (held) {
                collect(true);
            }
            for (int c = 0; c < 3; ++c) {
                collect(true);
            }
            size_t kept = 0;
            for (uint32_t index = 0; index < serial_of.size(); ++index) {
                kept += !dead(index);
            }
            for (int i = 0; i < 2; ++i) {
                m[i].sweep();
                mm[i].sweep();
                s[i].sweep();
                swept(model_m[i]);
                swept(model_mm[i]);
                swept(model_s[i]);
                if (kept == 0) {
                    check(m[i].empty() && mm[i].empty() && s[i].empty());
                }
                check(m[i].size() == counts(*this, model_m[i]).first);
                check(mm[i].size() == counts(*this, model_mm[i]).first);
                check(s[i].size() == counts(*this, model_s[i]).first);
                m[i].clear();
                mm[i].clear();
                s[i].clear();
            }
            for (auto id : values) {
                check(value_destroyed[id % RingSize].load(std::memory_order_relaxed) == 1);
            }
            if (kept == 0) {
                // every object of this input destroyed: its node published or
                // gone with a container the program let go of
                collect(true);
                collect(true);
                check(collector::get_statistics().expiry_watching <= base_watching);
            }
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    Harness h;
    for (size_t k = 0; k + 2 <= size; k += 2) {
        h.step(data[k], data[k + 1]);
    }
    h.end();
    return 0;
}
