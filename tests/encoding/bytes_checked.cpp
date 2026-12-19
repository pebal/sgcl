//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A bytes field of the program's own contiguous byte type, read and written
// by protobuf and avro through core's checked forms (package 1564).
//
// The readers set it at once by core's assign_bytes_checked: its resize, its
// data() and its size(), the reader's test after each, and a resize that
// leaves fewer bytes than the field's refused (errc::type_mismatch), nothing
// copied. On 361f9c5fc the readers set such a field with no optional above it
// by core's plain assign_bytes, which copied the field's bytes into data()
// past the count the resize left.
//
// The writers read it by core's byte_data_checked: its data() and then its
// size(), the writer's test after each. A data() that shrinks the count is
// seen by the size() read after it, and the writer writes the bytes the type
// holds once its code has run. On 361f9c5fc protobuf's and avro's writers
// read size() first and copied that many bytes from data() after its code had
// shrunk the count.
//
// The test's block keeps sixteen bytes inline, so that a copy past its count
// stays inside it on either side (no undefined behaviour on the old code
// either): a byte past the count is a canary the old copy overwrote, and a
// byte the old writer wrote past the count is still in the block.
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <ranges>
#include <string>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace bytes_checked {
    constexpr std::byte Canary{0xEE};
    constexpr size_t Room = 16;

    // plain data of the test's own
    struct knobs {
        size_t keep = Room;          // what the block's resize keeps at most (a short resize below the field's length)
        size_t shrink_to = Room;     // the count data() leaves (its code shrinking the block)
        int overwritten = 0;         // blocks destroyed with a byte past their count not the canary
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

    // the message read and written with the program's block
    struct own {
        int64_t k = 0;
        block b;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("b", b).number(2);
        }
    };

    // the same fields, the bytes a library vector
    struct lib {
        int64_t k = 0;
        sgcl::vector<std::byte> b;

        void describe(field_list& f) {
            f.add("k", k).number(1);
            f.add("b", b).number(2);
        }
    };

    sgcl::vector<std::byte> bytes_of(const char* s) {
        sgcl::vector<std::byte> v;
        for (const char* q = s; *q; ++q) {
            v.push_back(std::byte(*q));
        }
        return v;
    }

    std::string text_of(const sgcl::vector<std::byte>& v) {
        std::string s;
        for (std::byte b : v) {
            s.push_back(char(b));
        }
        return s;
    }

    own block_of(const char* s) {
        own o;
        o.k = 7;
        for (const char* q = s; *q; ++q) {
            o.b.push_back(std::byte(*q));
        }
        return o;
    }

    const char* const Schema = R"({"type":"record","name":"m","fields":[{"name":"k","type":"long"},{"name":"b","type":"bytes"}]})";

    avro_schema schema() {
        return value_of(avro_schema::parse(string(Schema)));
    }

    lib five() {
        lib w;
        w.k = 7;
        w.b = bytes_of("ABCDE");
        return w;
    }

    struct read_outcome {
        bool ok = false;
        bool mismatch = false;
        std::string b;
        std::string what;
        int overwritten = 0;
        int resizes = 0;
    };

    enum class reader : uint8_t { pb_decode, avro_decode };
    const char* name_of(reader r) {
        return r == reader::pb_decode ? "protobuf::decode" : "avro::decode";
    }

    SGCL_NOINLINE read_outcome read_with(reader r, size_t keep) {
        read_outcome o;
        off_frame([&] {
            const lib w = five();
            const vector<byte> wire = r == reader::pb_decode ? protobuf::encode(w) : avro::encode(w, schema());
            kn = knobs{};
            kn.keep = keep;
            auto take = [&](const auto& got) {
                o.ok = got.has_value();
                if (got) {
                    o.b.assign(reinterpret_cast<const char*>(got->b.buf), got->b.n);
                } else {
                    o.mismatch = got.error().code() == errc::type_mismatch;
                    o.what = std::string(got.error().message().as_string_view());
                }
            };
            if (r == reader::pb_decode) {
                take(protobuf::decode<own>(wire.as_span()));
            } else {
                take(avro::decode<own>(wire.as_span(), schema()));
            }
        });
        collector::force_collect(true);
        o.overwritten = kn.overwritten;
        o.resizes = kn.resizes;
        kn = knobs{};
        return o;
    }

    enum class writer : uint8_t { pb_encode, pb_to_json, avro_encode };
    const char* name_of(writer w) {
        return w == writer::pb_encode ? "protobuf::encode" : w == writer::pb_to_json ? "protobuf::to_json" : "avro::encode";
    }

    // the field written from a block holding "ABCDE" whose data() leaves
    // `shrink_to` bytes, read back into a library vector
    SGCL_NOINLINE std::string write_with(writer w, size_t shrink_to) {
        std::string back;
        off_frame([&] {
            const own o = block_of("ABCDE");
            kn = knobs{};
            kn.shrink_to = shrink_to;
            switch (w) {
                case writer::pb_encode: {
                    const vector<byte> wire = protobuf::encode(o);
                    kn.shrink_to = Room;
                    auto r = protobuf::decode<lib>(wire.as_span());
                    back = r ? text_of(r->b) : "refused: " + std::string(r.error().message().as_string_view());
                    break;
                }
                case writer::pb_to_json: {
                    const json doc = protobuf::to_json(o);
                    kn.shrink_to = Room;
                    auto r = protobuf::from_json<lib>(doc);
                    back = r ? text_of(r->b) : "refused: " + std::string(r.error().message().as_string_view());
                    break;
                }
                default: {
                    const vector<byte> wire = avro::encode(o, schema());
                    kn.shrink_to = Room;
                    auto r = avro::decode<lib>(wire.as_span(), schema());
                    back = r ? text_of(r->b) : "refused: " + std::string(r.error().message().as_string_view());
                    break;
                }
            }
        });
        collector::force_collect(true);
        kn = knobs{};
        return back;
    }
}

// The readers, a field of five bytes into the program's block whose resize
// keeps two: refused with errc::type_mismatch, its one resize, no byte past
// its count written. On 361f9c5fc both readers set the field by its resize
// and one copy of all five bytes, which overwrote the canary past the count
// of two and returned the value (request
// 01795401100738446000-readers-checked-23627). The control, a resize that keeps the
// field's length: the five bytes read, nothing past the count touched
TEST(BytesChecked, AReaderRefusesAResizeThatLeavesFewerBytes) {
    using namespace bytes_checked;
    for (reader r : {reader::pb_decode, reader::avro_decode}) {
        const read_outcome shortened = read_with(r, 2);
        std::printf("%s, a resize keeping 2 of 5 bytes: ok %d mismatch %d resizes %d overwritten %d %s\n", name_of(r), int(shortened.ok), int(shortened.mismatch),
                    shortened.resizes, shortened.overwritten, shortened.what.c_str());
        EXPECT_FALSE(shortened.ok) << name_of(r);
        EXPECT_TRUE(shortened.mismatch) << name_of(r) << " " << shortened.what;
        EXPECT_NE(shortened.what.find("its resize left fewer"), std::string::npos) << shortened.what;
        EXPECT_EQ(shortened.resizes, 1) << name_of(r);
        EXPECT_EQ(shortened.overwritten, 0) << name_of(r) << ": a byte written past the count the resize left";

        const read_outcome whole = read_with(r, Room);
        EXPECT_TRUE(whole.ok) << name_of(r) << " " << whole.what;
        EXPECT_EQ(whole.b, "ABCDE") << name_of(r);
        EXPECT_EQ(whole.overwritten, 0) << name_of(r);
    }
}

// The writers, a block of five bytes whose data() shrinks its count to one:
// the field written holds the one byte the type holds after its code (read
// back into a library vector). On 361f9c5fc protobuf's encode and to_json
// and avro's encode read the count of five first and wrote five bytes from
// data() after it had shrunk the count (request
// 01795401100738446000-readers-checked-23627: "ABCDE" from each). The control, a data() that leaves the count: the
// five bytes
TEST(BytesChecked, AWriterReadsTheCountAfterData) {
    using namespace bytes_checked;
    for (writer w : {writer::pb_encode, writer::pb_to_json, writer::avro_encode}) {
        const std::string shrunk = write_with(w, 1);
        std::printf("%s, data() shrinking 5 bytes to 1: written \"%s\"\n", name_of(w), shrunk.c_str());
        EXPECT_EQ(shrunk, "A") << name_of(w);
        EXPECT_EQ(write_with(w, Room), "ABCDE") << name_of(w);
    }
}
