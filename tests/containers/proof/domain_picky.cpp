//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): trivially copyable elements kept
// as bytes whose constructors write the slot and may throw (the try of
// _make_at: the slot zeroed where it is zeroed, a T made there again).
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfBytesWhoseConstructorThrows) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Picky<int>>("Picky<int>");
}

TEST(InplaceVectorProof, DomainOfZeroedBytesWhoseConstructorThrows) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Picky<int64_t>>("Picky<int64_t>");
}
