//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An authenticate taking the user as a const string&, the form before DESIGN 972:
// a compile-time error naming the form, never a store whose own
// operation the table leaves out without a word
// expect: imap_backend: authenticate takes the user as string_view and the password as string_view
#include <tests/net/compile_fail/imap_old_store.h>

struct OldStore : NewFormStore {
    using NewFormStore::store;
    using NewFormStore::expunge;
    bool authenticate(const sgcl::string& u, sgcl::string_view p) { return inner.authenticate(u, p); }
};

int main() {
    return bind_store<OldStore>();
}
