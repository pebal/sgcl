//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The installed library used as a program uses it (install_check.cmake):
// core's single headers, a container, make_tracked and a collection, and an
// exception the library throws from its own code caught by its type (in a
// shared library: the type visible, DESIGN 580). It includes none of the
// optional headers, and so has none of their units (DESIGN 931): no
// dictionary, no table of a multi-byte encoding, no CJK collation, no tz
// database built in, whether the library is static or shared
// (tables.cpp is the program that includes them)
#include <sgcl/core/collector.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/encoding.h>
#include <sgcl/txt/segment.h>

#include <cstdio>

struct Node {
    int value = 0;
    sgcl::tracked_ptr<Node> next;
};

int main() {
    sgcl::root_ptr<Node> head = sgcl::make_tracked<Node>();
    head->next = sgcl::make_tracked<Node>();
    head->next->value = 2;
    sgcl::vector<int> numbers;
    for (int i = 0; i < 1000; ++i) {
        numbers.push_back(i);
    }
    sgcl::collector::force_collect(true);
    bool caught = false;
    try {
        (void)sgcl::encoding::uuid(sgcl::string("not a uuid"));   // src/encoding/uuid.cpp
    } catch (const sgcl::bad_expected_access<sgcl::encoding::error>&) {
        caught = true;
    } catch (...) {
    }
#if defined(_WIN32) && defined(SGCL_SHARED)
    bool none = true;   // Windows' DLL holds the units and registers them at its load (DESIGN 931, UNTESTED)
#else
    bool none = !sgcl::txt::has_dictionary(sgcl::txt::script::thai) &&
                !sgcl::txt::has_tables(sgcl::txt::encoding::shift_jis) &&
                !sgcl::txt::collator(sgcl::string("zh")).tailored() &&
                sgcl::time::detail::embedded_zones().load() == nullptr;
#endif
    if (!none) {
        std::fputs("install_check: a unit of an optional header in a program that includes none\n", stderr);
    }
    return caught && none && head->next->value == 2 && numbers.size() == 1000 && numbers[999] == 999 ? 0 : 1;
}
