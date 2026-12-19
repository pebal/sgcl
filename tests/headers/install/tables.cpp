//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The installed library's optional headers (install_check.cmake, DESIGN 931):
// a program that includes one has its unit, taken from the archive of the
// optional headers' units (lib/libsgcl_tables.a) by the reference of this
// file, whether the library is static or shared: the dictionary of Thai,
// the tables of the Japanese encodings, the Chinese collation and the tz
// database are all registered before main (main.cpp is the program that
// includes none of them)
#include <sgcl/time/tzdata.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/collation/zh.h>
#include <sgcl/txt/dictionaries/thai.h>
#include <sgcl/txt/encoding.h>
#include <sgcl/txt/encodings/japanese.h>
#include <sgcl/txt/segment.h>

#include <cstdio>

int main() {
    bool all = sgcl::txt::has_dictionary(sgcl::txt::script::thai) &&
               sgcl::txt::has_tables(sgcl::txt::encoding::shift_jis) &&
               sgcl::txt::collator(sgcl::string("zh")).tailored() &&
               sgcl::time::detail::embedded_zones().load() != nullptr;
    if (!all) {
        std::fputs("install_check_tables: an optional header included and its unit not in the program\n", stderr);
    }
    return all ? 0 : 1;
}
