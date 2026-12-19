//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A revision taking the user and the name as const string&, the form before DESIGN 972:
// a compile-time error naming the form, never a store whose own
// operation the table leaves out without a word
// expect: imap_backend: revision takes the user and the name as string_view
#include <tests/net/compile_fail/imap_old_store.h>

struct OldStore : NewFormStore {
    using NewFormStore::store;
    using NewFormStore::expunge;
    uint64_t revision(const sgcl::string& u, const sgcl::string& n) { return inner.revision(u, n); }
};

int main() {
    return bind_store<OldStore>();
}
