//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The program's store of the imap_old_*.cpp files: the contract in its form
// since DESIGN 972 (the user and the names a store reads as string_view), so
// that it declares the family and binds; each file adds one optional
// operation in the form before 972 (the user or a name a const string&),
// which make_backend_table refuses by its static_assert, naming the form
#pragma once

#include <sgcl/core/family.h>
#include <sgcl/net/family.h>
#include <sgcl/net/imap/backend.h>

namespace imap = sgcl::net::imap;

struct NewFormStore {
    using families = sgcl::families<sgcl::net::family::imap_backend>;
    imap::memory_backend inner;

    auto mailboxes(sgcl::string_view u) { return inner.mailboxes(u); }
    auto create(sgcl::string_view u, const sgcl::string& n, const sgcl::string& s) { return inner.create(u, n, s); }
    auto remove(sgcl::string_view u, sgcl::string_view n) { return inner.remove(u, n); }
    auto rename(sgcl::string_view u, sgcl::string_view f, const sgcl::string& t) { return inner.rename(u, f, t); }
    auto subscribe(sgcl::string_view u, const sgcl::string& n, bool on) { return inner.subscribe(u, n, on); }
    auto open(sgcl::string_view u, sgcl::string_view n) { return inner.open(u, n); }
    auto read(sgcl::string_view u, sgcl::string_view n, uint32_t uid) { return inner.read(u, n, uid); }
    auto store(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<imap::flag_update>& c) { return inner.store(u, n, c, 0); }
    auto expunge(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<uint32_t>& x) { return inner.expunge(u, n, x, 0); }
    auto append(sgcl::string_view u, sgcl::string_view n, const sgcl::string& m, const sgcl::vector<sgcl::string>& f,
                const sgcl::time::datetime& d) {
        return inner.append(u, n, m, f, d);
    }
};

// The value made of the store: the table's static_assert is reached here
template<class S>
int bind_store() {
    const imap::backend b{S{}};
    return int(b.has_authenticate());
}
