// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py, case 30): a header a precompiled header holds
// (DESIGN 1290). The plugin's compile of the precompiled header walks it whole; a unit compiled with that header
// (src/held.cxx) walks only what it makes of the header and its own declarations. Each finding below lies at a line of
// this header and is given by a unit, never by the header's compile alone: a plugin that skips what the unit makes of
// the header, or reads a unit-wide set without the unit's part, loses it. Each line with an "expect:" comment says
// what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>

#include <functional>
#include <stdexcept>
#include <vector>

namespace sgcl::fixture_held {
    struct HeldPeer {
        int n = 0;
        void touch() {}
    };

    // 1. a specialization of the header's template that the unit makes: its instantiation is the unit's
    template<class T>
    class held_box {
    public:
        int size() const { return int(items.size()); }

    private:
        std::vector<T> items;  // expect: C1: held_box<tracked_ptr<HeldPeer>>, which src/held.cxx makes
    };

    // 2. a body the unit instantiates of a member of a specialization the header made (held_count names it)
    template<class T>
    struct held_list {
        int size() const { return 0; }
        void put(const T& v) {
            std::vector<T> copy;  // expect: C1: put's body, which only src/held.cxx instantiates
            copy.push_back(v);
        }
    };
    using held_peers = held_list<tracked_ptr<HeldPeer>>;
    inline int held_count(const held_peers& l) { return l.size(); }

    // 3. a default member initializer the unit instantiates, of a specialization the header made (its size named)
    template<class T>
    class held_hook {
    public:
        bool set() const { return bool(call); }

    private:
        std::function<void()> call = [keep = T()] { (void)keep; };  // expect: C4: the initializer src/held.cxx instantiates
    };
    using held_hooks = held_hook<tracked_ptr<HeldPeer>>;
    inline constexpr unsigned long held_hook_size = sizeof(held_hooks);

    // 4. what the header makes managed decides a place of the unit (src/held.cxx's UnitPointer)
    struct HeldMade {
        int n = 0;
    };
    inline tracked_ptr<HeldMade> held_made() { return make_tracked<HeldMade>(); }

    // 5. what the unit makes managed decides places of the header: P1 at a field, D3 in a destructor
    struct HeldLater {
        int n = 0;
    };
    struct HeldPointer {
        HeldLater* at = nullptr;  // expect: P1: src/held.cxx makes HeldLater managed
    };
    struct HeldDying {
        tracked_ptr<HeldPeer> peer;
        ~HeldDying() {
            peer->touch();  // expect: D3: src/held.cxx makes HeldDying managed
        }
    };

    // 6. a function of the header the unit calls: E4 of the unit follows its body (src/held.cxx's unit_calls)
    inline int held_throws(int x) {
        if (x < 0) throw std::runtime_error("negative");  // expect: none: not noexcept
        return x;
    }

    // 7. a function the header declares and uses and a unit defines (src/held_defines.cxx): that unit walks the
    // header whole, so that the header's caller reads the body it gives
    int held_defined(int x);
    inline int held_caller(int x) noexcept {
        return held_defined(x);  // expect: E4, E7: src/held_defines.cxx's body throws; E7: undecided where no unit holds it
    }

    // 8. a mark on a line of the header, the finding the unit's instantiation gives there
    template<class T>
    class held_marked {
    public:
        int size() const { return int(items.size()); }

    private:
        std::vector<T> items;  // rules-lint: ok a fixture of a mark on a line of a precompiled header  // expect: C1/marked
    };

    // 9. M1's detail names the handle whose state a record is, a handle of the header; src/held.cxx makes the state
    struct HeldState {
        std::vector<char> buffer;  // expect: M1: the state of the handle held_handle, made by src/held.cxx
    };

    class held_handle {  // expect: H4, H5
        friend struct sgcl::detail::HandleWord;

    public:
        held_handle() = default;

    private:
        tracked_ptr<HeldState>& _handle_word() noexcept { return _s; }
        const tracked_ptr<HeldState>& _handle_word() const noexcept { return _s; }

        tracked_ptr<HeldState> _s;
    };

    // 11. explicit instantiations src/held.cxx writes: of a held function template, of a held member template, and
    // of a specialization the header made (its member's body); the unit has no declaration of them (fix round 1)
    template<class T>
    int held_counted(const T& v) {
        std::vector<T> in;  // expect: C1: held.cxx's explicit instantiation of held_counted
        in.push_back(v);
        return int(in.size());
    }
    struct HeldHolder {
        template<class T>
        void keep(const T& v) {
            std::vector<T> copy;  // expect: C1: held.cxx's explicit instantiation of HeldHolder::keep
            copy.push_back(v);
        }
    };
    template<class T>
    struct HeldNamed {
        void put(const T& v) {
            std::vector<T> copy;  // expect: C1: held.cxx's explicit instantiation of the specialization made here
            copy.push_back(v);
        }
    };
    inline constexpr unsigned long held_named_size = sizeof(HeldNamed<tracked_ptr<HeldPeer>>);

    // 12. a pure virtual function with a body src/held_pure.cxx gives, called through the virtual dispatch: no use
    // clang marks, so that unit walks the header whole (fix round 1)
    struct HeldPure {
        virtual ~HeldPure() = default;
        virtual int run(int x) = 0;
    };
    inline int held_pure_call(HeldPure& p) noexcept {
        return p.run(1);  // expect: E4, E7: src/held_pure.cxx's body throws; E7 from the units without it
    }

    // 13. R4 (package 1275): a file of the header, opened by a function of the header named open, whose method
    // number() another unit holds. held_open_throws is a place of the header alone: the header's compile gives its R4,
    // decided by held_throws' body, which the header holds; a method of the open object is no throw in either walk.
    // src/held.cxx's unit_open is decided only through held_throws' body, which the unit reads by its call
    struct HeldFile {
        int fd = -1;
        int number() const;  // not noexcept, its body in another unit
        void close() { fd = -1; }
    };
    inline expected<HeldFile, int> open(int id) {
        if (id < 0) return unexpected(id);
        return HeldFile{id};
    }
    inline int held_open_throws(int id) {
        auto f = open(id);  // expect: R4: a throw between open and close, decided by held_throws: the header's own
        if (!f) return -1;
        const int n = f->number();
        held_throws(id);
        f->close();
        return n;
    }

    // 10. a place of the header alone: the header's compile gives it; a unit under a header the plugin did not compile
    // with these settings (no mark, other directories) walks the header whole and gives it itself
    struct HeldOwn {
        std::vector<tracked_ptr<HeldPeer>> peers;  // expect: C1: the header's own
    };
}
