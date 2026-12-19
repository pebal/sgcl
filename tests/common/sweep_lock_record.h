//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The sections under a lock a destructor of the sweep takes that made a
// managed object (src/async/sweep_lock.h), recorded for a test instead of
// ending the program, while an object of this type lives: the lock's name,
// where it was taken, the allocations. Plain memory, a mutex of its own: the
// hook runs on any thread, a collector's sweeping thread included, with the
// lock it reports still held. A build without assertions records nothing
// (the check is not compiled there): a test that asserts a count of zero
// passes there by construction, and the cases that need a finding say so.
#pragma once

#include <src/async/sweep_lock.h>

#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

class SweepLockRecord {
public:
    SweepLockRecord() {
        std::lock_guard h(hook_mutex());
        current() = this;
        sgcl::async::detail::sweep_lock_test_hook.store(&SweepLockRecord::_hook, std::memory_order_release);
    }

    SweepLockRecord(const SweepLockRecord&) = delete;
    SweepLockRecord& operator=(const SweepLockRecord&) = delete;

    ~SweepLockRecord() {
        sgcl::async::detail::sweep_lock_test_hook.store(nullptr, std::memory_order_release);
        std::lock_guard h(hook_mutex());   // a hook running now ends first
        current() = nullptr;
    }

    // The sections of the lock that allocated
    size_t count(const std::string& name) const {
        std::lock_guard g(_m);
        size_t n = 0;
        for (auto& e : _entries) {
            n += e.name == name;
        }
        return n;
    }

    // Their allocations, summed
    size_t allocations(const std::string& name) const {
        std::lock_guard g(_m);
        size_t n = 0;
        for (auto& e : _entries) {
            n += e.name == name ? e.allocations : 0;
        }
        return n;
    }

    // Where they took the lock, "file:line" each, one a line
    std::string where(const std::string& name) const {
        std::lock_guard g(_m);
        std::string out;
        for (auto& e : _entries) {
            if (e.name == name) {
                out += e.where + "\n";
            }
        }
        return out;
    }

private:
    struct Entry {
        std::string name;
        std::string where;
        size_t allocations = 0;
    };

    static SweepLockRecord*& current() {
        static SweepLockRecord* r = nullptr;
        return r;
    }

    static std::mutex& hook_mutex() {
        static std::mutex m;
        return m;
    }

    static void _hook(const char* name, const char* file, unsigned line, size_t n) {
        std::lock_guard h(hook_mutex());   // against the record's end
        SweepLockRecord* r = current();
        if (!r) {
            return;
        }
        std::lock_guard g(r->_m);
        r->_entries.push_back(Entry{name, std::string(file) + ":" + std::to_string(line), n});
    }

    mutable std::mutex _m;
    std::vector<Entry> _entries;
};
