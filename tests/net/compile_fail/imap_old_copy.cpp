//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A copy taking the names as const string&, the form before DESIGN 972:
// a compile-time error naming the form, never a store whose own
// operation the table leaves out without a word
// expect: imap_backend: copy takes the user and the two names as string_view
#include <tests/net/compile_fail/imap_old_store.h>

struct OldStore : NewFormStore {
    using NewFormStore::store;
    using NewFormStore::expunge;
    auto copy(sgcl::string_view u, const sgcl::string& f, const sgcl::vector<uint32_t>& x, const sgcl::string& t) { return inner.copy(u, f, x, t); }
};

int main() {
    return bind_store<OldStore>();
}
