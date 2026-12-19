//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program of core, built for one variant of the library and linked with
// the other (tests/CMakeLists.txt: abi_mix_plain_on_sim, abi_mix_sim_on_plain):
// it must fail to link, the linker naming the tag of the variant it was
// built for (sgcl/core/detail/settings.h: SGCL_ABI_SYMBOL, its _sim field)
#include <sgcl/core.h>

int main() {
    sgcl::vector<int> v = {1, 2, 3};
    return int(v.size()) - 3;
}
