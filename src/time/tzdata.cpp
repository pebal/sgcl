//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/tzdata.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/time/detail/posix_rule.h>
#include <sgcl/time/detail/tzdata_tables.h>
#include <sgcl/time/detail/tzif.h>
#include <sgcl/time/error.h>
#include <sgcl/time/tzdata.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::time::detail::tzdata {
    const Name* find(std::string_view name) noexcept {
        size_t lo = 0, hi = sizeof(Names) / sizeof(Names[0]);
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            std::string_view here(Names[mid].name);
            if (here < name) {
                lo = mid + 1;
            } else if (name < here) {
                hi = mid;
            } else {
                return &Names[mid];
            }
        }
        return nullptr;
    }

    expected<tracked_ptr<ZoneData>, error> load(const string& name) noexcept {
        const Name* found = find(std::string_view(name));
        if (!found) {
            std::string text = "unknown time zone \"";
            sgcl::detail::append_escaped_controls(text, std::string_view(name));   // a name from outside (RULES §4 "Errors")
            text += '"';
            return unexpected(error(string(text)));
        }
        Reader r{Records[found->record]};
        // the thread's own buffers, plain memory kept between loads
        thread_local TzifData file;
        file.version = 2;
        file.at.clear();
        file.type_of.clear();
        size_t types = size_t(r.next());
        file.types.resize(types);
        for (size_t i = 0; i < types; ++i) {
            uint64_t v = r.next();
            uint64_t abbreviation = r.next();
            file.types[i].offset = int32_t(unzigzag(v >> 1));
            file.types[i].dst = (v & 1) != 0;
            file.types[i].abbreviation = Abbreviations[abbreviation];
        }
        size_t transitions = size_t(r.next());
        file.at.reserve(transitions);
        file.type_of.reserve(transitions);
        int64_t t = 0;
        for (size_t i = 0; i < transitions; ++i) {
            uint64_t v = r.next();
            uint64_t step = v / types;
            t = i == 0 ? unzigzag(step) : t + int64_t(step);
            file.at.push_back(t);
            file.type_of.push_back(uint8_t(v % types));
        }
        size_t footer = size_t(r.next());
        file.footer = Footers[footer];
        // the footers read once a thread, plain data kept for its life
        thread_local std::vector<optional<PosixRule>> rules(sizeof(Footers) / sizeof(Footers[0]));
        optional<PosixRule>& rule = rules[footer];
        if (!rule && footer != 0) {
            auto read = read_posix(std::string_view(file.footer));
            if (!read) {
                return unexpected(read.error());   // never: every footer is one the system's files had
            }
            rule = std::move(*read);
        }
        return build_zone(name, file, rule);
    }

    std::vector<std::string> names() noexcept {
        std::vector<std::string> out;
        out.reserve(sizeof(Names) / sizeof(Names[0]));
        for (const Name& n : Names) {
            out.push_back(n.name);
        }
        return out;
    }
}
