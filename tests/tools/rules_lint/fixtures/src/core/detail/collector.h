// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a file of the engine by its path (the lint's
// engineFile): the collector's access the thread sanitizer sees to a record a mutator constructs, code T5 (package
// 1401; package 1381, the review's R3-F1 and R4-F1). The engine's types are the fixture's own, cut to what the code
// reads: a Pointer, a weak cell's atomic target, an expiry node and its container, a page's slots, os::load_word (a
// hidden read), SGCL_TSAN_ACQUIRE under `#if defined(SGCL_TSAN)` as the tree has it. The walk and the check cut from
// the tree before package 1381's fixes are listed: the walk's relaxed load of a node's link and what it does after
// (before R3-F1), the publication's stores into a node's two words and the container's words after a hidden read
// alone (before R4-F1), the check's acquire load of the link (before R3-F1), a lambda's store into a cell its
// parameter is given from a slot. Their fixed forms are not, nor an access of a record the collector reached
// otherwise, nor a slot's access by a class that is not the collector. Each line with an "expect:" comment says
// what the lint must find on it; a line without one must give nothing.
#pragma once

#include <atomic>
#include <cstdint>

#define SGCL_TSAN_ACQUIRE(p) ((void)0)

namespace sgcl::detail {
    class Pointer {
    public:
        Pointer() noexcept
        : _word(nullptr) {
        }
        void* load(std::memory_order m = std::memory_order_seq_cst) const noexcept {
            return _word.load(m);
        }
        void store_no_update(const void* p, std::memory_order m = std::memory_order_release) noexcept {
            _word.store(const_cast<void*>(p), m);
        }
        void* exchange(const void* p, std::memory_order m = std::memory_order_seq_cst) noexcept {
            return _word.exchange(const_cast<void*>(p), m);
        }

    private:
        std::atomic<void*> _word;
    };

    struct WeakCell {
        std::atomic<void*> target = {nullptr};
        uintptr_t collector_word() const noexcept {   // a hidden read
            return *(const volatile uintptr_t*)&target;
        }
    };

    struct ExpiryList {
        Pointer gather_first;
        Pointer gather_last;
        Pointer gather_next;
    };

    struct ExpiryNode {
        Pointer link;
        WeakCell cell;
    };

    struct Page {
        char* data_begin() noexcept;
        void* pointer_of(unsigned index) noexcept;
        unsigned object_count = 0;
    };

    namespace os {
        inline uintptr_t load_word(const void* p) noexcept {   // a hidden read
            return *(const volatile uintptr_t*)p;
        }
    }

    class Collector {
    public:
        // the walk before R3-F1: a relaxed load of the link, which the sanitizer sees, and all it does after
        void walk_before_r3(Page* page, ExpiryList*& touched) noexcept {
            for (unsigned i = 0; i < page->object_count; ++i) {
                auto node = (ExpiryNode*)page->pointer_of(i);
                auto list = (ExpiryList*)node->link.load(std::memory_order_relaxed);   // expect: T5: the walk's load
                if (!list) {
                    continue;
                }
                node->cell.target.store(nullptr, std::memory_order_release);   // expect: T5: the cell's target
                node->link.store_no_update(nullptr, std::memory_order_relaxed);   // expect: T5: the link
                list->gather_last.store_no_update(node);   // expect: T5: the container's word, reached from the node
                touched = list;
            }
        }

        // the walk before R4-F1: the link read by a hidden read, the publication's stores with no acquire before
        void walk_before_r4(Page* page, ExpiryList*& touched) noexcept {
            for (unsigned i = 0; i < page->object_count; ++i) {
                auto node = (ExpiryNode*)page->pointer_of(i);
                auto list = (ExpiryList*)os::load_word(&node->link);
                if (!list) {
                    continue;
                }
                node->cell.target.store(nullptr, std::memory_order_release);   // expect: T5: the cell's target
                node->link.store_no_update(nullptr, std::memory_order_relaxed);   // expect: T5: the link
                if (auto last = (ExpiryNode*)list->gather_last.load(std::memory_order_relaxed)) {   // expect: T5
                    last->link.store_no_update(node);   // expect: T5: a node reached through the container
                } else {
                    list->gather_first.store_no_update(node);   // expect: T5: the container's word
                }
                list->gather_last.store_no_update(node);   // expect: T5: the container's word
                touched = list;
            }
        }

        // the walk as the tree has it since R4-F1: the acquire of the link it read, before the stores
        void walk_fixed(Page* page, ExpiryList*& touched) noexcept {
            for (unsigned i = 0; i < page->object_count; ++i) {
                auto node = (ExpiryNode*)page->pointer_of(i);
                auto list = (ExpiryList*)os::load_word(&node->link);
                if (!list) {
                    continue;
                }
#if defined(SGCL_TSAN)
                SGCL_TSAN_ACQUIRE(&node->link);
#endif
                node->cell.target.store(nullptr, std::memory_order_release);
                node->link.store_no_update(nullptr, std::memory_order_relaxed);
                if (auto last = (ExpiryNode*)list->gather_last.load(std::memory_order_relaxed)) {
                    last->link.store_no_update(node);
                } else {
                    list->gather_first.store_no_update(node);
                }
                list->gather_last.store_no_update(node);
                touched = list;
            }
            // the containers given a node, through the words the walk wrote: reached from the node, acquired above
            while (touched) {
                auto list = touched;
                touched = (ExpiryList*)list->gather_next.load(std::memory_order_relaxed);
                (void)list->gather_first.exchange(nullptr, std::memory_order_relaxed);
            }
        }

        // the check before R3-F1: an acquire load the sanitizer sees, of a slot whose constructor may be running
        void check_before_r3(Page* page) noexcept {
            auto check = [](Page* p) noexcept {
                for (unsigned i = 0; i < p->object_count; ++i) {
                    auto node = (ExpiryNode*)p->pointer_of(i);
                    auto list = node->link.load(std::memory_order_acquire);   // expect: T5: the check's load
                    if (!list || !(node->cell.collector_word() & 1)) {
                        continue;
                    }
                }
            };
            check(page);
        }

        // the check as the tree has it: a hidden read, then an acquire fence; the word by a hidden read
        void check_fixed(Page* page) noexcept {
            for (unsigned i = 0; i < page->object_count; ++i) {
                auto node = (ExpiryNode*)page->pointer_of(i);
                auto list = (void*)os::load_word(&node->link);
                std::atomic_thread_fence(std::memory_order_acquire);
                if (!list || !(node->cell.collector_word() & 1)) {
                    continue;
                }
            }
        }

        // a cell a lambda's parameter is given from a slot
        template<class F>
        void for_each_cell(Page* page, F f) noexcept {
            for (unsigned i = 0; i < page->object_count; ++i) {
                f((WeakCell*)page->pointer_of(i));
            }
        }
        void expire_cells(Page* page) noexcept {
            for_each_cell(page, [](WeakCell* cell) noexcept {
                cell->target.store(nullptr, std::memory_order_relaxed);   // expect: T5: a parameter given a slot
            });
        }

        // a container the collector reached otherwise (its own list): none
        void own_list() noexcept {
            (void)_own.gather_first.load(std::memory_order_relaxed);
            ExpiryList* l = &_own;
            l->gather_last.store_no_update(nullptr);
        }

    private:
        ExpiryList _own;
    };

    // a slot's access by a class that is not the collector: none
    struct Sweeper {
        void sweep(Page* page) noexcept {
            auto node = (ExpiryNode*)page->pointer_of(0);
            node->link.store_no_update(nullptr);
        }
    };
}
