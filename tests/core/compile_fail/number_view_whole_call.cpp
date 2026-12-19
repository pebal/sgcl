//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A view of a number given to a whole call, where it would turn every
// number of the value: an error (a view of a number is given at an entry).
// expect: a view of a number, a bool or an enum is given at an entry
#include <sgcl/core/mapper.h>
#include <sgcl/encoding.h>

using namespace sgcl;

struct box {
    double width = 0;
    void describe(field_list& f) {
        f.add("width", width);
    }
};

int main() {
    auto length = mapper_view<double>({{"in", [](double v) { return v / 72; }}});
    auto text = encoding::json::stringify(box{}, length);
    return int(text->size());
}
