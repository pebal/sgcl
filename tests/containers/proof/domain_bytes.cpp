//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): trivially copyable elements kept
// as bytes and ended by the size, not zeroed (Tc) and zeroed (Word).
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfBytesEndedBySize) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Tc>("Tc");
}

TEST(InplaceVectorProof, DomainOfZeroedBytesEndedBySize) {
    inplace_vector_proof::run_domain<inplace_vector_proof::Word>("Word");
}
