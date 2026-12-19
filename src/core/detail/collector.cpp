//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/collector.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/config.h>
#include <sgcl/core/detail/array_base.h>
#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/diagnostics.h>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <sgcl/core/detail/expiry_list.h>
#include <sgcl/core/detail/expiry_node.h>
#include <sgcl/core/detail/heap.h>
#include <sgcl/core/detail/memory_counters.h>
#include <sgcl/core/detail/object_pool_allocator_base.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/states.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/detail/weak_cell.h>
#include <src/core/detail/collector.h>
#include <src/core/detail/child_pointers_debug.h>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <src/core/detail/collector_debug.h>   // IWYU pragma: keep (needed by the build with assertions, the library's portable, diagnostic, logging or shared variant)
#include <src/core/detail/counted_memory.h>
#include <src/core/detail/library_settings.h>
#include <src/core/detail/thread_id.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>   // IWYU pragma: keep (needed by the build with assertions, the library's portable, diagnostic, logging or shared variant)
#include <cstdlib>
#include <cstring>   // std::strcmp (the type statistics of the shared build)
#include <functional>
#include <iomanip>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <ios>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <mutex>
#include <ratio>
#include <sstream>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)
#include <thread>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::detail {
#if SGCL_LOG_PRINT_LEVEL >= 2
    // The cycles' time so far, for the line per cycle: the collector's
    // thread's alone, one per process, kept here so that no layout the
    // library and its programs share depends on the log level (DESIGN 571
    // point 4: a field of Collector before, which moved every field after
    // it in a program built at another level than the library)
    static double collector_log_total_time = 0;
#endif
    unsigned HelperBudget::default_ceiling() noexcept {
        if constexpr(settings::sweep_threads_max != 0) {
            return (unsigned)std::min<size_t>(settings::sweep_threads_max, MaxCeiling);
        } else {
            auto threads = std::thread::hardware_concurrency();
            return threads > 1 ? std::min(threads - 1, MaxCeiling) : 1;
        }
    }

    Collector::Collector() {
        if (!created()) {
            _created = true;
            _pool.count_releaser(&_releaser.in_flight);   // the releaser counts against the helpers' ceiling
            // The heap's range is read by the scan on the collector
            // thread: create it before that thread exists.
            Heap::instance();
            // The frames that set the heap up leave its base address
            // and values near it in the dead part of this stack; scanned
            // later, they would retain whatever lands on the first pages.
            _clear_frames_below();
            os::register_fork_handler();   // from here on a fork has a child without this thread (os.h: forked_child)
            // The collector is never destroyed (collector_instance), so
            // a program whose main thread never used the library is
            // terminated here at its exit; otherwise the main thread's
            // exit has done it already (thread.h: register_thread)
            std::atexit([] { Collector::terminate(); });
            std::thread([this]{_main_loop();}).detach();
        }
    }

    bool Collector::collect_young(bool wait) noexcept {
        if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
            os::fail_after_fork("a young collection requested");
        }
        std::unique_lock<std::mutex> lock(_mutex);
        if (_terminating) {
            return false;
        }
        auto generation = _report_generation;
        auto count = _young_collect_count.load(std::memory_order_relaxed);
        while (count < 2 && !_young_collect_count.compare_exchange_weak(count, 2, std::memory_order_release, std::memory_order_relaxed)) {
        }
        _wake();
        if (wait) {
            _cv_data_ready.wait(lock, [this, generation] {
                return _report_generation != generation || _terminating;
            });
            return _report_generation != generation;
        }
        return true;
    }

    void Collector::_collect_type_statistics() {
        // owned by a unique_ptr: UniqueLock, or Releasing on its way out of
        // it, either parity (types.h); read on this request only (DESIGN 1161)
        auto unique = [](Page* page, size_t index) {
            auto s = State(page->states()[index].load(std::memory_order_relaxed) & ~State::Parity);
            return s == State::UniqueLock || s == State::Releasing;
        };
        std::unordered_map<const std::type_info*, TypeStatistics> objects;
        std::unordered_map<const std::type_info*, TypeStatistics> buffers;
        for (auto page : _pages) {
            if (!page->is_used) {
                continue;
            }
            auto metadata = page->metadata;
            auto flags = page->flags();
            auto count = page->flags_count();
            if (metadata->is_array) {
                for (unsigned i = 0; i < count; ++i) {
                    auto live = flags[i].registered & flags[i].marked;
                    while (live) {
                        auto index = i * Page::FlagBitCount + std::countr_zero(live);
                        live &= live - 1;
                        auto array = (ArrayBase*)page->pointer_of(index);
                        auto element = array->metadata;
                        auto& entry = buffers[&element->type_info];
                        entry.type = &element->type_info;
                        entry.buffers = true;
                        entry.object_size = element->object_size;
                        ++entry.live_objects;
                        entry.unique_objects += unique(page, index);
                        entry.live_bytes += metadata->pool_allocated ? metadata->object_size : page->page_count * config::page_size;
                    }
                }
            } else {
                auto& entry = objects[&metadata->type_info];
                entry.type = &metadata->type_info;
                entry.buffers = false;
#if defined(SGCL_ASAN)
                entry.object_size = metadata->user_size;   // the type's size; its slot holds a redzone too (page_info.h: SlotSize)
#else
                entry.object_size = metadata->object_size;
#endif
                entry.pages += page->page_count;
                for (unsigned i = 0; i < count; ++i) {
                    auto live = flags[i].registered & flags[i].marked;
                    entry.live_objects += std::popcount(live);
                    for (; live; live &= live - 1) {
                        entry.unique_objects += unique(page, i * Page::FlagBitCount + std::countr_zero(live));
                    }
                }
#if defined(SGCL_ASAN)
                entry.live_bytes = entry.live_objects * entry.object_size;
#else
                entry.live_bytes = entry.live_objects * metadata->object_size;
#endif
            }
        }
        _type_statistics.clear();
        for (auto& [type, entry] : objects) {
            _type_statistics.push_back(entry);
        }
        for (auto& [type, entry] : buffers) {
            _type_statistics.push_back(entry);
        }
#if defined(SGCL_SAME_TYPE_BY_NAME)
        // The shared build (DESIGN 589): a type both the library and the
        // program make has a typeinfo in each image, a row of each above.
        // The rows of one type (same_type: the names, and no mark of
        // internal linkage) merge into one, the counts and bytes summed:
        // sorted by name, then each row joined to the one before it when
        // they are one type: types times log types, the types live (their
        // count in a test program: DESIGN 589)
        std::sort(_type_statistics.begin(), _type_statistics.end(), [](const TypeStatistics& a, const TypeStatistics& b) {
            return a.buffers != b.buffers ? a.buffers < b.buffers : std::strcmp(a.type->name(), b.type->name()) < 0;
        });
        size_t kept = 0;
        for (size_t i = 0; i < _type_statistics.size(); ++i) {
            auto& row = _type_statistics[i];
            if (kept && _type_statistics[kept - 1].buffers == row.buffers && same_type(*_type_statistics[kept - 1].type, *row.type)) {
                auto& one = _type_statistics[kept - 1];
                one.live_objects += row.live_objects;
                one.live_bytes += row.live_bytes;
                one.pages += row.pages;
                one.unique_objects += row.unique_objects;
            } else {
                _type_statistics[kept++] = row;
            }
        }
        _type_statistics.resize(kept);
#endif
        std::sort(_type_statistics.begin(), _type_statistics.end(), [](const TypeStatistics& a, const TypeStatistics& b) {
            return a.live_bytes != b.live_bytes ? a.live_bytes > b.live_bytes : a.live_objects > b.live_objects;
        });
    }

    void Collector::_register_threads() {
        auto thread = Thread::threads_data.exchange(nullptr, std::memory_order_acq_rel);
        while(thread) {
            auto next = thread->next;
            thread->next_registered = _registered_threads;
            _registered_threads = thread;
            thread = next;
        }
    }

    void Collector::_wait_barriers() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
            while (thread->in_barrier.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
        }
    }

    void Collector::_register_pages() {
        _thread_list.clear();
        size_t lists = 0;   // the threads with new pages
        for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
            _thread_list.push_back(thread);
            lists += thread->pages.load(std::memory_order_relaxed) != nullptr;
        }
        _thread_deleted.assign(_thread_list.size(), 0);
        unsigned workers = 0;
        if (_pool.forced() || lists > 1) {
            workers = _pool.workers(_last_new_pages, RegisterPagesThreshold);
            if (!_pool.forced()) {
                workers = (unsigned)std::min<size_t>(workers, lists - 1);   // a list a thread, this one's too
            }
        }
        auto results = _parallel_array_with<NewPages>(workers, _thread_list.size(), [this](size_t begin, size_t end) {
            NewPages found;
            for (auto i = begin; i < end; ++i) {
                auto thread = _thread_list[i];
                // is_deleted is the thread's last store (release), so
                // after seeing it every page it ever published is on
                // its list
                _thread_deleted[i] = thread->is_deleted.load(std::memory_order_acquire);
                _take_new_pages(thread->pages, found);
            }
            return found;
        });
        size_t added = 0;
        for (auto& found : results) {
            added += found.pages.size();
        }
        _pages.reserve(_pages.size() + added);
        for (auto& found : results) {
            _pages.insert(_pages.end(), found.pages.begin(), found.pages.end());
            _weak_pages.insert(_weak_pages.end(), found.weak.begin(), found.weak.end());
            _expiry_pages.insert(_expiry_pages.end(), found.expiry.begin(), found.expiry.end());
            _cell_block_pages.insert(_cell_block_pages.end(), found.cells.begin(), found.cells.end());
        }
        _last_new_pages = added;
        Thread::Data* prev = nullptr;
        for (size_t i = 0; i < _thread_list.size(); ++i) {
            auto thread = _thread_list[i];
            auto next = thread->next_registered;
            if (_thread_deleted[i]) {
                if (!prev) {
                    _registered_threads = next;
                } else {
                    prev->next_registered = next;
                }
                delete thread;
            } else {
                prev = thread;
            }
        }
        _thread_list.clear();
    }

    void Collector::_take_new_pages(std::atomic<Page*>& pages, NewPages& found) {
        auto page = pages.exchange(nullptr, std::memory_order_acq_rel);
        while(page) {
            auto next = page->next;
            found.pages.push_back(page);
            if (page->metadata->is_weak_cell) {
                found.weak.push_back(page);
            }
            if (page->metadata->is_cell_block) {
                found.cells.push_back(page);
            }
            if (page->metadata->is_expiry_node) {
                found.expiry.push_back(page);
            }
            page = next;
        }
    }

    size_t Collector::_register_page(Page* page) noexcept {
        size_t objects_created = 0;
        if (page->is_used) {
            if (page->state_updated.load(std::memory_order_relaxed)) {
                page->state_updated.exchange(false, std::memory_order_acq_rel);
                // The states of the other parity retired after this
                // sweep, and the current parity's after the next: a
                // state set between the flip and this store, of the
                // current parity, is right for this cycle, stale in the
                // next, and with nothing stored on the page since, the
                // next registration finds the flag down and would
                // retire nothing, so that the cycle after, the parity
                // come round, read it as current and kept a dead
                // object one full cycle too long (measured on the
                // stepper's gates: Stepping.AStateSetAfterTheFlip...)
                page->retire = 2;
            }
            if (page->object_created.load(std::memory_order_relaxed) && page->object_created.exchange(false, std::memory_order_acq_rel)) {
                auto states = page->states();
                auto flags = page->flags();
                auto count = page->flags_count();
                auto object_count = page->object_count;
                auto tail = object_count % Page::FlagBitCount;
                auto last_valid = tail ? (Page::Flag(1) << tail) - 1 : ~Page::Flag(0);
                auto after_flip_state = State(Page::reachable_state() | State::Fresh);
                bool listed = false;
                bool skipped = false;
                for (unsigned i = 0; i < count; ++i) {
                    auto& flag = flags[i];
                    auto unregistered = ~flag.registered;
                    if (i == count - 1) {
                        unregistered &= last_valid;
                    }
                    auto offset = i * Page::FlagBitCount;
                    auto registered = flag.registered;
                    // eight states per step (states.h), the groups
                    // without an unregistered slot skipped
                    for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                        auto group = (unregistered >> g) & 0xFF;
                        if (!group) {
                            continue;
                        }
                        auto w = States8::load(states + offset + g);
                        auto created = States8::created(w) & group;
                        auto after_flip = States8::equal(w, after_flip_state) & created;
                        auto fresh = created & ~after_flip;
                        skipped |= after_flip != 0;
                        registered |= Page::Flag(fresh) << g;
                        // The roots by state among them, UniqueLock and
                        // Releasing (types.h) of either parity, queued
                        // for the marking here and now: a release in
                        // flight, its epoch read before the flip, stores
                        // the old parity next, which no pass takes for a
                        // root, and read again later the slot would say
                        // nothing; queued, the object is marked, and a
                        // marked object is not swept.
                        auto roots = (States8::unique_lock(w) | States8::releasing(w)) & fresh;
                        if (roots) {
                            flag.reachable |= Page::Flag(roots) << g;   // the flags cleared before this pass (_register_objects)
                            listed = true;
                        }
                        objects_created += std::popcount(fresh);
                    }
                    flag.registered = registered;
                }
                if (listed) {
                    page->reachable = Page::Listed;   // on the list once the pass is over (_register_objects): the pass runs on the pool
                }
                if (skipped) {
                    page->object_created.store(true, std::memory_order_release);
                }
                if (objects_created) {
                    page->unmarked = true;
                }
            }
        }
        return objects_created;
    }

    size_t Collector::_register_objects() noexcept {
        auto full = _full;
        // A young cycle looks only at the pages a mutator touched since
        // the last one (object_created, state_updated: their headers
        // say), picked out here so that the pool gets as many as there
        // are; a full cycle clears the marks of every page.
        auto& pages = full ? _pages : _mutated_pages;
        if (!full) {
            _mutated_pages.clear();
            for (auto page : _pages) {
                if (page->object_created.load(std::memory_order_relaxed) || page->state_updated.load(std::memory_order_relaxed)) {
                    _mutated_pages.push_back(page);
                }
            }
        }
        auto counts = _parallel_array<size_t>(pages.size(), [this, full, &pages](size_t begin, size_t end) {
            std::atomic_thread_fence(std::memory_order_acquire);
            size_t created = 0;
            for (auto i = begin; i < end; ++i) {
                auto page = pages[i];
                page->clear_flags(full);   // before the registration, which queues the roots by state in the reachable bits
                created += _register_page(page);
                if (full) {
                    page->unmarked = true;   // every registered slot is unmarked now
                }
            }
            return created;
        });
        size_t created = 0;
        for (auto c : counts) {
            created += c;
        }
        // the pages with roots by state queued by the registration, on
        // the list for the marking (_register_page marks them Listed)
        for (auto page : pages) {
            if (page->reachable == Page::Listed) {
                _reachable_pages.push_back(page);
            }
        }
        return created;
    }

    void Collector::_update_hazard_pointers() {
        _hazard_pointers.clear();
        auto thread = _registered_threads;
        while(thread) {
            auto pointer = thread->hazard_pointer.load(std::memory_order_acquire);
            if (pointer) {
                _hazard_pointers.emplace_back((uintptr_t)pointer);
            }
            thread = thread->next_registered;
        }
    }

    void Collector::_mark_hazard_pointers() noexcept {
        for (auto p : _hazard_pointers) {
#ifdef SGCL_TRACE_STACK
            if (_mark_pointer((const void*)p)) {
                std::fprintf(stderr, "[hazard] %p\n", (void*)p);
            }
#else
            _mark_pointer((const void*)p);
#endif
        }
    }

    void Collector::_mark_stack_roots() noexcept {
        _stack_segments.clear();
        _scanned_threads.clear();
        size_t bytes = 0;
        for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
            // a thread of the collector (thread.h: collector_owned) is never
            // a source of roots: it holds none at the scan (DESIGN 563, 576)
            if (thread->is_deleted.load(std::memory_order_acquire) || thread->collector_owned) {
                continue;
            }
            thread->stack_scan.store(true, std::memory_order_seq_cst);
            if (thread->exiting.load(std::memory_order_seq_cst)) {
                thread->stack_scan.store(false, std::memory_order_release);
                continue;
            }
            _scanned_threads.push_back(thread);
            if constexpr(config::stack_sp != 0) {
                // A record of this cycle: the thread sampled its stack
                // pointer after it read the flip (heap.h: record_stack),
                // so the frames to scan are the ones above the sample;
                // the pages between it and the top are the stack's, in
                // use or not, and read without asking which. Nothing
                // below the sample: it was taken inside an out-of-line
                // function the allocator called, so every live frame
                // above it is calling and keeps nothing in a red zone
                // (and a tracked_ptr's function is never a leaf: its
                // barrier calls out of line, os::escape pins the word in
                // the frame). A record outside the stack (an alternate
                // signal stack, a fiber's) takes the full query.
                // Or a thread blocked in the library (park.h: park_call,
                // DESIGN 598): its pointer published before it blocked,
                // in this cycle or an earlier one, the frames below it
                // dead; one that wakes under the scan runs barriers of
                // the new epoch (heap.cpp: park_call)
                const auto recorded = thread->stack_record.epoch.load(std::memory_order_acquire);
                if (recorded == StackParked || ((recorded ^ Heap::globals.stack_epoch.load(std::memory_order_relaxed)) & settings::stack_sp_tag_mask) == 0) {
                    auto sp = thread->stack_record.sp.load(std::memory_order_relaxed);
                    if (sp >= thread->stack_begin && sp < thread->stack_end) {
#if !defined(NDEBUG) || defined(SGCL_CHECK_STACK_SP)
                        _check_stack_sp(thread, sp);
#endif
                        bytes += _stack_segments_from(sp, thread->stack_end);
                        _stack_sp_hits.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                    _stack_sp_outside.fetch_add(1, std::memory_order_relaxed);
                }
                _stack_sp_misses.fetch_add(1, std::memory_order_relaxed);
            }
            bytes += _stack_segments_of(thread->stack_begin, thread->stack_end);
        }
        _scanned_stack_bytes = bytes;   // the statistics' stack_bytes, with _scanned_threads the registered_threads (DESIGN 1161)
        auto workers = _pool.workers(bytes, config::stack_scan_threshold, true);
        if (!workers) {
            for (auto& segment : _stack_segments) {
                _scan_words(segment.begin, segment.end);
            }
        } else {
            std::vector<std::vector<const void*>> found(workers + 1);
            auto run = _stack_segments.size() / (workers + 1);
            std::function<void(unsigned)> fn = [&](unsigned w) {
                _collect_words(w * run, (w + 1) * run, found[w]);
            };
            _parallel_stack_scans.fetch_add(1, std::memory_order_relaxed);
            _pool.start(workers, &fn);
            _collect_words(workers * run, _stack_segments.size(), found[workers]);
            _pool.wait();
            for (auto& words : found) {
                for (auto word : words) {
                    _mark_conservative<false>(word, _markers[0]);
                }
            }
        }
        for (auto thread : _scanned_threads) {
            // What the thread did up to its last barrier or allocation is
            // before this scan, and so before the sweep that destroys what
            // the scan no longer found: the order the stack read gives,
            // which the thread sanitizer does not see (the read is not
            // instrumented, the fences are not modelled). Nothing outside
            // a TSan build (os.h).
            SGCL_TSAN_ACQUIRE(&thread->in_barrier);
            thread->stack_scan.store(false, std::memory_order_release);
        }
    }

    size_t Collector::_stack_segments_of(uintptr_t begin, uintptr_t end) noexcept {
        begin = (begin + sizeof(uintptr_t) - 1) & ~(uintptr_t)(sizeof(uintptr_t) - 1);
        end &= ~(uintptr_t)(sizeof(uintptr_t) - 1);
        if (begin >= end) {
            return 0;
        }
        size_t bytes = 0;
        auto add = [&](uintptr_t from, uintptr_t to) {
            bytes += to - from;
            for (; from < to; from += config::stack_scan_segment) {
                _stack_segments.push_back({from, std::min(to, from + config::stack_scan_segment)});
            }
        };
        auto page = os::touched_pages((void*)begin, end - begin, _touched_pages);
#ifdef SGCL_TRACE_STACK
        size_t touched = 0;
        for (auto t : _touched_pages) touched += t != 0;
        std::fprintf(stderr, "[scan] stack %p..%p page %zu touched %zu of %zu\n", (void*)begin, (void*)end, page, touched, _touched_pages.size());
#endif
        if (!page) {
            add(begin, end);
            return bytes;
        }
        auto first = begin & ~(page - 1);
        size_t i = 0;
        while (i < _touched_pages.size()) {
            if (!_touched_pages[i]) {
                ++i;
                continue;
            }
            auto j = i;
            while (j < _touched_pages.size() && _touched_pages[j]) {
                ++j;
            }
            add(std::max(begin, first + i * page), std::min(end, first + j * page));
            i = j;
        }
        return bytes;
    }

    size_t Collector::_stack_segments_from(uintptr_t begin, uintptr_t end) noexcept {
        begin &= ~(uintptr_t)(sizeof(uintptr_t) - 1);
        end &= ~(uintptr_t)(sizeof(uintptr_t) - 1);
        if (begin >= end) {
            return 0;
        }
        for (auto from = begin; from < end; from += config::stack_scan_segment) {
            _stack_segments.push_back({from, std::min(end, from + config::stack_scan_segment)});
        }
        return end - begin;
    }

#if (!defined(NDEBUG) || defined(SGCL_CHECK_STACK_SP))
    void Collector::_check_stack_sp(Thread::Data* thread, uintptr_t sp) noexcept {
        std::vector<unsigned char> touched;
        auto page = os::touched_pages((void*)thread->stack_begin, thread->stack_end - thread->stack_begin, touched);
        if (!page) {
            return;
        }
        auto first = thread->stack_begin & ~(page - 1);
        size_t i = 0;
        while (i < touched.size() && !touched[i]) {
            ++i;
        }
        auto lowest = first + i * page;
        if ((sp & ~(page - 1)) < lowest) {
            if (_stack_sp_below_used.fetch_add(1, std::memory_order_relaxed) == 0) {
                std::fprintf(stderr, "[sgcl] check: a recorded stack pointer %p below the lowest used page %p of the stack %p..%p\n",
                    (void*)sp, (void*)lowest, (void*)thread->stack_begin, (void*)thread->stack_end);
            }
        }
    }
#endif

    void Collector::_collect_words(size_t first, size_t last, std::vector<const void*>& found) noexcept {
        for (auto i = first; i < last; ++i) {
            os::scan_heap_words(_stack_segments[i].begin, _stack_segments[i].end, Heap::base(), Heap::size(), [&](uintptr_t word) {
                if (Heap::page_of_checked((const void*)word)) {
                    found.push_back((const void*)word);
                }
            });
        }
    }

#if SGCL_DIAGNOSTICS
    void Collector::_check_removed_offsets(ChildPointers& childs, void* ptr) noexcept {
        if (childs.debug->warned.load(std::memory_order_relaxed)) {
            return;
        }
        for (size_t w = 0; w < childs.debug->removed.size(); ++w) {
            auto bits = childs.debug->removed[w].load(std::memory_order_relaxed);
            while (bits) {
                auto offset = w * 64 + std::countr_zero(bits);
                bits &= bits - 1;
                auto word = (const void*)os::load_word((RawPointer*)ptr + offset);
                auto page = Heap::page_of_checked(word);
                if (!page || page->is_root_holder || !_is_registered(page, word)) {   // a root holder (the cells of the root_ptrs) is data to name: a root_ptr inside a managed object
                    continue;
                }
                auto start = page->pointer_of(page->index_of(word));
                if (start == ptr || (word != start && page->is_array) || _held_by(childs, ptr, start) || _ends_held(childs, ptr, word) || _destroyed_element(childs, ptr)) {
                    continue;
                }
                // the word and the owners were read at different moments:
                // a holder rewritten or destroyed meanwhile (a slice
                // assigned, or gone from a container's slot) showed a raw
                // word of before beside owners of after. Reported only
                // when the word is still the one read
                std::atomic_thread_fence(std::memory_order_acquire);
                if ((const void*)os::load_word((RawPointer*)ptr + offset) != word) {
                    continue;
                }
                childs.debug->warned.store(true, std::memory_order_relaxed);
                std::fprintf(stderr, "[sgcl] type %s: the word at byte offset %zu was classified as data but holds a pointer to a managed object; a tracked_ptr sharing storage with data is not supported\n", childs.type.name(), offset * sizeof(RawPointer));
                _describe_removed_word(ptr, word, page, start);
                return;
            }
        }
    }

    void Collector::_describe_removed_word(void* ptr, const void* word, Page* page, const void* start) noexcept {
        auto holder = Heap::page_of_checked(ptr);
        unsigned state = 0, registered = 0, marked = 0;
        if (holder) {
            auto i = holder->index_of(ptr);
            state = (unsigned)holder->states()[i].load(std::memory_order_relaxed);
            registered = (holder->flags()[Page::flag_index_of(i)].registered & Page::flag_mask_of(i)) != 0;
            marked = (holder->flags()[Page::flag_index_of(i)].marked & Page::flag_mask_of(i)) != 0;
        }
        auto index = page->index_of(word);
        std::fprintf(stderr, "[sgcl]   word 0x%zx in the object at %p (state 0x%x, registered %u, marked %u); target %s at %p, slot %u, byte %zu of %zu (state 0x%x); %s cycle, epoch %u, %s; heap [0x%zx, 0x%zx)\n",
                     (size_t)(uintptr_t)word, ptr, state, registered, marked, page->metadata->type_info.name(), start, index,
                     (size_t)((const char*)word - (const char*)start), (size_t)page->object_size,
                     (unsigned)page->states()[index].load(std::memory_order_relaxed),
                     _full ? "full" : "young", (unsigned)_epoch, collector_debug_phase.load(std::memory_order_relaxed),
                     (size_t)Heap::base(), (size_t)(Heap::base() + Heap::size()));
    }

    bool Collector::_ends_held(ChildPointers& childs, void* ptr, const void* word) noexcept {
        auto last = (const char*)word - 1;
        auto page = Heap::page_of_checked(last);
        if (!page || page->is_root_holder) {
            return false;
        }
        auto index = page->index_of(last);
        if (index >= page->object_count) {
            return false;
        }
        return _held_by(childs, ptr, page->pointer_of(index));
    }

    // An element of a buffer whose tracked words are all null: destroyed in
    // its slot (its tracked members nulled by their destructors) or never
    // made there; its raw words are what the element held before, which
    // nothing reads. An element type with no tracked word left in its map
    // is not taken for one.
    bool Collector::_destroyed_element(ChildPointers& childs, void* ptr) noexcept {
        auto holder = Heap::page_of_checked(ptr);
        if (!holder || !holder->is_array) {
            return false;
        }
        bool any = false;
        for (size_t w = 0; w < childs.map.size(); ++w) {
            auto bits = childs.word(w);
            while (bits) {
                auto offset = w * 64 + std::countr_zero(bits);
                bits &= bits - 1;
                if (os::load_word((RawPointer*)ptr + offset)) {
                    return false;
                }
                any = true;
            }
        }
        return any;
    }

    bool Collector::_held_by(ChildPointers& childs, void* ptr, const void* target) noexcept {
        for (size_t w = 0; w < childs.map.size(); ++w) {
            auto bits = childs.word(w);
            while (bits) {
                auto offset = w * 64 + std::countr_zero(bits);
                bits &= bits - 1;
                auto word = (const void*)os::load_word((RawPointer*)ptr + offset);
                auto page = Heap::page_of_checked(word);
                if (page && !page->is_root_holder) {
                    auto index = page->index_of(word);
                    if (index < page->object_count && page->pointer_of(index) == target) {
                        return true;
                    }
                }
            }
        }
        return false;
    }
#endif

    void Collector::_release_cell_blocks() noexcept {
        std::atomic_thread_fence(std::memory_order_acquire);
        for (auto page : _cell_block_pages) {
            if (!page->is_used) {
                continue;
            }
            auto states = page->states();
            auto flags = page->flags();
            auto count = page->flags_count();
            for (unsigned i = 0; i < count; ++i) {
                auto& flag = flags[i];
                auto offset = i * Page::FlagBitCount;
                for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                    auto group = (flag.registered >> g) & 0xFF;
                    if (!group) {
                        continue;
                    }
                    auto released = States8::equal(States8::load(states + offset + g), State::UniqueReleased) & group;
                    if (released) {
                        // the cells are read after the state: the owner
                        // nulled the last cell it took (a relaxed store)
                        // and released the block after it (a release
                        // store, page.h), and a fence before the loads
                        // orders nothing; without this one an arm64 core
                        // may load a cell before the state and see the
                        // cell just taken still free, its own address
                        std::atomic_thread_fence(std::memory_order_acquire);
                    }
                    while (released) {
                        auto index = offset + g + std::countr_zero(released);
                        released &= released - 1;
                        auto block = (CellBlock*)page->pointer_of(index);
                        if (block->all_free()) {
#if defined(SGCL_TSAN)
                            for (auto& s : block->slots) {
                                SGCL_TSAN_ACQUIRE(&s);   // every cell freed by a release store, read hidden: as in _mark_childs
                            }
#endif
                            states[index].store(State::Destroyed, std::memory_order_relaxed);
                            flag.marked &= ~(Page::Flag(1) << (index - offset));
                        }
                    }
                }
            }
        }
    }

    size_t Collector::_count_root_cells() noexcept {
        size_t cells = 0;
        for (auto page : _cell_block_pages) {
            if (!page->is_used) {
                continue;
            }
            auto states = page->states();
            unsigned count = page->object_count;
            for (unsigned i = 0; i < count; i += 8) {   // eight states a load (states.h); the states' bytes padded to eight (page_info.h)
                auto valid = count - i >= 8 ? 0xFFu : (1u << (count - i)) - 1;
                auto blocks = ~States8::free(States8::load(states + i)) & valid;
                for (; blocks; blocks &= blocks - 1) {
                    auto block = (const CellBlock*)page->pointer_of(i + std::countr_zero(blocks));
                    for (auto& slot : block->slots) {
                        cells += !CellBlock::is_free(&slot);
                    }
                }
            }
        }
        return cells;
    }

    size_t Collector::_count_weak_cells() noexcept {
        size_t cells = 0;
        for (auto page : _weak_count_pages()) {
            if (!page->is_used) {
                continue;
            }
            auto states = page->states();
            unsigned count = page->object_count;
            for (unsigned i = 0; i < count; i += 8) {   // eight states a load (states.h); the states' bytes padded to eight (page_info.h)
                auto valid = count - i >= 8 ? 0xFFu : (1u << (count - i)) - 1;
                cells += std::popcount(~States8::free(States8::load(states + i)) & valid);
            }
        }
        return cells;
    }

    size_t Collector::_collect_dirty_pages() noexcept {
        _dirty_pages.clear();
        _dirty_marks.clear();
        size_t objects = 0;
        for (auto page : _pages) {
            if (page->is_used && page->dirty_since(_epoch)) {
#ifdef SGCL_TRACE_STACK
                std::fprintf(stderr, "[dirty] page %p epoch %u\n", (void*)page->data, _epoch);
#endif
                _dirty_pages.push_back({page, _dirty_marks.size()});
                auto flags = page->flags();
                auto count = page->flags_count();
                for (unsigned i = 0; i < count; ++i) {
                    auto marked = flags[i].registered & flags[i].marked;
                    _dirty_marks.push_back(marked);
                    objects += std::popcount(marked);
                }
            }
        }
        return objects;
    }

    void Collector::_trace_dirty_page(const DirtyPage& dirty, Marker& m) noexcept {
        auto page = dirty.page;
        auto is_array = page->is_array;
        auto count = page->flags_count();
        auto marked = _dirty_marks.data() + dirty.first;   // the marks before the pass (_collect_dirty_pages)
        for (unsigned i = 0; i < count; ++i) {
            auto old = marked[i];
            auto offset = i * Page::FlagBitCount;
            while (old) {
                auto index = offset + std::countr_zero(old);
                old &= old - 1;
                _trace<true>(page, page->pointer_of(index), is_array, m);
                _drain(m);
            }
        }
    }

    void Collector::_mark_reachable() noexcept {
        auto workers = _mark_workers;
        if (_markers.size() < workers + 1) {
            _markers.resize(workers + 1);
        }
        // the objects the helpers marked so far this cycle (Marker::live
        // counts every object a thread marks first): a pass counts as
        // parallel only when a helper marked one in it (parallel_mark_runs)
        auto helpers_marked = [&] {
            size_t n = 0;
            for (unsigned w = 1; w <= workers; ++w) {
                n += _markers[w].live;
            }
            return n;
        };
        const size_t helpers_before = helpers_marked();
        for (size_t i = 0; i < _markers.size(); ++i) {
            _markers[i].id = (uint8_t)(i + 1);   // never 0 (unlisted) or Listed
        }
        auto& q = _mark_queue;
        q.shared.clear();
        q.shared_pages.clear();
        q.next_page.store(0, std::memory_order_relaxed);
        q.next_dirty.store(0, std::memory_order_relaxed);
        q.idle.store(0, std::memory_order_relaxed);
        q.total = workers + 1;
        q.done = false;
        std::function<void(unsigned)> fn = [this](unsigned w) {
            _mark_work(_markers[w + 1]);
        };
#ifdef SGCL_MARK_STATS
        mark_spills.store(0); mark_takes.store(0); mark_parks.store(0);
        auto t0 = std::chrono::steady_clock::now();
#endif
        _pool.start(workers, &fn);
        _mark_work(_markers[0]);
        _pool.wait();
        if (helpers_marked() != helpers_before) {
            _parallel_mark_runs.fetch_add(1, std::memory_order_relaxed);
        }
        _reachable_pages.clear();   // every listed page dealt (_mark_page lowers its flag)
        _dirty_pages.clear();
#ifdef SGCL_MARK_STATS
        auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr, "[mark] workers %u pages %zu spills %zu takes %zu parks %zu time %.2fms live:", workers, _reachable_pages.size(), mark_spills.load(), mark_takes.load(), mark_parks.load(), ms);
        for (auto& m : _markers) std::fprintf(stderr, " %zu", m.live);
        {
            size_t vb = 0, vs = 0, pv = 0, ps = 0, ls = 0;
            for (auto& m : _markers) { vb += m.via_bits; vs += m.via_stack; pv += m.page_visits; ps += m.passes; ls += m.listed; m.via_bits = m.via_stack = m.page_visits = m.passes = m.listed = 0; }
            std::fprintf(stderr, " | bits %zu stack %zu page_visits %zu passes %zu listed %zu", vb, vs, pv, ps, ls);
        }
        std::fprintf(stderr, "\n");
#endif
    }

    void Collector::_mark_work(Marker& m) noexcept {
        auto& q = _mark_queue;
        for (;;) {
            auto d = q.next_dirty.fetch_add(1, std::memory_order_relaxed);
            if (d < _dirty_pages.size()) {
                _trace_dirty_page(_dirty_pages[d], m);
                _work_local(m);
                continue;
            }
            auto i = q.next_page.fetch_add(1, std::memory_order_relaxed);
            if (i < _reachable_pages.size()) {
                _mark_page(m, _reachable_pages[i]);
                _work_local(m);
                continue;
            }
            if (!_take_shared(m)) {
                return;
            }
            _work_local(m);
        }
    }

    void Collector::_work_local(Marker& m) noexcept {
        for (;;) {
            if (!m.pages.empty()) {
                if (m.pages.size() >= 2 && _mark_queue.idle.load(std::memory_order_relaxed)) {
                    _spill(m);
                }
                auto page = m.pages.back();
                m.pages.pop_back();
                _mark_page(m, page);
                continue;
            }
            if (m.work.empty()) {
                return;
            }
            _drain(m);
        }
    }

    void Collector::_mark_page(Marker& m, Page* page) noexcept {
        auto flags = page->flags();
        auto count = page->flags_count();
        const bool is_array = page->is_array;
        const bool childless = _childless(page);
        m.current = page;
        std::atomic_ref<uint8_t>(page->reachable).store(m.id, std::memory_order_relaxed);   // a dealt page is Listed until here
#ifdef SGCL_MARK_STATS
        ++m.page_visits;
#endif
        {
            bool any;
            do {
                any = false;
#ifdef SGCL_MARK_STATS
                ++m.passes;
#endif
                for (unsigned i = 0; i < count; ++i) {
                    // the word again until it has no bit: a child of a
                    // traced object in the same word is taken at once
                    for (;;) {
                        auto bits = flags[i].reachable;
                        if (!bits) {
                            break;
                        }
                        flags[i].reachable = 0;
                        any = true;
                        std::atomic_ref<Page::Flag> marked(flags[i].marked);
                        auto offset = i * Page::FlagBitCount;
                        // a second cursor PrefetchAhead bits ahead prefetches its object
                        auto ahead = bits;
                        for (unsigned k = 0; k < PrefetchAhead && ahead; ++k) {
                            ahead &= ahead - 1;
                        }
                        for (auto b = bits; b; b &= b - 1) {
                            if (ahead && !childless) {
                                __builtin_prefetch(page->pointer_of(offset + std::countr_zero(ahead)));
                                ahead &= ahead - 1;
                            }
                            auto mask = b & -b;
                            if (marked.load(std::memory_order_relaxed) & mask) {
                                continue;
                            }
                            if (marked.fetch_or(mask, std::memory_order_relaxed) & mask) {
                                continue;
                            }
                            auto ptr = page->pointer_of(offset + std::countr_zero(b));
                            _found(m, ptr);
                            if (!childless) {
                                _trace<true>(page, ptr, is_array, m);
                            }
                        }
                    }
                }
            } while (any);
        }
        // let go of: the next thread to reach an object on it claims it
        // (the release orders the cleared words before its claim)
        std::atomic_ref<uint8_t>(page->reachable).store(0, std::memory_order_release);
        m.current = nullptr;
        _drain(m);
    }

    void Collector::_drain(Marker& m) noexcept {
        auto& q = _mark_queue;
        if constexpr(PrefetchWindow == 0) {
            while (!m.work.empty()) {
                auto item = m.work.back();
                m.work.pop_back();
                m.current = item.page;
                _trace<true>(item.page, item.ptr, item.page->is_array, m);
                if (m.work.size() >= 2 && q.idle.load(std::memory_order_relaxed)) {
                    _spill(m);
                }
            }
            return;
        } else {
            MarkItem window[PrefetchWindow];
            unsigned in = 0;    // items put in
            unsigned out = 0;   // items taken out
            for (;;) {
                // fill: pop while the window has room
                while (in - out < PrefetchWindow && !m.work.empty()) {
                    auto popped = m.work.back();
                    m.work.pop_back();
                    if (_is_chunk(popped)) {
                        // a chunk of a large array, traced as it comes off
                        // the stack: through the window, PrefetchWindow
                        // chunks would push their children at once
                        m.current = popped.page;
                        _trace<true>(popped.page, popped.ptr, true, m);
                        continue;
                    }
                    auto& slot = window[in & (PrefetchWindow - 1)];
                    slot = popped;
                    __builtin_prefetch(slot.ptr);
                    ++in;
                }
                if (in == out) {
                    return;
                }
                auto& item = window[out & (PrefetchWindow - 1)];
                ++out;
                m.current = item.page;   // a child on it claims the page unless a thread holds it (_mark_slot)
                _trace<true>(item.page, item.ptr, item.page->is_array, m);
                if (m.work.size() >= 2 && q.idle.load(std::memory_order_relaxed)) {
                    _spill(m);
                }
            }
        }
    }

    void Collector::_spill(Marker& m) noexcept {
        auto& q = _mark_queue;
        auto half = m.work.begin() + m.work.size() / 2;
        {
            std::lock_guard<std::mutex> lock(q.mutex);
            q.shared.insert(q.shared.end(), m.work.begin(), half);
            if (m.pages.size() >= 2) {
                auto half_pages = m.pages.begin() + m.pages.size() / 2;
                // Listed from here on, as a dealt page is: the byte
                // still named this thread, and a child found on the
                // page later (m.current is the page of any item drained,
                // and the page may come up again) took the bit path,
                // a plain store to a word the taker was clearing with
                // plain stores of its own; a bit lost that way left a
                // reachable object unmarked (measured: a tree of a
                // million nodes under eight helpers lost some in most
                // runs). With Listed the finder's check fails and the
                // object goes on its stack, marked with the fetch_or.
                for (auto it = m.pages.begin(); it != half_pages; ++it) {
                    std::atomic_ref<uint8_t>((*it)->reachable).store(Page::Listed, std::memory_order_relaxed);
                }
                q.shared_pages.insert(q.shared_pages.end(), m.pages.begin(), half_pages);
                m.pages.erase(m.pages.begin(), half_pages);
            }
        }
        m.work.erase(m.work.begin(), half);
        q.cv.notify_all();
#ifdef SGCL_MARK_STATS
        mark_spills.fetch_add(1, std::memory_order_relaxed);
#endif
    }

    bool Collector::_take_shared(Marker& m) noexcept {
        auto& q = _mark_queue;
        std::unique_lock<std::mutex> lock(q.mutex);
        for (;;) {
            if (!q.shared_pages.empty()) {
                auto n = std::max<size_t>(1, q.shared_pages.size() / q.total);
                m.pages.insert(m.pages.end(), q.shared_pages.end() - n, q.shared_pages.end());
                q.shared_pages.resize(q.shared_pages.size() - n);
#ifdef SGCL_MARK_STATS
                mark_takes.fetch_add(1, std::memory_order_relaxed);
#endif
                return true;
            }
            if (!q.shared.empty()) {
                auto n = std::max<size_t>(1, q.shared.size() / q.total);
                m.work.insert(m.work.end(), q.shared.end() - n, q.shared.end());
                q.shared.resize(q.shared.size() - n);
#ifdef SGCL_MARK_STATS
                mark_takes.fetch_add(1, std::memory_order_relaxed);
#endif
                return true;
            }
            if (q.idle.fetch_add(1, std::memory_order_relaxed) + 1 == q.total) {
                q.done = true;
                lock.unlock();
                q.cv.notify_all();
                return false;
            }
#ifdef SGCL_MARK_STATS
            mark_parks.fetch_add(1, std::memory_order_relaxed);
#endif
            q.cv.wait(lock, [&q] { return !q.shared.empty() || !q.shared_pages.empty() || q.done; });
            if (q.done) {
                return false;
            }
            q.idle.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    void Collector::_retire_states() noexcept {
        auto stale = State(Page::reachable_state() ^ State::Parity);
        // the pages to retire on, picked out by their headers, so that
        // the pool is asked for as many as there are
        _retire_pages.clear();
        for (auto page : _pages) {
            if (page->retire) {
                --page->retire;
                if (page->is_used) {
                    _retire_pages.push_back(page);
                }
            }
        }
        _parallel_array<int>(_retire_pages.size(), [this, stale](size_t begin, size_t end) {
            std::atomic_thread_fence(std::memory_order_acquire);
            for (auto i = begin; i < end; ++i) {
                auto page = _retire_pages[i];
                auto states = page->states();
                auto flags = page->flags();
                auto count = page->flags_count();
                for (unsigned w = 0; w < count; ++w) {
                    auto registered = flags[w].registered;
                    auto offset = w * Page::FlagBitCount;
                    for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                        auto group = (registered >> g) & 0xFF;
                        if (!group) {
                            continue;
                        }
                        std::atomic_ref<uint64_t> word(*reinterpret_cast<uint64_t*>(states + offset + g));
                        auto v = States8::load(states + offset + g);
                        for (;;) {
                            auto old = States8::equal(v, stale, State::Fresh) & group;
                            if (!old) {
                                break;
                            }
                            uint64_t desired = v;
                            for (auto bits = old; bits; bits &= bits - 1) {
                                desired &= ~(uint64_t(0xFF) << (8 * std::countr_zero(bits)));   // Used
                            }
                            if (word.compare_exchange_weak(v, desired, std::memory_order_relaxed, std::memory_order_relaxed)) {
                                break;
                            }
                        }
                    }
                }
            }
            return 0;
        });
    }

    size_t Collector::_register_late_page(Page* page, State current, std::vector<Page*>& unreachable) noexcept {
        if (!page->is_used || !page->object_created.load(std::memory_order_acquire)) {
            return 0;
        }
        auto states = page->states();
        auto flags = page->flags();
        auto count = page->flags_count();
        auto object_count = page->object_count;
        auto tail = object_count % Page::FlagBitCount;
        auto last_valid = tail ? (Page::Flag(1) << tail) - 1 : ~Page::Flag(0);
        bool late = false;
        for (unsigned i = 0; i < count; ++i) {
            auto& flag = flags[i];
            auto unregistered = ~flag.registered;
            if (i == count - 1) {
                unregistered &= last_valid;
            }
            auto offset = i * Page::FlagBitCount;
            for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                auto group = (unregistered >> g) & 0xFF;
                if (!group) {
                    continue;
                }
                auto w = States8::load(states + offset + g);
                auto found = States8::equal(w, current) & group;
                if (found) {
                    flag.registered |= Page::Flag(found) << g;
                    late = true;
                }
            }
        }
        if (late) {
            page->state_updated.store(true, std::memory_order_release);
            page->unmarked = true;
            if (!page->unreachable) {
                page->unreachable = true;
                unreachable.push_back(page);
            }
        }
        return 1;
    }

    void Collector::_append(std::vector<Page*>& into, std::vector<Page*>&& from) {
        if (into.empty()) {
            into.swap(from);
        } else {
            into.insert(into.end(), from.begin(), from.end());
        }
    }

    void Collector::_merge(SweepResult& into, SweepResult&& from) {
        into.removed += from.removed;
        _append(into.freed, std::move(from.freed));
        _append(into.partial, std::move(from.partial));
        _append(into.carried, std::move(from.carried));
    }

    namespace {
        // The slots of a pool page unused since its bitmap was last
        // rebuilt: the ones the sweeps freed and, for a page its owner let
        // go at its thread's exit, the ones it never handed out (page.h:
        // unissued, DESIGN 602). Read only of a page found not owned (the
        // acquire load of `owned` orders the owner's store of `unissued`)
        SGCL_INLINE_HOT uint32_t unused_slots(const Page* page) noexcept {
            return page->unused_counter_gc + page->unissued.load(std::memory_order_relaxed);
        }
    }

    void Collector::_check_release(Page* page, SweepResult& result) noexcept {
        if (!page->unused_occur.load(std::memory_order_acquire)) {
            return;
        }
        // on_empty_list before owned: the mutator stores them the
        // other way round, so a page it just took from the buffer is
        // never seen as loose (and a loose page stays loose: only
        // the buffer hands pages to the allocators)
        if (page->on_empty_list.load(std::memory_order_acquire) || page->owned.load(std::memory_order_acquire)) {
            if (!page->carried) {
                page->carried = true;
                result.carried.push_back(page);
            }
            return;
        }
        if (unused_slots(page) > page->object_count / 2) {
            _take_released(page, result);
        }
    }

    void Collector::_take_released(Page* page, SweepResult& result) noexcept {
        page->unused_occur.store(false, std::memory_order_relaxed);
        page->on_empty_list.store(true, std::memory_order_relaxed);
        if (page->metadata->pool_allocated && unused_slots(page) != page->object_count) {
            result.partial.push_back(page);
            return;
        }
        if (page->metadata->pool_allocated) {
            assert(ObjectPoolAllocatorBase::rebuild_free_bitmap(page));
            page->unused_counter_gc = 0;
            page->unissued.store(0, std::memory_order_relaxed);
            page->all_free = true;
        }
        page->is_used = false;
        result.freed.push_back(page);
    }

    auto Collector::_sweep(size_t begin, size_t end) noexcept -> SweepResult {
        std::atomic_thread_fence(std::memory_order_acquire);
        sweeping = true;
        SweepResult result;
        size_t removed = 0;
        bool destroying = false;   // sweeps_destroying raised by this run (thread.h: dies_in_sweep)
        for (auto i = begin; i < end; ++i) {
            auto page = _unreachable_pages[i];
            auto states = page->states();
            auto flags = page->flags();
            auto words = page->flags_count();
            auto destroy = page->metadata->destroy;
            for (unsigned i = 0; i < words; ++i) {
                auto& flag = flags[i];
                auto unreachable = flag.registered & ~flag.marked;
                auto offset = i * Page::FlagBitCount;
                if (unreachable && !destroy) {
                    // nothing to run per object: the states set eight
                    // at once where a whole group dies (states.h)
                    page->unused_occur.store(true, std::memory_order_relaxed);
                    removed += std::popcount(unreachable);
                    page->unused_counter_gc += (uint32_t)std::popcount(unreachable);
                    for (unsigned g = 0; g < Page::FlagBitCount; g += 8) {
                        auto group = (unreachable >> g) & 0xFF;
                        if (group == 0xFF) {
                            States8::store(states + offset + g, State::Unused);
                        } else {
                            while (group) {
                                states[offset + g + std::countr_zero(group)].store(State::Unused, std::memory_order_relaxed);
                                group &= group - 1;
                            }
                        }
                    }
                } else if (unreachable) {
                    page->unused_occur.store(true, std::memory_order_relaxed);
                    if (!destroying) [[unlikely]] {   // before this run's first destructor, on this thread: every dying check in it sees the count raised
                        destroying = true;
                        sweeps_destroying.fetch_add(1, std::memory_order_relaxed);
                    }
                    do {
                        auto countr_zero = std::countr_zero(unreachable);
                        auto index = offset + countr_zero;
                        auto state = states[index].load(std::memory_order_relaxed);
                        assert(state != Page::reachable_state() && state != State(Page::reachable_state() | State::Fresh) && !Page::is_unique_state(state));
#ifdef SGCL_TRACE_STACK
                        std::fprintf(stderr, "[sweep] %p type %s state %d\n", page->pointer_of(index), page->metadata->type_info.name(), (int)state);
#endif
                        if (!(state & (State::Destroyed | State::BadAlloc))) {   // Used, or Reachable of an old parity
                            _destroy(page, page->pointer_of(index));
                        }
                        ++removed;
                        states[index].store(State::Unused, std::memory_order_relaxed);
                        ++page->unused_counter_gc;
                        unreachable &= unreachable - 1;
                    } while(unreachable);
                }
            }
            _check_release(page, result);
        }
        if (destroying) {
            sweeps_destroying.fetch_sub(1, std::memory_order_relaxed);
        }
        sweeping = false;
        // acquire for the Destroyed states read above (a mutator's
        // destructor ran before its release store of the state, and the
        // slot is reissued after this sweep: on a helper thread nothing
        // else orders those writes before the next constructor's),
        // release for the destructors this thread ran
        std::atomic_thread_fence(std::memory_order_acq_rel);
        result.removed = removed;
        return result;
    }

#if (defined(SGCL_TSAN))
    // the runtime's interface for a garbage-collected heap, as __tsan_java_free (os.h: sgcl_tsan_java_free): a range allocated
    extern "C" void __tsan_java_alloc(unsigned long ptr, unsigned long size);

    // The buffer headers read hidden, as the marking reads them
    SGCL_NO_SANITIZE void Collector::_tsan_acquire_dropped() noexcept {
        for (auto page : _unreachable_pages) {
            auto& metadata = *page->metadata;
            bool buffers = metadata.is_array && !metadata.is_string;
            if (!metadata.destroy && !buffers) {
                continue;
            }
            auto flags = page->flags();
            auto words = page->flags_count();
            for (unsigned w = 0; w < words; ++w) {
                for (auto dead = flags[w].registered & ~flags[w].marked; dead; dead &= dead - 1) {
                    auto slot = page->pointer_of(w * Page::FlagBitCount + std::countr_zero(dead));
                    // a buffer of elements without tracked words (a
                    // vector<int>) leads to nothing: its drop orders nothing
                    auto elements = buffers ? static_cast<const ArrayBase*>(slot)->metadata : nullptr;
                    if (elements && !elements->child_pointers.any.load(std::memory_order_relaxed)) {
                        continue;
                    }
                    __tsan_acquire(tsan::key(slot));
                }
            }
        }
    }

    void Collector::_tsan_forget(Page* page, unsigned index) noexcept {
        // the slot's own sync objects (its atomics, its mutexes) and its key's
        auto p = page->metadata->pool_allocated ? page->pointer_of(index) : (void*)page->data;
        auto size = page->metadata->pool_allocated ? (size_t)page->object_size : (size_t)page->data_size();
        sgcl_tsan_java_free((unsigned long)p, (unsigned long)size);
        sgcl_tsan_java_free((unsigned long)tsan::key(p), (unsigned long)size);
        // and the slot's accesses, as an allocation resets a block's: the
        // reads of a dead object whose drop ordered nothing (a plain type's,
        // _tsan_acquire_dropped) are no race with the slot's next constructor
        __tsan_java_alloc((unsigned long)p, (unsigned long)size);
    }
#endif

#if !defined(NDEBUG)
    namespace {
        std::atomic<const void*> sweep_first_request = {nullptr};
        std::atomic<bool> sweep_first_taken = {false};

        // collector_debug.h: sweep_first. On the collector's thread, the
        // marking done (Page::dying as the sweep reads it), before the
        // sweep's runs: as a run of its own, `sweeping` and the count of
        // the sweeps running destructors raised around the one destructor
        void destroy_first_requested() noexcept {
            auto p = sweep_first_request.load(std::memory_order_acquire);
            if (!p || !Heap::contains(p) || !Page::dying(p)) {
                return;
            }
            if (!sweep_first_request.compare_exchange_strong(p, nullptr, std::memory_order_acq_rel)) {
                return;   // replaced meanwhile: for a later sweep
            }
            auto page = Page::page_of(p);
            auto index = page->index_of(p);
            auto& state = page->states()[index];
            if (!(state.load(std::memory_order_relaxed) & (State::Destroyed | State::BadAlloc))) {
                if (auto destroy = page->metadata->destroy) {
                    sweeping = true;
                    sweeps_destroying.fetch_add(1, std::memory_order_relaxed);
                    destroy(page->pointer_of(index));
                    sweeps_destroying.fetch_sub(1, std::memory_order_relaxed);
                    sweeping = false;
                }
                state.store(State::Destroyed, std::memory_order_relaxed);   // the sweep skips its destructor and frees the slot
            }
            sweep_first_taken.store(true, std::memory_order_release);
        }
    }

    void sweep_first(const void* p) noexcept {
        sweep_first_taken.store(false, std::memory_order_relaxed);
        sweep_first_request.store(p, std::memory_order_release);
    }

    bool swept_first() noexcept {
        return sweep_first_taken.load(std::memory_order_acquire);
    }
#endif

    size_t Collector::_remove_garbage() noexcept {
#if !defined(NDEBUG)
        destroy_first_requested();
#endif
        auto results = _parallel_array<SweepResult>(_unreachable_pages.size(), [this](size_t begin, size_t end) {
            return _sweep(begin, end);
        });
        _swept.freed.clear();
        _swept.partial.clear();
        _swept.carried.clear();
        _swept.removed = 0;
        for (auto& r : results) {
            _merge(_swept, std::move(r));
        }
        size_t removed = _swept.removed;
        // the fold, once every run of the sweep is done, as a pass of its own
        _parallel_array<int>(_unreachable_pages.size(), [this](size_t begin, size_t end) {
            for (auto i = begin; i < end; ++i) {
                auto page = _unreachable_pages[i];
                auto flags = page->flags();
                auto words = page->flags_count();
                for (unsigned w = 0; w < words; ++w) {
#if defined(SGCL_ASAN)
                    for (auto dead = flags[w].registered & ~flags[w].marked; dead; dead &= dead - 1) {
                        _poison_slot(page, w * Page::FlagBitCount + std::countr_zero(dead));
                    }
#endif
#if defined(SGCL_TSAN)
                    for (auto dead = flags[w].registered & ~flags[w].marked; dead; dead &= dead - 1) {
                        _tsan_forget(page, w * Page::FlagBitCount + std::countr_zero(dead));
                    }
#endif
                    flags[w].registered &= flags[w].marked;
                }
                page->unreachable = false;
                page->unmarked = false;   // registered is within marked now
            }
            return 0;
        });
        _unreachable_pages.clear();
        return removed;
    }

    void Collector::WorkerPool::start(unsigned workers, std::function<void(unsigned)>* fn) {
        std::lock_guard<std::mutex> lock(_mutex);
        _fn = fn;
        _active = workers;
        _pending = workers;
        ++_generation;
        _wake.notify_all();
    }

    void Collector::WorkerPool::stop() {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _stopping = true;
            _wake.notify_all();
        }
        for (auto& t : _threads) {
            t.join();
        }
        _threads.clear();
    }

    SGCL_NOINLINE void Collector::_clear_frames_below() noexcept {
        uintptr_t here = (uintptr_t)&here;
        uintptr_t begin = 0, end = 0;
        auto limit = here > config::stack_clear_size ? here - config::stack_clear_size : 0;
        if (os::thread_stack(begin, end)) {
            limit = std::max(limit, begin + config::stack_guard_margin);
        }
        limit = std::max(limit, os::lowest_touched(limit, here));
        os::hidden_call([](void*) {}, nullptr, limit);
    }

    void Collector::PageReleaser::start(std::vector<Page*>& batch) {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _batch.swap(batch);
            _busy = true;
            in_flight.store(true, std::memory_order_relaxed);
            if (!_thread.joinable()) {
                _thread = std::thread([this] { _run(); });
            }
        }
        _wake.notify_one();
    }

    void Collector::PageReleaser::stop() {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _stopping = true;
        }
        _wake.notify_one();
        if (_thread.joinable()) {
            _thread.join();
        }
    }

    void Collector::PageReleaser::_run() {
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(_mutex);
                _wake.wait(lock, [this] { return _busy || _stopping; });
                if (!_busy) {
                    return;
                }
            }
            auto cpu = os::thread_cpu_nanoseconds();
            release(_batch);
            auto spent = os::thread_cpu_nanoseconds();
            cpu_nanoseconds.fetch_add(spent > cpu ? spent - cpu : 0, std::memory_order_relaxed);   // before the lock below: the collector reads it after its wait()
            _batch.clear();
            {
                std::lock_guard<std::mutex> lock(_mutex);
                _busy = false;
                in_flight.store(false, std::memory_order_relaxed);
            }
            _done.notify_all();
        }
    }

    void Collector::_release_unused_pages() {
        std::atomic_thread_fence(std::memory_order_acquire);
        // the buffers' pages the releaser found entirely free
        auto& late = ObjectPoolAllocatorBase::late_empty_pages();
        for (auto page = late; page; page = page->next_empty) {
            page->is_used = false;
            _swept.freed.push_back(page);
        }
        late = nullptr;
        // the carried pages, the new ones after the old (a page is on
        // the list once: carried); dropped once taken, detached, or
        // with nothing freed since
        for (auto page : _swept.carried) {
            _carried_pages.push_back(page);
        }
        size_t kept = 0;
        for (auto page : _carried_pages) {
            if (!page->is_used || !page->unused_occur.load(std::memory_order_acquire)) {
                page->carried = false;
                continue;
            }
            if (page->on_empty_list.load(std::memory_order_acquire) || page->owned.load(std::memory_order_acquire)) {
                _carried_pages[kept++] = page;
                continue;
            }
            page->carried = false;
            if (unused_slots(page) > page->object_count / 2) {
                _take_released(page, _swept);
            }
        }
        _carried_pages.resize(kept);
        // the headers of the pages given back since the last release:
        // no pass reads them any more, and the carried list has just
        // dropped them (a page carried while on a buffer's list, found
        // entirely free there and detached since: _hand_over,
        // _release_now)
        if (!_retired_headers.empty()) {
            Page::release_all(_retired_headers.data(), _retired_headers.size());
            _retired_headers.clear();
        }
        _parallel_range(_swept.partial.size(), [this](size_t begin, size_t end) {
            for (auto i = begin; i < end; ++i) {
                ObjectPoolAllocatorBase::rebuild_free_bitmap(_swept.partial[i]);
            }
        });
        // the rebuild found every slot free (a page its owner let go
        // with slots never handed out, at its thread's exit): to the
        // heap with the others
        size_t partial = 0;
        for (auto page : _swept.partial) {
            if (page->all_free) {
                page->is_used = false;
                _swept.freed.push_back(page);
            } else {
                _swept.partial[partial++] = page;
            }
        }
        _swept.partial.resize(partial);
        _detach(_swept.freed);
        _release_batch.clear();
        _release_batch.insert(_release_batch.end(), _swept.freed.begin(), _swept.freed.end());
        _release_batch.insert(_release_batch.end(), _swept.partial.begin(), _swept.partial.end());
        _hand_over();
    }

    void Collector::_hand_over() {
        if (_release_batch.size() >= settings::release_thread_pages) {
            _releaser.start(_release_batch);
            return;
        }
        while (!_release_batch.empty()) {   // a second round at most: the waiting pages were rebuilt by the first
            PageReleaser::release(_release_batch);
            _release_batch.clear();
            auto& late = ObjectPoolAllocatorBase::late_empty_pages();
            for (auto page = late; page; page = page->next_empty) {
                page->is_used = false;
                _release_batch.push_back(page);
            }
            late = nullptr;
            _detach(_release_batch);
        }
    }

    void Collector::_detach(const std::vector<Page*>& freed) {
        if (freed.empty()) {
            return;
        }
        size_t pages = 0;
        for (auto page : freed) {
            pages += page->page_count;
        }
        MemoryCounters::add_free(pages);
        if (pages * 4 > MemoryCounters::last_alloc() + 64) {
            force_short_sleep();
        }
        if (!_weak_pages.empty()) {
            std::erase_if(_weak_pages, [](Page* page) { return !page->is_used; });
        }
        if (!_cell_block_pages.empty()) {
            std::erase_if(_cell_block_pages, [](Page* page) { return !page->is_used; });
        }
        if (!_expiry_pages.empty()) {
            std::erase_if(_expiry_pages, [](Page* page) { return !page->is_used; });
        }
        std::erase_if(_pages, [this](Page* page) {
            if (!page->is_used) {
                SGCL_TSAN_ACQUIRE(page);   // after the states read under the fence above: the owner's delete of a unique object on it is before the header goes
                _retired_headers.push_back(page);
                return true;
            }
            return false;
        });
    }

    void Collector::_release_now() {
        _releaser.wait();
        auto& late = ObjectPoolAllocatorBase::late_empty_pages();
        if (!late) {
            return;
        }
        _release_batch.clear();
        for (auto page = late; page; page = page->next_empty) {
            page->is_used = false;
            _release_batch.push_back(page);
        }
        late = nullptr;
        _detach(_release_batch);
        _hand_over();
        _releaser.wait();
    }

    void Collector::_gate(Gate g) noexcept {
        if (!_stepping.load(std::memory_order_relaxed)) [[likely]] {
            return;
        }
        std::unique_lock<std::mutex> lock(_step_mutex);
        if (!_stepping.load(std::memory_order_relaxed)) {
            return;
        }
        // the first gate of stepping is Start: a cycle in flight when
        // the stepper arrived runs to its end unstepped
        if (!_step_armed) {
            if (g != Gate::Start) {
                return;
            }
            _step_armed = true;
        }
        auto index = _step_reached + 1;
        assert(Gate(index % int(Gate::Count)) == g);
        _step_reached = index;
        _step_at_gate = true;
        _step_cv.notify_all();
        _step_cv.wait(lock, [this, index] { return _step_allowed > index || !_stepping.load(std::memory_order_relaxed); });
        _step_at_gate = false;   // step_end waits for this: the next stepper must not re-arm the gate under a collector still standing in it
        _step_cv.notify_all();
    }

    auto Collector::object_of(const void* p) noexcept -> pair<const char*, const char*> {
        auto page = Heap::page_of_checked(p);
        if (!page || !page->is_used) {
            return {nullptr, nullptr};
        }
        auto index = page->index_of(p);
        if (index >= page->object_count) {
            return {nullptr, nullptr};
        }
        auto& flag = page->flags()[Page::flag_index_of(index)];
        if (!(flag.registered & Page::flag_mask_of(index))) {
            return {nullptr, nullptr};
        }
        auto base = (const char*)page->pointer_of(index);
        auto size = page->metadata->pool_allocated ? page->metadata->object_size : page->data_size();
        return {base, base + size};
    }

    auto Collector::referrers(const void* p, uintptr_t boundary) noexcept -> std::vector<Referrer> {
        std::vector<Referrer> found;
        if (!_walkable()) {
            return found;   // the collector runs: nothing it reads may be walked (get_live_objects)
        }
        auto [begin, end] = object_of(p);
        if (!begin) {
            return found;
        }
        auto hit = [&](const void* word) {
            auto v = os::load_word(word);
            return v >= (uintptr_t)begin && v < (uintptr_t)end;
        };
        auto self = Page::state_of(begin);
        if (Page::is_unique_state(self) || self == State::UniqueReleased) {
            found.push_back({Referrer::Kind::Unique, begin, &Page::page_of(begin)->metadata->type_info, 0});
        }
        for (auto page : _pages) {
            _for_each_live_object(page, [&](const void* object) {
                _for_each_word(page, object, [&](const void* word) {
                    if (hit(word)) {
                        found.push_back({_kind_of(page), object, &_type_of(page, object), (size_t)((const char*)word - (const char*)object)});
                    }
                });
            });
        }
        _for_each_stack_word(boundary, false, [&](const void* word, Thread::Data* thread) {
            if (hit(word)) {
                found.push_back({Referrer::Kind::Stack, word, nullptr, 0, thread_of_word(thread->thread)});
            }
        });
        return found;
    }

    auto Collector::path_to_root(const void* p, uintptr_t boundary) noexcept -> std::vector<Referrer> {
        std::vector<Referrer> path;
        if (!_walkable()) {
            return path;   // the collector runs (referrers)
        }
        auto [begin, end] = object_of(p);
        if (!begin) {
            return path;
        }
        auto target = (const void*)begin;
        std::unordered_map<const void*, Referrer> parent;   // object -> what holds it, the first found
        std::vector<const void*> queue;
        auto reach = [&](const void* word, Referrer r) {
            auto [b, e] = object_of((const void*)os::load_word(word));
            if (b && !parent.count(b)) {
                parent.emplace(b, r);
                queue.push_back(b);
            }
        };
        // the roots: the objects a unique_ptr owns and the blocks of
        // cells (a root by state either), then the other threads' stacks
        for (auto page : _pages) {
            _for_each_live_object(page, [&](const void* object) {
                auto s = Page::state_of(object);
                if (Page::is_unique_state(s) || s == State::UniqueReleased) {
                    if (!parent.count(object)) {
                        parent.emplace(object, Referrer{Referrer::Kind::Unique, object, &_type_of(page, object), 0});
                        queue.push_back(object);
                    }
                }
            });
        }
        _for_each_stack_word(boundary, true, [&](const void* word, Thread::Data* thread) { reach(word, {Referrer::Kind::Stack, word, nullptr, 0, thread_of_word(thread->thread)}); });
        auto search = [&] {
            for (size_t i = 0; i < queue.size() && !parent.count(target); ++i) {
                auto object = queue[i];
                auto page = Page::page_of(object);
                if (page->metadata->is_weak_cell) {   // a weak cell holds nothing: no path leads through it (a stale stack word may reach one)
                    continue;
                }
                _for_each_word(page, object, [&](const void* word) {
                    reach(word, {_kind_of(page), object, &_type_of(page, object), (size_t)((const char*)word - (const char*)object)});
                });
            }
        };
        search();
        if (!parent.count(target)) {
            // the calling thread's own frames above the call, last
            _for_each_own_stack_word(boundary, [&](const void* word, Thread::Data* thread) { reach(word, {Referrer::Kind::Stack, word, nullptr, 0, thread_of_word(thread->thread)}); });
            search();
        }
        for (auto at = parent.find(target); at != parent.end(); ) {
            auto r = at->second;
            path.push_back(r);
            if (r.kind == Referrer::Kind::Stack || r.kind == Referrer::Kind::Unique) {
                break;
            }
            at = parent.find(r.holder);
        }
        return path;
    }

    auto Collector::retained(const void* p, uintptr_t boundary) noexcept -> Retained {
        if (!_walkable()) {
            return {0, 0};   // the collector runs (referrers)
        }
        auto [begin, end] = object_of(p);
        if (!begin) {
            return {0, 0};
        }
        auto wall = (const void*)begin;
        Visited visited;
        std::vector<const void*> queue;
        auto reach = [&](const void* word) {
            auto object = object_of((const void*)os::load_word(word)).first;
            if (object && object != wall && visited.add(object)) {
                queue.push_back(object);
            }
        };
        auto follow = [&](const void* object) {
            auto page = Page::page_of(object);
            if (page->metadata->is_weak_cell) {
                return;
            }
            _for_each_word(page, object, reach);
        };
        for (auto page : _pages) {
            _for_each_live_object(page, [&](const void* object) {
                auto s = Page::state_of(object);
                if ((Page::is_unique_state(s) || s == State::UniqueReleased) && object != wall && visited.add(object)) {
                    queue.push_back(object);
                }
            });
        }
        _for_each_stack_word(boundary, false, [&](const void* word, Thread::Data*) { reach(word); });
        for (size_t i = 0; i < queue.size(); ++i) {
            follow(queue[i]);
        }
        // from the object: what the first search did not reach
        Retained r = {0, 0};
        queue.clear();
        visited.add(wall);
        queue.push_back(wall);
        for (size_t i = 0; i < queue.size(); ++i) {
            auto object = queue[i];
            auto page = Page::page_of(object);
            ++r.objects;
#if defined(SGCL_ASAN)
            r.bytes += page->metadata->pool_allocated ? page->metadata->user_size : page->data_size();   // an object's own bytes, not its redzone (page_info.h: SlotSize)
#else
            r.bytes += page->metadata->pool_allocated ? page->metadata->object_size : page->data_size();
#endif
            follow(object);
        }
        return r;
    }

    bool Collector::Visited::add(const void* object) {
        auto page = Page::page_of(object);
        auto& flags = bits[page];
        if (flags.empty()) {
            flags.resize(page->flags_count());
        }
        auto index = page->index_of(object);
        auto& word = flags[Page::flag_index_of(index)];
        auto mask = Page::flag_mask_of(index);
        if (word & mask) {
            return false;
        }
        word |= mask;
        return true;
    }

#if (!defined(NDEBUG))
    constinit void (*Collector::debug_stack_walk_hook)(const Thread::Data*) noexcept = nullptr;

    constinit void (*Collector::debug_sleep_hook)() noexcept = nullptr;

    constinit void (*Collector::debug_mark_round_hook)(unsigned, bool) noexcept = nullptr;

    constinit void (*Collector::debug_weak_cell_hook)(void*, int) noexcept = nullptr;
    constinit void (*Collector::debug_expiry_hook)(void*, int) noexcept = nullptr;
#endif

    // The walk for the expiry queues (collector.h; DESIGN 1407, 1410). One
    // thread: two walks on one head would lose a list between one's
    // exchange and the other's store
    void Collector::_publish_expired() noexcept {
        if (_expiry_pages.empty()) {
            _expiry_watching = 0;
            return;
        }
        size_t watching = 0, published = 0;
        ExpiryList* touched = nullptr;   // the containers given a node by this walk, through gather_next
        for (auto page : _expiry_pages) {
            if (!page->is_used) {
                continue;
            }
            auto states = page->states();
            auto flags = page->flags();
            auto count = page->object_count;
            for (unsigned i = 0; i < count; ++i) {
                auto& flag = flags[Page::flag_index_of(i)];
                auto mask = Page::flag_mask_of(i);
                if (!(flag.registered & mask)) {   // not this cycle's: free, or made after the registration
                    continue;
                }
                if (states[i].load(std::memory_order_relaxed) & State::FreeMask) {
                    continue;
                }
                auto node = (ExpiryNode*)page->pointer_of(i);
                auto word = (uintptr_t)node->cell.collector_word();
                if (!(word & WeakBlocked)) {   // published before, or no word yet
                    continue;
                }
                // Read as a word another thread writes, as the word above
                // (os.h: load_word), for two reasons: a registered slot may
                // still be in its maker's constructor (registered in the
                // unique state), whose Pointer() writes the link plainly;
                // and a constructor that has finished is ordered before
                // this walk by no act a tool sees, when the thread did
                // nothing in the library after it (no barrier or
                // allocation for the stack scan to acquire)
                auto list = (ExpiryList*)os::load_word(&node->link);
                if (!list) {   // its constructor has not finished
                    continue;
                }
#if defined(SGCL_TSAN)
                // The order is real: the constructor's last act is the
                // release store of the link, and the walk has read its
                // value; the thread sanitizer is told of it, so that the
                // publication's stores into the node's two words below
                // are seen after the constructor's (the form of
                // collector.h: _mark_childs' acquire). Nothing outside a
                // TSan build (os.h)
                SGCL_TSAN_ACQUIRE(&node->link);
#endif
                if (!(flag.marked & mask)) {
                    if (_unmarked_object(list)) {   // the container goes in this sweep, and the node with it
                        continue;
                    }
                    flag.marked |= mask;   // kept: the mark bit alone, no state, nothing to trace
                    _found(_markers[0], node);
                } else {
                    assert(!_unmarked_object(list) && "a marked watching node's container is marked: by the trace that marked the node, or since the walk that kept it");
                }
                void* target = (void*)(word & ~WeakBlocked);
                if (!_unmarked_object(target)) {   // alive, or not this cycle's to sweep
                    ++watching;
                    continue;
                }
#if !defined(NDEBUG)
                if (auto hook = debug_expiry_hook) {
                    hook(target, 0);
                }
#endif
                node->cell.target.store(weak_expired_word(target), std::memory_order_release);
                node->link.store_no_update(nullptr, std::memory_order_relaxed);
                if (auto last = (ExpiryNode*)list->gather_last.load(std::memory_order_relaxed)) {
                    last->link.store_no_update(node);
                } else {
                    list->gather_first.store_no_update(node);
                    list->gather_next.store_no_update(touched);
                    touched = list;
                }
                list->gather_last.store_no_update(node);
                ++published;
#if !defined(NDEBUG)
                if (auto hook = debug_expiry_hook) {
                    hook(target, 1);
                }
#endif
            }
        }
        // A container: the exchange, the linking, the store. The head is
        // the queue's atomic tracked word (expiry_list.h), which the
        // mutators take by the atomic's exchange; here it is operated
        // plainly, through the atomic's one accessor for it
        while (touched) {
            auto list = touched;
            touched = (ExpiryList*)list->gather_next.load(std::memory_order_relaxed);
            auto first = list->gather_first.load(std::memory_order_relaxed);
            auto last = list->gather_last.load(std::memory_order_relaxed);
            list->gather_first.store_no_update(nullptr, std::memory_order_relaxed);
            list->gather_last.store_no_update(nullptr, std::memory_order_relaxed);
            list->gather_next.store_no_update(nullptr, std::memory_order_relaxed);
            auto& head = AtomicWordAccess::word(list->head);
            void* old = head.load(std::memory_order_relaxed);
            while (old && !head.compare_exchange_strong(old, nullptr, std::memory_order_acq_rel)) {
            }
#if !defined(NDEBUG)
            if (auto hook = debug_expiry_hook) {
                hook(list, 2);
            }
#endif
            if (old) {
                auto tail = (ExpiryNode*)list->tail.load(std::memory_order_relaxed);
                assert(tail && !tail->link.load(std::memory_order_relaxed) && "a head that is not null is the list the collector stored, whole, and tail its last node");
                tail->link.store_no_update(first);
            } else {
                old = first;
            }
            list->tail.store_no_update(last);
#if !defined(NDEBUG)
            if (auto hook = debug_expiry_hook) {
                hook(list, 3);
            }
#endif
            head.store_no_update(old, std::memory_order_release);   // publishes the links and the words written above to the mutator whose exchange reads it
#if !defined(NDEBUG)
            if (auto hook = debug_expiry_hook) {
                hook(list, 4);
            }
#endif
        }
        _expiry_watching = watching;
        _expiry_published += published;
    }

#if !defined(NDEBUG)
    // Debug (DESIGN 1381, the round of the owner's word "Asercja przed
    // scaleniem"): the invariant expiry_node.h argues, held by watch()'s
    // shade of the container, the walk's rule above and the engine's
    // registration of fresh objects, checked in every cycle after the walk
    // and before the sweep: no node that survives the cycle names by its
    // link a container the cycle sweeps. A node survives unless this cycle
    // registered it and left it unmarked; a container is swept when this
    // cycle registered it and the converged marking left it unmarked
    // (_unmarked_object). Without the invariant the sweep frees the
    // container under a node whose link the next cycles' walks publish
    // into. No state lets a surviving node rightly name such a container:
    // a watching node names its container, which the queue keeps while it
    // is the queue's (and watch() shades it after the node is released),
    // so an unmarked one was let go of; a published node's link names a
    // node or nothing.
    // Every node is read, whether this cycle registered it or not, a node
    // made after the flip included: the slots of the pages of nodes the
    // registrations took (_expiry_pages), and those of the pages the
    // threads published since, still on their lists (the registered
    // threads' and those waiting for registration; the lists are read,
    // never taken: a push only prepends). A slot is read as the walk reads
    // one: a free state is left; then the link, as the collector reads a
    // word another thread may be writing (os::load_word, a volatile load
    // the sanitizers do not see, then an acquire fence): the slot's maker
    // may still be in the node's constructor, whose Pointer() writes the
    // word plainly before its release store of the container, so a read
    // before that store pairs with nothing and reads null (the slot's
    // words are null before its constructor runs: maker.h), and one that
    // reads the container sees, after the fence, the word the constructor
    // stored before it; then the word: a node whose word is not
    // watching is published, and its link names no container. Under ASan
    // a slot still poisoned is one an allocation has not handed out yet.
    // What it does not catch: a node or a container freed by anything but
    // the sweep (nothing frees either otherwise today); the stale link of
    // a cycle the check did not see, which in a build with assertions is
    // none, since every cycle runs it, but in an optimized build is every
    // one: nothing of it is compiled there, so a link left by a build
    // without it names whatever took the slot since, another container
    // included, which a live one passes; a page of nodes given back to the
    // heap is left (no node lives on it); a slot whose constructor has not
    // stored its link is passed over, which is no miss (its container is
    // the queue's, which holds it through the watch() that makes the
    // node); the marks themselves (it trusts the converged marking, as the
    // sweep does). Its cost: one read of every slot of every page of
    // nodes, once a cycle, on the collector's thread, in a build with
    // assertions alone.
    void Collector::_check_expiry_links() noexcept {
        auto check = [](Page* page) noexcept {
            if (!page->is_used || !page->metadata->is_expiry_node) {
                return;
            }
            (void)page->object_created.load(std::memory_order_acquire);   // the states of the allocations before it (object_pool_allocator_base.h: alloc)
            auto states = page->states();
            auto flags = page->flags();
            auto count = page->object_count;
            for (unsigned i = 0; i < count; ++i) {
                if (states[i].load(std::memory_order_relaxed) & State::FreeMask) {
                    continue;
                }
                auto& flag = flags[Page::flag_index_of(i)];
                auto mask = Page::flag_mask_of(i);
                if ((flag.registered & mask) && !(flag.marked & mask)) {   // the node goes in this sweep
                    continue;
                }
                auto node = (ExpiryNode*)page->pointer_of(i);
#if defined(SGCL_ASAN)
                if (__asan_region_is_poisoned((void*)node, sizeof(ExpiryNode))) {
                    continue;
                }
#endif
                auto list = (void*)os::load_word(&node->link);   // its maker may be in the constructor (above)
                std::atomic_thread_fence(std::memory_order_acquire);
                if (!list || !((uintptr_t)node->cell.collector_word() & WeakBlocked)) {
                    continue;
                }
                assert(!_unmarked_object(list) && "a node that survives the cycle names by its link a container the cycle sweeps (expiry_node.h: a node never outlives its container)");
            }
        };
        for (auto page : _expiry_pages) {
            check(page);
        }
        auto published = [&](Thread::Data* thread) {
            for (auto page = thread->pages.load(std::memory_order_acquire); page; page = page->next) {
                check(page);
            }
        };
        for (auto thread = _registered_threads; thread; thread = thread->next_registered) {
            published(thread);
        }
        for (auto thread = Thread::threads_data.load(std::memory_order_acquire); thread; thread = thread->next) {
            published(thread);
        }
    }
#endif

    // The settling of the weak phase (collector.h; DESIGN 1382, 1393):
    // each blocked cell decided once, by the marks of the loop that has
    // ended. The listed cells when the list holds them all; past its cap
    // a second walk over the pages of cells finds every blocked one
    void Collector::_settle_weak_cells() noexcept {
        if (!_blocked_count) {
            return;
        }
        [[maybe_unused]] size_t settled = 0;
        if (_blocked_cells.size() != _blocked_count) {
            _for_each_weak_cell([&](WeakCell* cell) {
                if (weak_blocked(cell->collector_word())) {
                    _settle_weak_cell(cell);
                    ++settled;
                }
            });
        } else {
            for (auto cell : _blocked_cells) {
                _settle_weak_cell(cell);
            }
            settled = _blocked_cells.size();
        }
        assert(settled == _blocked_count && "every blocked cell is decided exactly once, before the sweep");
        _blocked_cells.clear();   // its capacity, at most the cap, stays for the next cycle
        _blocked_count = 0;
    }

    void Collector::_main_loop() noexcept {
        collector_owned_thread = true;   // its stack is never scanned, should it register (thread.h: collector_owned)
#if SGCL_LOG_PRINT_LEVEL > 0
        diagnostic_line(1, "[sgcl] start collector id: " + diagnostic_thread_id());
#endif
        using namespace std::chrono_literals;
        int finalization_counter = 5;
        unsigned termination_cycles = 0;   // cycles run since terminate()
        bool behind = false;   // the cycle before was followed by this one without a sleep (WorkerPool::decide)
        do {
            auto start = std::chrono::steady_clock::now();
            // the CPU of the cycle: this thread's own clock and the
            // helpers' tasks, all of them over by the cycle's end; the
            // releaser's batches are counted in the first cycle that
            // ends after them (_releaser_cpu_counted)
            auto cpu_start = os::thread_cpu_nanoseconds();
            auto helpers_cpu_start = _pool.cpu_nanoseconds();
            _pool.reset_last();
            auto live_size = MemoryCounters::live_bytes();
            // the helpers: on by the wake rule, its counted growth included;
            // a rung up by managed bytes alone (DESIGN 1400); a rung down
            // after a calm full cycle (DESIGN 1642): _full is still the kind
            // of the cycle before here, chosen for this one on the next line
            _pool.decide(live_size, behind, _full);
            _full = _choose_full_cycle(MemoryCounters::counted_bytes());   // the growth since the last full cycle with the counted plain bytes
            // the workers by what a cycle of this kind marked last time: a
            // young cycle marks the young survivors, a full one the heap
            _mark_workers = _pool.workers(_full ? _last_marked_full : _last_marked_young, settings::mark_object_threshold);
#ifdef SGCL_MARK_STATS
            // SGCL_MARK_WORKERS: 0 this thread alone, k helpers
            if (auto e = std::getenv("SGCL_MARK_WORKERS")) {
                auto w = std::atoi(e);
                _mark_workers = w <= 0 ? 0 : std::min<unsigned>(w, _pool.workers(1u << 30, 4));
            }
#endif
#ifdef SGCL_TRACE_STACK
            std::fprintf(stderr, "[cycle] %s epoch %u\n", _full ? "full" : "young", _epoch + 1);
#endif
            if (_stepping.load(std::memory_order_relaxed)) {
                _releaser.wait();   // a stepper made since the last cycle's end: its gates see the pages given back
            }
            _gate(Gate::Start);
            Page::flip_epoch(++_epoch);
            _gate(Gate::Flipped);
            // the phases timed always (eight clock reads a cycle): statistics()
            auto phase_t = std::chrono::steady_clock::now();
            double phase_ms[PhaseCount] = {};
            auto phase = [&](int i) { auto now = std::chrono::steady_clock::now(); phase_ms[i] += std::chrono::duration<double, std::milli>(now - phase_t).count(); phase_t = now; };
            // One round of registration, after the flip of the epoch:
            // every object created before the flip belongs to a thread
            // registered before it (a thread registers itself before its
            // first allocation) and to a page that thread published
            // before allocating from it, so the round sees them all.
            // Everything created after the flip stays unregistered this
            // cycle: not swept, and whatever it points to has the state
            // its stores set with the new epoch. The threads are looked
            // at once more before the stacks are scanned, for the ones
            // that registered during the round.
            _register_threads();
            _wait_barriers();
            _register_pages();
            [[maybe_unused]] size_t last_objects_created = _register_objects();
            // the released states read by the registration (relaxed, a
            // release store on the mutator's side: page.h,
            // set_state_released) order the words and the cards stored
            // before them ahead of the marking and the dirty pass.
            // seq_cst: the fence of the Dekker pair with the barrier's
            // slow path (page.h: _set_reachable_slow), between the
            // lowered flags and the pass over the states
            std::atomic_thread_fence(std::memory_order_seq_cst);
            _release_cell_blocks();
            phase(0);
            phase(1);
            _gate(Gate::Registered);
            _register_threads();
#if SGCL_DIAGNOSTICS
            collector_debug_phase.store("the stack roots", std::memory_order_relaxed);
#endif
            _mark_stack_roots();
            if (!_full) {
                // the dirty pages count like the marked objects of the
                // previous cycle: enough of them and the pass goes to the pool
                auto dirty = _collect_dirty_pages();
                _mark_workers = std::max(_mark_workers, _pool.workers(dirty, settings::mark_object_threshold));
            }
            phase(2);
            _gate(Gate::Roots);
            for (auto& m : _markers) {
                m.live = 0;
                m.objects.clear();
            }
            // A live-objects request seen here is served by this cycle,
            // which is a full cycle from the requester's point of view
            // because _force_collect() guarantees at least one more.
            if (_live_objects_request.exchange(false, std::memory_order_acq_rel)) {
                _share_live_objects = true;
            }
            // Marking runs until a pass over the registered pages finds
            // no unmarked object with a state set by the barrier. Objects
            // created during the cycle are not registered here: they are
            // never garbage in this cycle (unregistered slots are not
            // swept) and the barrier protects the old objects they point
            // to, so registering them would only feed the loop faster
            // than it converges (a mutator allocating at full speed kept
            // one cycle open for the whole run). Threads are picked up and
            // their hazard pointers read in every round (below).
#ifdef SGCL_MARK_STATS
            unsigned rounds = 0, all_passes = 0;
            size_t list_pages = 0;
#endif
#if !defined(NDEBUG)
            unsigned debug_round = 0;
#endif
            do {
#if !defined(NDEBUG)
                bool debug_hazards = false;
#endif
#if SGCL_DIAGNOSTICS
                collector_debug_phase.store("the marking", std::memory_order_relaxed);
#endif
                _mark_reachable();
                phase(3);
#if SGCL_DIAGNOSTICS
                collector_debug_phase.store("the pass over the updated states", std::memory_order_relaxed);
#endif
#ifdef SGCL_MARK_STATS
                ++rounds;
                if (_unreachable_pages.empty()) ++all_passes; else list_pages += _unreachable_pages.size();
#endif
                // The hazards in every round, read after the trace and
                // before the states pass (DESIGN 586). A load, exchange or
                // lock holds its object under the hazard alone between its
                // confirming read and the barrier of the tracked_ptr it
                // builds. Read in the first round only, a hazard published
                // after it was missed when the word's holder was traced in
                // a later round (reachable by a barrier's state from the
                // first states pass) after the word was overwritten: the
                // object was swept under the mutator (tests/core/
                // hazard_window.cpp). Every round now: the final round's
                // trace, snapshot and states pass come after any confirming
                // read whose word that trace found overwritten, so the
                // snapshot sees the hazard, or the hazard was cleared
                // (release; the snapshot acquires it) after the barrier
                // whose state the pass then sees. The seq_cst fence orders
                // the trace's reads of the words before the hazard reads
                // against the mutator's seq_cst store of the hazard and its
                // seq_cst re-read (the Dekker pair, as in _block_weak_cells),
                // which acquire alone did not, even in the first round.
                std::atomic_thread_fence(std::memory_order_seq_cst);
                _register_threads();
                _update_hazard_pointers();
#if !defined(NDEBUG)
                debug_hazards = true;
#endif
                if (_unreachable_pages.empty()) {
                    _mark_updated<true>();   // with _mark_hazard_pointers
                } else {
                    _mark_updated<false>();
                    _mark_hazard_pointers();
                }
                phase(4);
#if SGCL_DIAGNOSTICS
                collector_debug_phase.store("after the marking", std::memory_order_relaxed);
#endif
                // The marking has converged: the weak phase's walk, and
                // when it blocked anything, a pass for the hazards and
                // states of the locks that read their cell's plain word
                // before the block (collector.h: _weak_phase,
                // _block_weak_cells; DESIGN 1382): the hazards keep the
                // slot of an object a lock holds between its second read
                // and its barrier, the states pass finds the barrier of a
                // lock that has cleared its hazard. Such a lock has its
                // object: what the pass finds is marked, with all it
                // holds, by the next round. The pages of the blocked
                // cells' targets are on the unreachable list (they hold
                // unmarked registered objects), so the pass over that
                // list sees the states; the hazards are resolved one by
                // one.
                if (_reachable_pages.empty() && !_weak_pages.empty() && _weak_phase() == WeakPhase::Blocked) {
                    _register_threads();
                    _update_hazard_pointers();
                    _mark_updated<false>();
                    _mark_hazard_pointers();
#if !defined(NDEBUG)
                    debug_hazards = true;
#endif
                }
#if !defined(NDEBUG)
                if (auto hook = debug_mark_round_hook) {
                    hook(++debug_round, debug_hazards);
                }
#endif
            } while(!_reachable_pages.empty());
            // The marking has settled: no thread holds or can obtain an
            // unmarked registered object any more (every cell of one that
            // a thread can reach was blocked before the last pass for the
            // hazards and the states, which found nothing). Each blocked
            // cell is decided once: expired where its target is still
            // unmarked, its address back where it is marked (DESIGN 1382).
            // Nothing between the loop and here waits or leaves, so no
            // word is blocked at a gate or after a cycle
            _settle_weak_cells();
            // The expiry queues, after the cells are settled: a node whose
            // target the settled marking left unmarked is published, and a
            // key a program reads from it equals every other expired cell
            // of the object (DESIGN 1407, 1410)
            _publish_expired();
#if !defined(NDEBUG)
            _check_expiry_links();
#endif
            _gate(Gate::Marked);
            // a young cycle counts the objects marked for the first time;
            // the marked ones from before are live until a full cycle says otherwise
            size_t marked = 0;
            for (auto& m : _markers) {
                marked += m.live;
            }
            (_full ? _last_marked_full : _last_marked_young) = marked;
            if (_share_live_objects) {
                _live_objects.clear();
                for (auto& m : _markers) {
                    _live_objects.insert(_live_objects.end(), m.objects.begin(), m.objects.end());
                }
                _collect_type_statistics();
            }
            _live_total = _full ? marked : _live_total + marked;
            _last_live_object_count.store(_live_total, std::memory_order_relaxed);
            // the releaser done with the last cycle's pages before the
            // sweep counts freed slots again (PageReleaser)
            _releaser.wait();
#if defined(SGCL_TSAN)
            _tsan_acquire_dropped();
#endif
            const ptrdiff_t plain_before = MemoryCounters::plain_held();   // what the sweep gives back: plain_freed_much below
            size_t last_objects_removed = _remove_garbage();
            _retire_states();
            phase(5);
            _gate(Gate::Swept);
            // the weak cells in use, for the statistics (DESIGN 1161): a
            // pass of its own over the pages of cells, none without one
            _weak_cells = _weak_count_pages().empty() ? 0 : _count_weak_cells();
            // the root cells in use, for the statistics (DESIGN 1161): a
            // pass of its own, none without a page of blocks
            _root_cells = _cell_block_pages.empty() ? 0 : _count_root_cells();
            _release_unused_pages();
            phase(6);
            auto trimmed = Heap::instance().trim();
            counted_flush();   // what this thread's sweep gave back, in the base the cycle leaves (counted_memory.h)
            MemoryCounters::end_cycle();
            // a sweep that gave back much counted plain memory sleeps the
            // short sleep, as one that gave back many pages does (_detach):
            // more holders may be on their way to the next cycle
            if (MemoryCounters::plain_freed_much(plain_before)) {
                force_short_sleep();
            }
            _clear_own_stack();
            phase(7);
#ifdef SGCL_MARK_STATS
            std::fprintf(stderr, "[cycle] %s register %.1f states %.1f roots %.1f mark %.1f updated %.1f sweep %.1f release %.1f trim %.1f ms, removed %zu, rounds %u (all-pages passes %u, list pages %zu of %zu), releaser waited %zu of %zu, %.2f ms in all\n", _full ? "full" : "young", phase_ms[0], phase_ms[1], phase_ms[2], phase_ms[3], phase_ms[4], phase_ms[5], phase_ms[6], phase_ms[7], last_objects_removed, rounds, all_passes, list_pages, _pages.size(), _releaser.blocked(), _releaser.waits(), _releaser.blocked_ms());
#endif
            if (_full) {
                _young_cycles = 0;
                _live_after_full = MemoryCounters::counted_bytes();
            } else {
                ++_young_cycles;
            }
            double duration = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            _stats_cycles.fetch_add(1, std::memory_order_relaxed);
            if (_full) {
                _stats_full_cycles.fetch_add(1, std::memory_order_relaxed);
            }
            _stats_last_cycle_ms.store(duration, std::memory_order_relaxed);
            _stats_helper_threads.store(_pool.size(), std::memory_order_relaxed);
            _stats_last_helpers_used.store(_pool.last_workers(), std::memory_order_relaxed);
            _stats_helpers_enabled.store(_pool.enabled(), std::memory_order_relaxed);
            _stats_helpers_budget.store(_pool.budget(), std::memory_order_relaxed);
            {
                auto cpu_end = os::thread_cpu_nanoseconds();
                auto releaser_cpu = _releaser.cpu_nanoseconds.load(std::memory_order_relaxed);
                auto cycle_cpu = (cpu_end > cpu_start ? cpu_end - cpu_start : 0) + (_pool.cpu_nanoseconds() - helpers_cpu_start)
                    + (releaser_cpu - _releaser_cpu_counted);
                _releaser_cpu_counted = releaser_cpu;
                _stats_cpu_nanoseconds.fetch_add(cycle_cpu, std::memory_order_relaxed);
                _stats_last_cycle_cpu_ms.store(cycle_cpu / 1e6, std::memory_order_relaxed);
            }
            for (int i = 0; i < PhaseCount; ++i) {
                _stats_phase_ms[i].store(phase_ms[i], std::memory_order_relaxed);
            }
            _stats_root_cells.store(_root_cells, std::memory_order_relaxed);
            _stats_weak_cells.store(_weak_cells, std::memory_order_relaxed);
            _stats_registered_threads.store(_scanned_threads.size(), std::memory_order_relaxed);
            _stats_stack_bytes.store(_scanned_stack_bytes, std::memory_order_relaxed);
            _stats_kept_bytes.store(trimmed.kept_chunks * Heap::ChunkSize, std::memory_order_relaxed);
            _stats_returned_bytes.fetch_add(trimmed.returned_chunks * Heap::ChunkSize, std::memory_order_relaxed);
            _stats_expiry_watching.store(_expiry_watching, std::memory_order_relaxed);
            _stats_expiry_published.store(_expiry_published, std::memory_order_relaxed);
#if SGCL_LOG_PRINT_LEVEL >= 2
            collector_log_total_time += duration;
            std::ostringstream line;   // the same text as ever, then handed on whole
            line << "[sgcl] mem allocs:" << std::setw(7) << MemoryCounters::alloc_since_cycle()
                      << ",    mem removed:" << std::setw(7) << MemoryCounters::free_since_cycle()
                      << ",    total mem:" << std::setw(7) << MemoryCounters::live_pages()
                      << ",    objects created:" << std::setw(9) << last_objects_created
                      << ",    objects removed:" << std::setw(9) << last_objects_removed
                      << ",    live objects:" << std::setw(9) << _live_total
                      << ",    cycle:" << (_full ? "full " : "young")
                      << ",    helpers:" << (_pool.enabled() ? "on " : "off") << " used:" << std::setw(2) << _pool.last_workers() << " budget:" << std::setw(2) << _pool.budget()
                      << ",    time:" << std::setw(8) << std::fixed << std::setprecision(3) << duration << "ms"
                      << ",    total time:" << std::setw(10) << std::fixed << std::setprecision(3) << collector_log_total_time << "ms";
            diagnostic_line(2, line.str());
#endif
            // A cycle reported to a caller waiting for one, to the
            // stepper or to the end: its pages back in the heap and the
            // buffers first, as before the releaser
            if (_stepping.load(std::memory_order_relaxed) || _forced_collect_count.load(std::memory_order_relaxed)
                    || _young_collect_count.load(std::memory_order_relaxed) || _share_live_objects || _terminating) {
                _release_now();
            }
            // The end of the cycle, its statistics stored: a stepper at
            // `released` reads the cycle it has let through
            _gate(Gate::Released);
            bool can_sleep = true;
            if (_young_collect_count.load(std::memory_order_acquire)) {
                if (_young_collect_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    std::unique_lock<std::mutex> lock(_mutex);
                    ++_report_generation;
                    _cv_data_ready.notify_all();
                } else {
                    can_sleep = false;
                }
            }
            if (_forced_collect_count.load(std::memory_order_acquire)) {
                // A forced collection reports only after a cycle that found
                // nothing to remove. Destructors run while sweeping may store
                // tracked pointers, and the write barrier then keeps their
                // targets alive for one more cycle each, so a fixed number
                // of cycles is not a full collection. Bounded, because a
                // concurrently allocating mutator produces garbage forever.
                if (_forced_collect_count.load(std::memory_order_relaxed) == 1
                        && last_objects_removed
                        && ++_quiescence_rounds < MaxQuiescenceRounds) {
                    can_sleep = false;
                } else if (_forced_collect_count.fetch_sub(1, std::memory_order_relaxed) == 1) {
                    _quiescence_rounds = 0;
                    // the report and the pause under one hold of the
                    // mutex: a request that sees the new generation
                    // sees the pause with it (get_live_objects)
                    std::unique_lock<std::mutex> lock(_mutex);
                    ++_report_generation;
                    if (_share_live_objects) {
                        _paused = true;
                        _live_objects_taken = false;
                    }
                    _cv_data_ready.notify_all();
                    if (_share_live_objects) {
#if SGCL_LOG_PRINT_LEVEL > 2
                        diagnostic_line(3, "[sgcl] suspended collector id: " + diagnostic_thread_id());
#endif
                        // until a guard is let go, or no request is left
                        // to take the list (they leave unserved once
                        // the collector is terminating)
                        _cv_data_processed.wait(lock, [this] {
                            return _dataProcessed || !_requesters;
                        });
                        _dataProcessed = false;
                        _paused = false;
                        _share_live_objects = false;
#if SGCL_LOG_PRINT_LEVEL > 2
                        diagnostic_line(3, "[sgcl] resumed collector id: " + diagnostic_thread_id());
#endif
                    }
                }
                else {
                    can_sleep = false;
                }
            }
            behind = _wake_rule();
            if (!_terminating && can_sleep && !_stepping.load(std::memory_order_acquire)) {
#if !defined(NDEBUG)
                if (auto hook = debug_sleep_hook) {
                    hook();
                }
#endif
                sleep_flag.store(true, std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_seq_cst);   // waking_up: Dekker on sleep_flag and the pages counted
                std::unique_lock<std::mutex> lock(_sleep_mutex);
                std::chrono::nanoseconds sleep_time = _short_sleep.load(std::memory_order_relaxed) ? config::short_sleep_time : config::long_sleep_time;
                if (Heap::instance().under_pressure()) {
                    sleep_time = config::pressure_sleep_time;
                }
                _short_sleep.store(false, std::memory_order_relaxed);
                // _stepping too: the wake of a stepper made after the
                // test above and before sleep_flag was raised was
                // undone by that raise, and the collector slept the
                // long sleep while step_begin waited for it at the
                // Start gate (the stepper's store is read here under
                // _sleep_mutex, which its wake takes after it)
                sleep_cv.wait_for(lock, sleep_time, [this]{
                    return !sleep_flag.load(std::memory_order_acquire)
                        || _forced_collect_count.load(std::memory_order_relaxed)
                        || _young_collect_count.load(std::memory_order_relaxed)
                        || _terminating.load(std::memory_order_relaxed)
                        || _stepping.load(std::memory_order_relaxed)
                        || _wake_rule();
                });
                // awake, however the wait ended: an allocation past the
                // rule need not take the mutex until the next sleep
                sleep_flag.store(false, std::memory_order_relaxed);
            }
            MemoryCounters::begin_cycle();
            // The last cycles run until five have removed nothing, at
            // most MaxTerminationCycles: threads still running at the
            // end (detached ones, a library's) may make garbage for
            // ever, and every cycle then removes something (with four
            // such threads terminate() never returned, the main
            // thread's exit with it: tests/core/engine_exit.cpp)
            if (_terminating) {
                if (!last_objects_removed) {
                    if (_live_total) {
                        --finalization_counter;
                    } else {
                        finalization_counter = 0;
                    }
                }
                if (++termination_cycles >= MaxTerminationCycles) {
                    finalization_counter = 0;
                }
            }
        } while(finalization_counter);
#if SGCL_LOG_PRINT_LEVEL > 0
        diagnostic_line(1, "[sgcl] stop collector id: " + diagnostic_thread_id());
#endif
        _releaser.wait();
        _releaser.stop();
        if (!_retired_headers.empty()) {
            Page::release_all(_retired_headers.data(), _retired_headers.size());
            _retired_headers.clear();
        }
        _pool.stop();
        if (_terminating) {
            _terminated = true;
            _terminated.notify_all();
        }
    }

    bool Collector::_choose_full_cycle(size_t live_size) const noexcept {
        if constexpr(!config::generational) {
            return true;
        }
        if (_stepping.load(std::memory_order_acquire)) {
            return _step_full;
        }
        if (_forced_collect_count.load(std::memory_order_acquire) || _terminating || Heap::instance().under_pressure()) {
            return true;
        }
        if (_young_collect_count.load(std::memory_order_acquire)) {
            return false;
        }
        if (_young_cycles >= config::young_cycles_max) {
            return true;
        }
        auto base = std::max<size_t>(_live_after_full, config::chunk_size);
        return live_size >= base + base * config::full_cycle_growth_percent / 100;
    }

    void Collector::_terminate() noexcept {
        if (os::forked_child.load(std::memory_order_relaxed)) [[unlikely]] {
            return;   // no collector thread to stop, and the copied mutex may be held (os.h: forked_child)
        }
        if (!_terminating) {
#if SGCL_LOG_PRINT_LEVEL > 0
            diagnostic_line(1, "[sgcl] terminate collector from id: " + diagnostic_thread_id());
#endif
            {
                std::unique_lock<std::mutex> lock(_mutex);
                _terminating.store(true);
                _wake();
                _cv_data_ready.notify_all();
            }
            _terminated.wait(false);
        }
    }

    constinit std::atomic<bool> Collector::_created = {false};

    constinit std::atomic<bool> Collector::_terminating = {false};

    Collector& collector_instance() noexcept {
        static Collector* instance = new Collector;
        return *instance;
    }

    void terminate_collector() noexcept {
        Collector::terminate();
    }

    void waking_up_collector() noexcept {
        collector_instance().waking_up();
    }

    void collect_for_allocation() noexcept {
        if (sweeping || holding_pause) {
            return;
        }
        collector_instance().wait_for_allocation();
    }
}
