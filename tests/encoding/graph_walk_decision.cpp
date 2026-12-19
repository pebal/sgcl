//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools decide before a container's walk whether reading its
// elements may run the program's code (graph_walk_code, package 1560). The
// decision asks a record type's default view, whose first ask builds the
// type's table: the program's default constructor and describe, inside the
// element of an enclosing walk. That call is counted and the open values
// read again before the container is walked (review D1): a default
// constructor that destroys the enclosing element throws std::logic_error,
// and nothing of the destroyed container is given. On 3af9c684d the call was
// counted by nothing: the walk went on over the destroyed list and the
// enclosing vector's emptied count, and debug_string returned a text.
// Each case runs in a child process of its own: a type's table is built once
// a process.
#include <tests/types.h>

#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/graph.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

using namespace sgcl;
using namespace sgcl::encoding;

namespace graph_walk_decision {
    // plain data of the test's own
    struct state_t {
        void* outer = nullptr;
        bool armed = false;
        bool fired = false;
        int read = 0;   // the items' ids the text gave
    };
    state_t st;

    // A plain record whose default constructor, armed, clears the vector
    // that holds the record holding its list: its first default construction
    // is the build of its type's table, which the decision asks
    struct item {
        int64_t id = 0;

        item();
        explicit item(int64_t i) : id(i) {}
        item(const item&) = default;
        item& operator=(const item&) = default;

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    struct box {
        int64_t n = 0;
        sgcl::list<item> l;

        void describe(field_list& f) {
            f.add("n", n);
            f.add("l", l);
        }
    };

    struct top {
        sgcl::vector<box> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    item::item() {
        if (st.armed) {
            st.armed = false;
            st.fired = true;
            static_cast<sgcl::vector<box>*>(st.outer)->clear();
        }
    }

    struct outcome {
        bool threw = false;
        bool fired = false;
        std::string text;
        std::string what;
    };

    outcome run_debug_string() {
        outcome o;
        top t;
        for (int b = 0; b < 3; ++b) {
            box x;
            x.n = b;
            for (int i = 0; i < 4; ++i) {
                x.l.push_back(item(int64_t(1000 + 10 * b + i)));
            }
            t.v.push_back(x);
        }
        st = state_t{&t.v, true, false, 0};
        try {
            o.text = std::string(debug_string(t).as_string_view());
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        o.fired = st.fired;
        st = state_t{};
        return o;
    }
}

TEST(GraphWalkDecision, ADefaultConstructorTheDecisionRunsIsCounted) {
    using namespace graph_walk_decision;
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    const outcome o = run_debug_string();
                    EXPECT_TRUE(o.fired) << "the item's table was built before the call: the decision never asked it";
                    EXPECT_TRUE(o.threw) << "debug_string returned: " << o.text;
                    EXPECT_EQ(o.text.find("1000"), std::string::npos) << o.text;
                    std::printf("fired %d threw %d: %s; text: %s\n", int(o.fired), int(o.threw), o.what.c_str(), o.text.c_str());
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}
