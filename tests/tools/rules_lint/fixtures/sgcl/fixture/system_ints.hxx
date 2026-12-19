// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): S9 (information, package 1506; RULES 4 "Types"): a
// public declaration whose parameter or result is a descriptor, a user or group id or a signal number as a bare
// integer, by its type's spelling, its name, or the call of the system its body (src/system_ints.cxx) gives it to;
// and P5 (package 1506; RULES 5 "Checks"): the public functions whose text src/paths_nul.cxx follows to the system.
// Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#pragma once

#include <sgcl/core/aliases.h>

namespace sgcl::fixture_sysint {
    using uid_t = unsigned int;
    class file {
    public:
        int fd() const noexcept;                       // expect: S9: a descriptor by its name
        void set_owner(uid_t owner);                   // expect: S9: a user id by its type's spelling
        void raise_signal(int signo);                  // expect: S9: a signal number by its name
        void write_to(int target, const void* data);   // expect: S9: given to write as its descriptor
        int count() const noexcept;
        void resize(int size);
        bool closed() const noexcept;
    };
    int signal_number(int code);  // expect: S9: a signal number as the result, by the function's name
}

namespace sgcl::fixture_sysint::imap {
    int fetch_message(unsigned uid, unsigned uid_validity);  // none: an IMAP message's UID and UIDVALIDITY
    int read_from(int fd);                                    // expect: S9: a descriptor by its name, in imap too
}

namespace sgcl::fixture_paths {
    int open_raw(string_view path);
    int open_tested(string_view path);
    int remove_via(string_view path);
    int remove_tested_in_helper(string_view path);
    int count_bytes(string_view text);
    int open_joined(string_view dir);
    int open_appended(string_view dir);
    int open_appended_call(string_view dir);
    int open_joined_tested(string_view dir);
}
