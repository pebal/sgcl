//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A uid_validity taking the name as a const string&, the form before DESIGN 972:
// a compile-time error naming the form, never a store whose own
// operation the table leaves out without a word
// expect: imap_backend: uid_validity takes the user and the name as string_view
#include <tests/net/compile_fail/imap_old_store.h>

struct OldStore : NewFormStore {
    using NewFormStore::store;
    using NewFormStore::expunge;
    auto uid_validity(sgcl::string_view u, const sgcl::string& n) { return inner.uid_validity(u, n); }
};

int main() {
    return bind_store<OldStore>();
}
