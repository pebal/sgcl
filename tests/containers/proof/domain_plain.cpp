//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 (domain.h): the plain kind, an array of T in
// a union (int: trivially copyable and trivially default constructible), and
// the type contract of a vector of byte.
#include <tests/containers/proof/domain.h>

TEST(InplaceVectorProof, DomainOfThePlainKind) {
    inplace_vector_proof::run_domain<int>("int");
}

// The type's promises for elements of byte, whose vector also declares bytes
// and makes a slice only by an explicit construction (README, Rules 3 and 4):
// the type contract of checked<std::byte, N>, checked where the class is made
static_assert(sgcl_contract::checked<std::byte, 4>::type_contract() && sgcl_contract::checked<std::byte, 0>::type_contract());

// operator_cmp.md (2): two chars ordered as unsigned char on every platform
static_assert(sgcl::inplace_vector<char, 1>{char(-1)} > sgcl::inplace_vector<char, 1>{char(1)});
