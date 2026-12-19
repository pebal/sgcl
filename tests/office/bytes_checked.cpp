//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A bytes column read into, and written from, the program's own contiguous
// byte type through core's checked forms (package 1564): rows_as sets it at
// once by assign_bytes_checked, and a resize that leaves fewer bytes than the
// column's fails the row with type_mismatch, nothing copied; record_batch::of
// reads it by byte_data_checked, its data() and then its size(), so a data()
// that shrinks the count is seen. On 361f9c5fc rows_as copied the column's
// bytes into data() past the count the resize left, and of read size()
// first and copied that many bytes from data() after its code had shrunk the
// count. The test's block keeps sixteen bytes inline, so that a copy past its
// count stays inside it on either side (no undefined behaviour on the old
// code either).
#include <tests/office/common.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ranges>
#include <string>

#include <gtest/gtest.h>

namespace office_bytes_checked {
    constexpr std::byte Canary{0xEE};
    constexpr size_t Room = 16;

    // plain data of the test's own
    struct knobs {
        size_t keep = Room;        // what the block's resize keeps at most
        size_t shrink_to = Room;   // the count data() leaves
        int overwritten = 0;       // blocks destroyed with a byte past their count not the canary
        int resizes = 0;
    };
    knobs kn;

    struct block {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[Room];
        mutable size_t n = 0;

        block() {
            for (std::byte& b : buf) {
                b = Canary;
            }
        }
        block(const block&) = default;
        block& operator=(const block&) = default;
        ~block() {
            for (size_t i = n; i < Room; ++i) {
                if (buf[i] != Canary) {
                    ++kn.overwritten;
                    break;
                }
            }
        }

        std::byte* begin() {
            return buf;
        }
        std::byte* end() {
            return buf + n;
        }
        const std::byte* begin() const {
            return buf;
        }
        const std::byte* end() const {
            return buf + n;
        }

        std::byte* data() {
            return buf;
        }
        const std::byte* data() const {
            if (n > kn.shrink_to) {
                n = kn.shrink_to;   // the program's code at data(): the count shrinks, the bytes stay
            }
            return buf;
        }

        size_t size() const {
            return n;
        }

        void resize(size_t k) {
            ++kn.resizes;
            n = k < kn.keep ? k : kn.keep;
        }

        void push_back(std::byte x) {
            if (n < Room) {
                buf[n++] = x;
            }
        }

        void clear() {
            n = 0;
        }
    };
    static_assert(std::ranges::contiguous_range<block>);

    struct own {
        int64_t k = 0;
        block b;

        void describe(sgcl::field_list& f) {
            f.add("k", k);
            f.add("b", b);
        }
    };

    struct lib {
        int64_t k = 0;
        sgcl::vector<std::byte> b;

        void describe(sgcl::field_list& f) {
            f.add("k", k);
            f.add("b", b);
        }
    };

    std::string text_of(const sgcl::vector<std::byte>& v) {
        std::string s;
        for (std::byte b : v) {
            s.push_back(char(b));
        }
        return s;
    }

    struct read_outcome {
        int rows = 0;
        int mismatches = 0;
        std::string b;     // the first row's bytes, where it was read
        std::string what;
        int overwritten = 0;
        int resizes = 0;
    };

    // two rows, each a column of five bytes, read into the program's block
    // whose resize keeps `keep`
    SGCL_NOINLINE read_outcome read_with(size_t keep) {
        read_outcome o;
        off_frame([&] {
            sgcl::vector<lib> rows;
            for (int r = 0; r < 2; ++r) {
                lib w;
                w.k = r;
                for (char c : {'A', 'B', 'C', 'D', 'E'}) {
                    w.b.push_back(std::byte(c));
                }
                rows.push_back(w);
            }
            auto b = sgcl::office::record_batch::of(rows);
            ASSERT_TRUE(b) << b.error().message();
            kn = knobs{};
            kn.keep = keep;
            for (auto& r : b->rows_as<own>()) {
                ++o.rows;
                if (!r) {
                    o.mismatches += r.error().why() == sgcl::office::error::reason::type_mismatch;
                    o.what = std::string(r.error().message().as_string_view());
                } else if (o.b.empty()) {
                    o.b.assign(reinterpret_cast<const char*>(r->b.buf), r->b.n);
                }
            }
        });
        sgcl::collector::force_collect(true);
        o.overwritten = kn.overwritten;
        o.resizes = kn.resizes;
        kn = knobs{};
        return o;
    }

    // a row whose block holds "ABCDE" and whose data() leaves `shrink_to`
    // bytes, written by of and read back into a library vector
    SGCL_NOINLINE std::string write_with(size_t shrink_to) {
        std::string back;
        off_frame([&] {
            sgcl::vector<own> rows;
            own w;
            w.k = 7;
            for (char c : {'A', 'B', 'C', 'D', 'E'}) {
                w.b.push_back(std::byte(c));
            }
            rows.push_back(w);
            kn = knobs{};
            kn.shrink_to = shrink_to;
            auto b = sgcl::office::record_batch::of(rows);
            kn.shrink_to = Room;
            if (!b) {
                back = "refused: " + std::string(b.error().message().as_string_view());
                return;
            }
            for (auto& r : b->rows_as<lib>()) {
                back = r ? text_of(r->b) : "refused: " + std::string(r.error().message().as_string_view());
                break;
            }
        });
        sgcl::collector::force_collect(true);
        kn = knobs{};
        return back;
    }
}

// rows_as, a column of five bytes into the program's block whose resize
// keeps two: the first row fails with type_mismatch after its one resize
// (the rows end at a failed row), no byte past the count written. On 361f9c5fc the rows were read with the five bytes
// copied past the count of two, over the canary. The control, a resize that
// keeps the column's length: the five bytes, nothing past the count touched
// (request 01795401074527058000-readers-checked-23336 on the old code: rows 2,
// no mismatch, a canary overwritten in 6 blocks)
TEST(OfficeBytesChecked, RowsAsRefusesAResizeThatLeavesFewerBytes) {
    using namespace office_bytes_checked;
    const read_outcome shortened = read_with(2);
    std::printf("rows_as, a resize keeping 2 of 5 bytes: rows %d mismatches %d resizes %d overwritten %d %s\n", shortened.rows, shortened.mismatches,
                shortened.resizes, shortened.overwritten, shortened.what.c_str());
    EXPECT_EQ(shortened.rows, 1);
    EXPECT_EQ(shortened.mismatches, 1) << shortened.what;
    EXPECT_NE(shortened.what.find("its resize left fewer"), std::string::npos) << shortened.what;
    EXPECT_EQ(shortened.resizes, 1);
    EXPECT_EQ(shortened.overwritten, 0) << "a byte written past the count the resize left";

    const read_outcome whole = read_with(Room);
    EXPECT_EQ(whole.rows, 2);
    EXPECT_EQ(whole.mismatches, 0) << whole.what;
    EXPECT_EQ(whole.b, "ABCDE");
    EXPECT_EQ(whole.overwritten, 0);
}

// record_batch::of, a row whose block of five bytes shrinks its count to one
// at data(): the column holds the one byte the type holds after its code. On
// 361f9c5fc it held five, the count read before data() (the same request:
// "ABCDE"). The control: the five bytes
TEST(OfficeBytesChecked, OfReadsTheCountAfterData) {
    using namespace office_bytes_checked;
    const std::string shrunk = write_with(1);
    std::printf("record_batch::of, data() shrinking 5 bytes to 1: written \"%s\"\n", shrunk.c_str());
    EXPECT_EQ(shrunk, "A");
    EXPECT_EQ(write_with(Room), "ABCDE");
}
