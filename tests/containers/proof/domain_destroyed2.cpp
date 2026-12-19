//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): elements with a destructor of
// their own: move only (erase(c, c[j]) without a copy, the moves of the
// vector) and zeroed with nothing that throws (_make_at without its try).
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfMoveOnlyElements) {
    inplace_vector_proof::run_domain<inplace_vector_proof::E<true, false, true>>("E<zeroed, move only, throws>");
}

TEST(InplaceVectorProof, DomainOfZeroedElementsThatNeverThrow) {
    inplace_vector_proof::run_domain<inplace_vector_proof::E<true, true, false>>("E<zeroed, copy, nothrow>");
}
