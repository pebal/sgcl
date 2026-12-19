//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): elements with a destructor of
// their own, ended by destroy_at, every operation of which may throw:
// zeroed (a pointer word) and kept as bytes without zeroing (an int word).
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfZeroedElementsThatThrow) {
    inplace_vector_proof::run_domain<inplace_vector_proof::E<true, true, true>>("E<zeroed, copy, throws>");
}

TEST(InplaceVectorProof, DomainOfBytesElementsThatThrow) {
    inplace_vector_proof::run_domain<inplace_vector_proof::E<false, true, true>>("E<bytes, copy, throws>");
}
