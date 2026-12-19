//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text bound of yaml, toml and ini (options::max_size) and of dotenv
// (options::max_text_size), as icalendar's and vcard's max_size (DESIGN
// 1456, item 2): a text of the bound's bytes is read, one past it refused
// with limit_exceeded, given directly (at offset 0, 1:1) or by a stream (no
// place, no more than the bound and one byte asked of it); the read's
// memory is linear in the stream; what each format's writer writes reads
// back under the default options.
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/encoding/dotenv.h>
#include <sgcl/encoding/ini.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>

#include <algorithm>
#include <cstddef>
#include <string>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // A text handed out 7 bytes a read, counting what it hands out
    class pieces final : public io::mixin::reader<pieces> {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit pieces(std::string text) : _text(std::move(text)) {}

        expected<size_t, io::error> read(span<byte> out) {
            const size_t k = std::min({out.size(), _text.size() - handed, size_t(7)});
            for (size_t i = 0; i < k; ++i) {
                out[i] = byte(_text[handed + i]);
            }
            handed += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(span<byte>(out.data(), out.size()));
        }

        size_t handed = 0;

    private:
        std::string _text;
    };

    // `total` bytes of comment lines of 64 bytes, in reads as large as asked
    class comment_lines final : public io::mixin::reader<comment_lines> {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit comment_lines(size_t total) noexcept : _left(total) {}

        expected<size_t, io::error> read(span<byte> out) {
            const size_t k = std::min(out.size(), _left);
            for (size_t i = 0; i < k; ++i) {
                const size_t at = (_given + i) % 64;
                out[i] = byte(at == 0 ? '#' : at == 63 ? '\n' : 'a');
            }
            _left -= k;
            _given += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(span<byte>(out.data(), out.size()));
        }

    private:
        size_t _left;
        size_t _given = 0;
    };

    // n bytes of comment lines, the last one cut to fit
    std::string comments(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            const size_t at = i % 64;
            s += at == 0 ? '#' : at == 63 ? '\n' : 'a';
        }
        if (!s.empty()) {
            s.back() = '\n';
        }
        return s;
    }

    constexpr size_t Bound = 1000;

    // The text of `bound` bytes and one under are read, one over refused,
    // given directly and by a stream; the field's name in the message
    template<class F>
    void at_the_bound(const char* name, const char* field, F parse) {
        for (size_t n : {Bound - 1, Bound, Bound + 1}) {
            const std::string text = comments(n);
            auto direct = parse(string_view(text), Bound);
            tracked_ptr<pieces> source = make_tracked<pieces>(text);
            auto streamed = parse(io::reader(source), Bound);
            if (n <= Bound) {
                EXPECT_TRUE(direct.has_value()) << name << " " << n;
                EXPECT_TRUE(streamed.has_value()) << name << " " << n;
                continue;
            }
            ASSERT_FALSE(direct.has_value()) << name;
            EXPECT_EQ(direct.error().code(), errc::limit_exceeded) << name;
            EXPECT_EQ(direct.error().offset(), 0u) << name;
            EXPECT_EQ(direct.error().message(), sgcl::string("1:1: a text past " + std::string(field))) << name;
            ASSERT_FALSE(streamed.has_value()) << name;
            EXPECT_EQ(streamed.error().code(), errc::limit_exceeded) << name;
            EXPECT_EQ(streamed.error().message(), sgcl::string("a text past " + std::string(field))) << name;
            EXPECT_FALSE(streamed.error().io_error().has_value()) << name;
            EXPECT_LE(source->handed, Bound + 1) << name;
        }
    }

    template<class T>
    typename T::options bounded(size_t max) {
        typename T::options o;
        o.max_size = max;
        return o;
    }
}

TEST(ReaderBoundLimits, ATextAtTheBoundIsReadOnePastItRefused) {
    at_the_bound("yaml", "max_size", []<class In>(const In& in, size_t max) { return yaml::parse(in, bounded<yaml>(max)); });
    at_the_bound("toml", "max_size", []<class In>(const In& in, size_t max) { return toml::parse(in, bounded<toml>(max)); });
    at_the_bound("ini", "max_size", []<class In>(const In& in, size_t max) { return ini::parse(in, bounded<ini>(max)); });
    at_the_bound("dotenv", "max_text_size", []<class In>(const In& in, size_t max) {
        dotenv::options o;
        o.max_text_size = max;
        return dotenv::parse(in, o);
    });
}

TEST(ReaderBoundLimits, ATaskReadsTheBoundAndRefusesOnePastIt) {
    auto task = async::spawn([]() -> async::task<int> {
        int ok = 0;
        for (size_t n : {Bound, Bound + 1}) {
            const bool fits = n <= Bound;
            {
                tracked_ptr<pieces> s = make_tracked<pieces>(comments(n));
                auto r = co_await yaml::async_parse(io::reader(s), bounded<yaml>(Bound));
                ok += fits ? r.has_value() : !r && r.error().code() == errc::limit_exceeded && s->handed <= Bound + 1;
            }
            {
                tracked_ptr<pieces> s = make_tracked<pieces>(comments(n));
                auto r = co_await toml::async_parse(io::reader(s), bounded<toml>(Bound));
                ok += fits ? r.has_value() : !r && r.error().code() == errc::limit_exceeded && s->handed <= Bound + 1;
            }
            {
                tracked_ptr<pieces> s = make_tracked<pieces>(comments(n));
                auto r = co_await ini::async_parse(io::reader(s), bounded<ini>(Bound));
                ok += fits ? r.has_value() : !r && r.error().code() == errc::limit_exceeded && s->handed <= Bound + 1;
            }
            {
                tracked_ptr<pieces> s = make_tracked<pieces>(comments(n));
                dotenv::options o;
                o.max_text_size = Bound;
                auto r = co_await dotenv::async_parse(io::reader(s), o);
                ok += fits ? r.has_value()
                           : !r && r.error().code() == errc::limit_exceeded && r.error().message() == "a text past max_text_size" &&
                                 s->handed <= Bound + 1;
            }
        }
        co_return ok;
    }());
    EXPECT_EQ(task.wait(), 8);
    async::scheduler::stop();
}

TEST(ReaderBoundLimits, DotenvsValuesBoundIsNotTheTexts) {
    // max_size bounds the values made, not the text: a text of comments
    // far past it reads
    dotenv::options o;
    o.max_size = 10;
    const std::string text = comments(4096) + "A=1\n";
    auto r = dotenv::parse(string_view(text), o);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->get("A", ""), "1");
}

TEST(ReaderBoundLimits, TheDefaultsAreTheSiblings) {
    EXPECT_EQ(yaml::options().max_size, size_t(64) << 20);
    EXPECT_EQ(toml::options().max_size, size_t(64) << 20);
    EXPECT_EQ(ini::options().max_size, size_t(64) << 20);
    EXPECT_EQ(dotenv::options().max_text_size, size_t(64) << 20);
    EXPECT_EQ(dotenv::options().max_size, size_t(16) << 20);   // unchanged: the values'
    EXPECT_EQ(icalendar::options().max_size, size_t(64) << 20);
}

TEST(ReaderBoundLimits, WhatTheWritersWriteReadsBackUnderTheDefaults) {
    // a document of each format, of many entries, to_string and read back
    // by the text and by a stream, every option at its default
    vector<toml::member> tm;
    std::string dv;
    std::string iv = "[s]\n";
    vector<yaml> ys;
    for (int i = 0; i < 2000; ++i) {
        const std::string key = "k" + std::to_string(i);
        tm.push_back(toml::member{sgcl::string(key), toml(int64_t(i))});
        dv += key + "=v" + std::to_string(i) + "\n";
        iv += key + " = v" + std::to_string(i) + "\n";
        ys.push_back(yaml(sgcl::string(key)));
    }
    const toml t = toml::table(tm);
    const yaml y = yaml::sequence(ys);
    const auto d = dotenv::parse(string_view(dv));
    ASSERT_TRUE(d.has_value());
    const auto made = ini::parse(string_view(iv));
    ASSERT_TRUE(made.has_value());
    const ini ii = *made;
    const std::string ts(t.to_string().as_string_view());
    const std::string ys_text(y.to_string().as_string_view());
    const std::string is(ii.to_string().as_string_view());
    const std::string ds(d->to_string().as_string_view());
    auto t2 = toml::parse(string_view(ts));
    ASSERT_TRUE(t2.has_value());
    EXPECT_TRUE(*t2 == t);
    auto y2 = yaml::parse(string_view(ys_text));
    ASSERT_TRUE(y2.has_value());
    EXPECT_TRUE(*y2 == y);
    auto i2 = ini::parse(string_view(is));
    ASSERT_TRUE(i2.has_value());
    EXPECT_TRUE(*i2 == ii);
    auto d2 = dotenv::parse(string_view(ds));
    ASSERT_TRUE(d2.has_value());
    EXPECT_EQ(d2->size(), d->size());
    auto t3 = toml::parse(io::reader(make_tracked<pieces>(ts)));
    ASSERT_TRUE(t3.has_value());
    EXPECT_TRUE(*t3 == t);
    auto y3 = yaml::parse(io::reader(make_tracked<pieces>(ys_text)));
    ASSERT_TRUE(y3.has_value());
    EXPECT_TRUE(*y3 == y);
    auto i3 = ini::parse(io::reader(make_tracked<pieces>(is)));
    ASSERT_TRUE(i3.has_value());
    EXPECT_TRUE(*i3 == ii);
    auto d3 = dotenv::parse(io::reader(make_tracked<pieces>(ds)));
    ASSERT_TRUE(d3.has_value());
    EXPECT_EQ(d3->size(), d->size());
}

// The read of a stream is linear in it: the text gathered by doubling and
// made into one string (at most about 3 bytes held a byte read, Debug; a
// line of 64 bytes the unit), the document of comments nothing
namespace {
    template<class F>
    void read_linear(F parse) {
        EXPECT_MEMORY_LINEAR([](size_t n) { return n; },
                             [&](size_t n) {
                                 tracked_ptr<comment_lines> source = make_tracked<comment_lines>(n * 64);
                                 return parse(io::reader(source)).has_value();
                             },
                             memory_linearity::Options{.peak_per_unit = 4 * 64, .allocated_per_unit = 5 * 64});
    }
}

TEST(ReaderBoundLimits, YamlReadOfAStreamIsLinearInMemory) {
    read_linear([](const io::reader& in) { return yaml::parse(in); });
}

TEST(ReaderBoundLimits, TomlReadOfAStreamIsLinearInMemory) {
    read_linear([](const io::reader& in) { return toml::parse(in); });
}

TEST(ReaderBoundLimits, IniReadOfAStreamIsLinearInMemory) {
    read_linear([](const io::reader& in) { return ini::parse(in); });
}

TEST(ReaderBoundLimits, DotenvReadOfAStreamIsLinearInMemory) {
    read_linear([](const io::reader& in) { return dotenv::parse(in); });
}
