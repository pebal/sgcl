//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/detail/regex_program.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::txt::detail {
    // The compiler's program into managed memory (DESIGN 1378): the facts as
    // they are, the instructions and the group names one copy each into a
    // block asked for at their exact count, the classes and their items into
    // two blocks reserved once from the program, the required run a string
    // (none when the program has none). Each block is the engine's size class
    // or pages that hold what was asked (KeptProgram's comment: up to twice
    // the elements' bytes just past a class's edge). The program it is made from is the compile's own
    // and is freed by the call that made it
    void KeptProgram::assign(const Program& p) noexcept {
        static_cast<ProgramFacts&>(*this) = p;
        insts = sgcl::vector<Inst>(p.insts.begin(), p.insts.end());
        names = p.names.empty() ? sgcl::vector<GroupName>() : sgcl::vector<GroupName>(p.names.begin(), p.names.end());
        classes.clear();
        items.clear();
        if (!p.classes.empty()) {
            size_t all = 0;
            for (const CharClass& c : p.classes) {
                all += c.items.size();
            }
            classes.reserve(p.classes.size());
            if (all) {
                items.reserve(all);
            }
            for (const CharClass& c : p.classes) {
                add_class(c);
            }
        }
        required = p.required.empty() ? sgcl::string() : sgcl::string(p.required);
    }

    void KeptProgram::add_class(const CharClass& c) noexcept {
        KeptClass k;
        k.ascii[0] = c.ascii[0];
        k.ascii[1] = c.ascii[1];
        k.first = uint32_t(items.size());
        k.count = uint32_t(c.items.size());
        k.negated = c.negated;
        k.fold = c.fold;
        for (const ClassItem& it : c.items) {
            items.push_back(it);
        }
        classes.push_back(k);
    }
}
