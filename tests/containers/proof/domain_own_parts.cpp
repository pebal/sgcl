//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): elements with some members
// trivial and others of their own, none trivially copyable nor ended by the
// size, so that the vector's own copy, move and assignments serve them, never
// the defaulted ones (DESIGN 1298, fix round 1).
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfAnElementWithItsOwnCopyAndATrivialMove) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Copier>("Copier");
}

TEST(InplaceVectorProof, DomainOfAnElementWithItsOwnCopyAssignment) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Assigner>("Assigner");
}

TEST(InplaceVectorProof, DomainOfAnElementThatKeepsItsAddress) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Anchored>("Anchored");
}
