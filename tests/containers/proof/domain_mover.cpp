//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): elements trivially copy
// constructible and assignable with a move constructor of their own (DESIGN
// 1289 round 2): ended by the size, not trivially copyable.
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfAnElementWithItsOwnMove) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Mover<int>>("Mover<int>");
}

TEST(InplaceVectorProof, DomainOfAZeroedElementWithItsOwnMove) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Mover<int64_t>>("Mover<int64_t>");
}
