//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The field table's reader, a loop over the tables and arrays open since
// package 1213 (DESIGN 545, 1213; the rules lint's G2 rows of
// detail/codec.h): a broker's table at the reader's depth, TableDepth (32)
// levels of values and tables, read on a thread of exactly 128 KB
// (tests/common/small_stack.h); one level past it, and 10 000, refused as a
// malformed frame. The depths as the reader counts them (each table one
// level, each value in it another): t_15, fifteen tables in the outer one,
// puts the innermost at 30; t_16 at 32, past the limit. {"a": a_k} puts a_0
// at k + 1 and its value at k + 2: a_29 reads, a_30 does not.
#include <tests/types.h>
#include <tests/net/amqp/server.h>
#include <tests/common/small_stack.h>

#include <string>

using namespace amqp_test;

namespace {
    // t_0 = {}, t_k = {"k": t_(k-1)}, `x` beside each "k"
    amqp::table table_chain(int n, bool with_values = false) {
        amqp::table t;
        for (int k = 1; k <= n; ++k) {
            if (with_values) {
                t = amqp::table{{"x", amqp::field(int32_t(k))}, {"k", amqp::field(t)}, {"s", amqp::field("after")}};
            } else {
                t = amqp::table{{"k", amqp::field(t)}};
            }
        }
        return t;
    }

    // a_0 = [1], a_k = [a_(k-1), k]
    amqp::field array_chain(int n) {
        amqp::field a = amqp::field(vector<amqp::field>{amqp::field(int32_t(1))});
        for (int k = 1; k <= n; ++k) {
            a = amqp::field(vector<amqp::field>{a, amqp::field(int32_t(k))});
        }
        return a;
    }

    std::string written(const amqp::table& t) {
        std::string b;
        ad::AmqpWriter w(b);
        w.table(t);
        return b;
    }
}

TEST(AmqpRecursionRows, TablesAtTheLimitOnASmallStack) {
    const amqp::table t15 = table_chain(15, true), t16 = table_chain(16, true);
    const amqp::table a29 = {{"a", array_chain(29)}}, a30 = {{"a", array_chain(30)}};
    const std::string b15 = written(t15), b16 = written(t16), b29 = written(a29), b30 = written(a30);
    const std::string far = written(table_chain(10000));
    bool ok15 = false, same15 = false, ok16 = true, ok29 = false, same29 = false, ok30 = true, ok_far = true, done15 = false;
    small_stack::on_stack([&] {
        ad::AmqpReader r15(b15);
        auto back15 = r15.table();
        ok15 = r15.ok;
        done15 = r15.done();
        same15 = back15 == t15;
        ad::AmqpReader r16(b16);
        (void)r16.table();
        ok16 = r16.ok;
        ad::AmqpReader r29(b29);
        auto back29 = r29.table();
        ok29 = r29.ok;
        same29 = back29 == a29;
        ad::AmqpReader r30(b30);
        (void)r30.table();
        ok30 = r30.ok;
        ad::AmqpReader rf(far);
        (void)rf.table();
        ok_far = rf.ok;
    }, 128 * 1024);
    EXPECT_TRUE(ok15);
    EXPECT_TRUE(done15);
    EXPECT_TRUE(same15);
    EXPECT_FALSE(ok16);
    EXPECT_TRUE(ok29);
    EXPECT_TRUE(same29);
    EXPECT_FALSE(ok30);
    EXPECT_FALSE(ok_far);
}

// A table cut anywhere inside its nests does not read, and a value of a
// nest read alone (value) is the same as inside a table
TEST(AmqpRecursionRows, CutNestsAndValues) {
    const amqp::table t = table_chain(6, true);
    const std::string b = written(t);
    for (size_t n = 0; n < b.size(); ++n) {
        ad::AmqpReader cut(std::string_view(b).substr(0, n));
        (void)cut.table();
        EXPECT_FALSE(cut.ok) << n;
    }
    std::string vb;
    ad::AmqpWriter w(vb);
    const amqp::field a = array_chain(5);
    w.value(a);
    ad::AmqpReader r(vb);
    const amqp::field back = r.value(0);
    EXPECT_TRUE(r.ok);
    EXPECT_TRUE(r.done());
    EXPECT_TRUE(back == a);
    std::string tb;
    ad::AmqpWriter tw(tb);
    tw.value(amqp::field(t));
    ad::AmqpReader tr(tb);
    EXPECT_TRUE(tr.value(0) == amqp::field(t));
    EXPECT_TRUE(tr.ok && tr.done());
}
