//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A checked store taking the user as a const string& (the form before
// DESIGN 972), beside the plain store in the new form:
// a compile-time error naming the form, never a store whose own
// operation the table leaves out without a word
// expect: imap_backend: the checked store takes the user and the name as string_view
#include <tests/net/compile_fail/imap_old_store.h>

struct OldStore : NewFormStore {
    using NewFormStore::store;
    using NewFormStore::expunge;
    auto store(const sgcl::string& u, sgcl::string_view n, const sgcl::vector<imap::flag_update>& c, uint32_t v) { return inner.store(u, n, c, v); }
};

int main() {
    return bind_store<OldStore>();
}
