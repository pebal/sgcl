// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): where a tracked word may not lie (RULES 3.1),
// codes C1, C2, C3, C5 and C6. Each line with an "expect:" comment says what the lint must find on it; a line
// without one must give nothing. Read by the lint, never compiled into a program.
#include <sgcl/core/core.h>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

using namespace sgcl;

struct Holder {
    string name;
};

struct Plain {
    int n;
};

namespace sgcl::inline v1::detail {
    // a deleter of the library's namespace over plain memory: not the deleter of sgcl::unique_ptr
    struct FixtureFree {
        void operator()(void* p) const noexcept { ::operator delete(p); }
    };
}

union Mixed {  // expect: C6
    tracked_ptr<int> p;
    long n;
    Mixed() : n(0) {}
    ~Mixed() {}
};

union Pointers {  // expect: none: two tracked words share nothing with data
    tracked_ptr<int> a;
    tracked_ptr<long> b;
    Pointers() : a() {}
    ~Pointers() {}
};

struct Fields {
    std::vector<string> names;  // expect: C1
    std::vector<int> numbers;   // expect: none
};

static string global_name;                // expect: C2
thread_local tracked_ptr<int> per_thread;  // expect: C2
static int counter;                        // expect: none
static root_ptr<int> global_root;          // expect: R1: a root lies anywhere (no C2), listed with its life (1506)
static box<string> global_box;             // expect: R1: so does a box (no C2), listed with its life (1506)

void take(const std::vector<string>& names);  // expect: C1

void placement() {
    std::vector<string> names;                  // expect: C1
    std::vector<int> numbers;                   // expect: none
    std::map<int, std::vector<Holder>> nested;  // expect: C1
    std::unique_ptr<Holder> owned;              // expect: C1
    std::unique_ptr<Holder, detail::FixtureFree> freed;  // expect: C1: any deleter but UniqueDeleter frees plain memory
    sgcl::unique_ptr<Holder> managed_owner;     // expect: none: sgcl::unique_ptr owns a managed object
    std::optional<tracked_ptr<int>> maybe;      // expect: none: the rules allow it
    std::vector<root_ptr<int>> roots;           // expect: none
    std::vector<box<string>> boxes;             // expect: none
    std::variant<int, string> either;           // expect: C6
    std::variant<int, double> numeric;          // expect: none
    Holder* held = new Holder{};                // expect: C3
    Plain* plain = new Plain{};                 // expect: none
    delete held;
    delete plain;
    (void)counter;
}

void throws_holder() {
    throw Holder{};  // expect: C5
}

void throws_plain() {
    throw Plain{};  // expect: none
}
