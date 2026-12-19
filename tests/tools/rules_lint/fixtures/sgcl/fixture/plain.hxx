// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a header of the fixture tree: a plain member that
// grows in a managed object (RULES 3.2, pitfall 34, DESIGN 873), code M1. The records here are made managed by
// src/plain.cxx (make_tracked written in src/), except MadeInTests, which only a unit of the tests makes, and
// NeverMade. A field whose type holds a growing std container in plain memory — by value, in an optional, a struct,
// a std::unique_ptr's object, a base — is listed unless `// plain: <reason>` stands at it or at the plain member
// inside it; a field a template parameter makes is its user's; the state of a one-word handle is named so. Each line with an "expect:" comment says what the lint must find; a line without,
// nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/vector.h>

#include <array>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace sgcl::fixture {
    struct Offsets {
        std::vector<uint32_t> at;
        int count = 0;
    };

    struct Fixed {
        int a = 0;
        std::array<int, 4> b = {};
    };

    // a plain member whose reason stands at it covers every record that holds it by value
    struct Lent {
        std::unique_ptr<char[]> block;   // plain: lent by the thread to a one-shot writing; a state never fills it
        int size = 0;
    };

    struct ReaderState {
        std::vector<char> text;                       // expect: M1
        std::string name;                             // expect: M1
        std::unique_ptr<uint32_t[]> offsets;          // expect: M1: an array a unique_ptr owns
        std::unique_ptr<Offsets> boxed;               // expect: M1: the object of a unique_ptr holds one
        Offsets inline_offsets;                       // expect: M1: a struct by value holds one
        optional<std::string> last;                   // expect: M1
        std::map<int, int> index;                     // expect: M1
        std::unordered_set<int> seen;                 // expect: M1
        std::vector<int> levels;                      // plain: measured, a reader of 100 levels keeps 400 B
        // the counts of a table that never grows past 16 entries
        // plain: fixed at 16 entries by the format, never grown by input
        std::vector<int> table;                       // expect: M2: the reason above names no test or measurement
        // plain:
        std::vector<int> unexplained;                 // expect: M1: a mark with no reason is no mark
        std::array<int, 4> small = {};                // expect: none: fixed size
        Fixed fixed;                                  // expect: none
        Lent lent;                                    // expect: none: the reason at its member
        vector<int> managed;                          // expect: none: sgcl::vector is managed
        int n = 0;
    };

    struct WriterCore {
        std::string text;                             // expect: M1: a base of a made record
    };

    struct WriterState final : WriterCore {
        tracked_ptr<ReaderState> reader;
    };

    template<class T>
    struct Node {
        T value;                                      // expect: none: the program's element
        std::vector<int> links;                       // expect: M1: the template wrote it
    };

    // a one-word handle and its state: M1's detail names the handle (the state's plain member is pitfall 34's case)
    struct HandleState {
        std::vector<char> buffer;                     // expect: M1: the state of the handle plain_handle
    };

    class plain_handle {   // expect: H4, H5
        friend struct sgcl::detail::HandleWord;

    public:
        plain_handle()
        : _s(make_tracked<HandleState>()) {
        }

    private:
        tracked_ptr<HandleState>& _handle_word() noexcept {
            return _s;
        }

        const tracked_ptr<HandleState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<HandleState> _s;
    };

    // a cycle through the object of a std::unique_ptr: a CycleB holds a std::string only back through its CycleA,
    // and what a field holds is the same in either order the unit's records are read (DESIGN 882): src/plain.cxx
    // makes the head before the tail of pair 1 and the tail before the head of pair 2
    struct CycleA1;
    struct CycleB1 {
        std::unique_ptr<CycleA1> a;
        int n = 0;
    };
    struct CycleA1 {
        CycleB1 b;
        std::string s;
    };
    struct CycleHead1 {
        CycleA1 head;                                 // expect: M1: CycleA1::s
    };
    struct CycleTail1 {
        CycleB1 tail;                                 // expect: M1: CycleA1::s through CycleB1::a, read after the head
    };

    struct CycleA2;
    struct CycleB2 {
        std::unique_ptr<CycleA2> a;
        int n = 0;
    };
    struct CycleA2 {
        CycleB2 b;
        std::string s;
    };
    struct CycleHead2 {
        CycleA2 head;                                 // expect: M1: CycleA2::s, read after the tail
    };
    struct CycleTail2 {
        CycleB2 tail;                                 // expect: M1: CycleA2::s through CycleB2::a
    };

    struct MadeInTests {
        std::vector<int> v;                           // expect: none: only a test makes it
    };

    struct NeverMade {
        std::vector<int> v;                           // expect: none: nothing makes it managed
    };
}
