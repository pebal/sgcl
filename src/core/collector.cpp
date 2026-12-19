//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/collector.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/cell_block.h>
#include <sgcl/core/detail/bytes.h>   // copy_bytes: _statistics
#include <sgcl/core/detail/collector.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <src/core/detail/collector.h>
#include <src/core/detail/heap_snapshot.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ostream>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1 {
    static_assert(std::is_same_v<collector::pause_guard, detail::Collector::PauseGuard>);

    namespace {
        // The engine's referrers as the public ones. The cells of weak_ptrs
        // and root_ptrs and their blocks are the library's own types, which
        // a program cannot name: their type is null, as a stack word's
        std::vector<collector::referrer> public_referrers(const std::vector<detail::Collector::Referrer>& found) noexcept {
            using Kind = detail::Collector::Referrer::Kind;
            using referrer = collector::referrer;
            std::vector<referrer> result;
            result.reserve(found.size());
            for (auto& r : found) {
                bool own = r.kind == Kind::Weak || r.kind == Kind::Cell || (r.kind == Kind::Unique && *r.type == typeid(detail::CellBlock));
                result.push_back({referrer::kind(int(r.kind)), r.holder, own ? nullptr : r.type, r.offset, r.thread});
            }
            return result;
        }
    }

    void collector::_count_live_objects(void* out) noexcept {
        *(size_t*)out = std::get<1>(detail::collector_instance().get_live_objects()).size();
    }

    void collector::_take_live_objects(void* out) noexcept {
        *(std::tuple<pause_guard, std::vector<void*>>*)out = detail::collector_instance().get_live_objects();
    }

    void collector::_force_collect(void* p) noexcept {
        auto args = (bool*)p;
        args[1] = detail::collector_instance().force_collect(args[0]);
    }

    void collector::_take_type_statistics(void* out) noexcept {
        auto& collector = detail::collector_instance();
        auto [guard, objects] = collector.get_live_objects();
        if (!collector.paused()) {
            return;   // no cycle served the request (the collector is terminating): it may be writing them
        }
        auto& stats = collector.type_statistics();
        auto& result = *(std::vector<type_statistics>*)out;
        result.reserve(stats.size());
        for (auto& s : stats) {
            result.push_back(type_statistics{s.type, s.buffers, s.object_size, s.live_objects, s.live_bytes, s.pages, s.unique_objects});
        }
    }

    SGCL_NOINLINE auto collector::get_referrers(const void* p) noexcept -> std::tuple<pause_guard, std::vector<referrer>> {
        auto boundary = (uintptr_t)__builtin_frame_address(0);
        auto [guard, objects] = get_live_objects();
        return {std::move(guard), public_referrers(detail::collector_instance().referrers(p, boundary))};
    }

    SGCL_NOINLINE auto collector::get_path_to_root(const void* p) noexcept -> std::tuple<pause_guard, std::vector<referrer>> {
        auto boundary = (uintptr_t)__builtin_frame_address(0);
        auto [guard, objects] = get_live_objects();
        return {std::move(guard), public_referrers(detail::collector_instance().path_to_root(p, boundary))};
    }

    // The graph read under the pause into plain memory (no managed
    // allocation while the collector stands), the JSON written to
    // `out` once the pause is over
    template<class Out>
    void collector::_heap_snapshot(uintptr_t boundary, bool strings, Out&& out) noexcept {
        detail::HeapSnapshot snapshot(strings);
        {
            auto [guard, objects] = get_live_objects();
            snapshot.reserve(objects.size());
            std::vector<void*>().swap(objects);
            detail::collector_instance().visit_heap(boundary, snapshot);
        }
        snapshot.write(out);
    }

    collector::stepper::stepper(bool full) noexcept {
        detail::collector_instance().step_begin(full);
    }

    collector::stepper::~stepper() noexcept {
        detail::collector_instance().step_end();
    }

    auto collector::stepper::step() noexcept -> phase {
        return phase(int(detail::collector_instance().step()));
    }

    void collector::stepper::full(bool full) noexcept {
        detail::collector_instance().step_full(full);
    }

    void collector::stepper::helpers(unsigned n) noexcept {
        detail::collector_instance().step_helpers(n);
    }

    auto collector::stepper::current() const noexcept -> phase {
        return phase(int(detail::collector_instance().step_gate()));
    }
    void collector::_statistics(void* out, size_t bytes) noexcept {
        auto& c = detail::collector_instance();
        auto s = c.statistics<statistics>();
        for (int i = 0; i < 8; ++i) {
            s.phases_ms[i] = c.phase_ms(i);
        }
        // the caller's struct may be an older header's, a prefix of this
        // one (get_statistics): no byte past its size
        static_assert(std::is_trivially_copyable_v<statistics>);
        detail::copy_bytes(out, &s, bytes < sizeof(s) ? bytes : sizeof(s));
    }

    SGCL_NOINLINE auto collector::get_retained(const void* p) noexcept -> retained {
        auto boundary = (uintptr_t)__builtin_frame_address(0);
        auto [guard, objects] = get_live_objects();
        auto r = detail::collector_instance().retained(p, boundary);
        return {r.objects, r.bytes};
    }

    SGCL_NOINLINE void collector::explain(const void* p, std::ostream& out) {
        auto boundary = (uintptr_t)__builtin_frame_address(0);
        auto [guard, objects] = get_live_objects();
        auto& c = detail::collector_instance();
        if (!c.paused()) {
            out << p << ": no cycle served the query (the collector is terminating)\n";
            return;
        }
        auto path = public_referrers(c.path_to_root(p, boundary));
        if (path.empty()) {
            out << p << (c.object_of(p).first ? ": held by nothing but the frames of this call: garbage once they are gone\n" : ": not a live managed object\n");
            return;
        }
        auto r = c.retained(p, boundary);
        out << p << " is held by\n";
        for (auto& r : path) {
            switch (r.from) {
                case referrer::kind::object: out << "  a " << r.type->name() << " at " << r.holder << ", the word at byte " << r.offset << '\n'; break;
                case referrer::kind::buffer: out << "  a buffer of " << r.type->name() << " at " << r.holder << ", the word at byte " << r.offset << '\n'; break;
                case referrer::kind::cell: out << "  a cell of a root_ptr in unmanaged memory (block " << r.holder << ", cell " << r.offset / sizeof(void*) << ")\n"; break;
                case referrer::kind::stack: out << "  a word on the stack of thread " << r.thread << ", at " << r.holder << (_own_stack(r.holder, boundary) ? " (this thread, above the call)\n" : "\n"); break;
                case referrer::kind::unique:
                    if (!r.type) {
                        out << "  the block of cells, a root while a cell of it is in use\n";
                    } else {
                        out << "  a unique_ptr: the " << r.type->name() << " at " << r.holder << " is its object\n";
                    }
                    break;
                case referrer::kind::weak: out << "  a weak_ptr's cell at " << r.holder << " (holds nothing)\n"; break;
            }
        }
        out << "and keeps alive " << r.objects << (r.objects == 1 ? " object, " : " objects, ") << r.bytes << " bytes, itself included\n";
    }

    auto collector::_write_heap_snapshot(uintptr_t boundary, string_view path, bool strings) noexcept -> expected<void, error_code> {
        const std::string name(path);   // the view is not terminated
        std::FILE* file = std::fopen(name.c_str(), "wb");
        if (!file) {
            return unexpected(error_code(errno, std::system_category()));
        }
        int failed = 0;
        _heap_snapshot(boundary, strings, [&](std::string_view text) {
            if (!failed && std::fwrite(text.data(), 1, text.size(), file) != text.size()) {
                failed = errno ? errno : EIO;
            }
        });
        if (std::fclose(file) != 0 && !failed) {
            failed = errno ? errno : EIO;
        }
        if (failed) {
            std::remove(name.c_str());   // no part of a snapshot left behind
            return unexpected(error_code(failed, std::system_category()));
        }
        return {};
    }

    auto collector::_heap_snapshot_text(uintptr_t boundary, bool strings) noexcept -> string {
        std::string text;
        _heap_snapshot(boundary, strings, [&](std::string_view part) {
            text += part;
        });
        return string(std::string_view(text));
    }

    auto collector::stepper::advance_to(phase p) noexcept -> phase {
        phase s;
        do {
            s = step();
        } while (s != p);
        return s;
    }
}
