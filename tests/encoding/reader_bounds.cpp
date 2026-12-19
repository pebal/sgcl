//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The streams of yaml, toml, ini and dotenv read within a bound (DESIGN
// 1456, item 2): a stream of comment lines longer than the default bound of
// the text (64 MiB) is refused with limit_exceeded, the stream asked for no
// more than the bound and one byte. The old code read the whole stream,
// with no bound (a reader of 160 MiB of comments took 488 MiB at the peak,
// the design review's probe V-A3), and parsed it. This file uses the
// default options alone, so that it builds against the old code too
// (pitfall 15); the bound's own forms are in reader_bound_limits.cpp.
#include <tests/encoding/common.h>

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
#include <cstring>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // A stream of `total` bytes of comment lines of 64 bytes ("#aaa…a\n"),
    // which every one of the four formats reads as a document of nothing,
    // counting what it hands out
    class comment_lines final : public io::mixin::reader<comment_lines> {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit comment_lines(size_t total) noexcept : _left(total) {}

        expected<size_t, io::error> read(span<byte> out) {
            const size_t k = std::min(out.size(), _left);
            for (size_t i = 0; i < k; ++i) {
                const size_t at = (handed + i) % 64;
                out[i] = byte(at == 0 ? '#' : at == 63 ? '\n' : 'a');
            }
            _left -= k;
            handed += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(span<byte>(out.data(), out.size()));
        }

        size_t handed = 0;

    private:
        size_t _left;
    };

    constexpr size_t DefaultBound = size_t(64) << 20;   // the siblings' text bound (icalendar, vcard)
    constexpr size_t Offered = DefaultBound + (size_t(64) << 10);

    template<class F>
    void refused_past_the_default(const char* name, F parse) {
        tracked_ptr<comment_lines> source = make_tracked<comment_lines>(Offered);
        io::reader in(source);
        auto r = parse(in);
        ASSERT_FALSE(r.has_value()) << name << ": a stream past the default bound was read and parsed";
        EXPECT_EQ(r.error().code(), errc::limit_exceeded) << name;
        EXPECT_LE(source->handed, DefaultBound + 1) << name;
    }
}

TEST(ReaderBounds, AStreamPastTheDefaultBoundIsRefused) {
    refused_past_the_default("yaml", [](const io::reader& in) { return yaml::parse(in); });
    refused_past_the_default("toml", [](const io::reader& in) { return toml::parse(in); });
    refused_past_the_default("ini", [](const io::reader& in) { return ini::parse(in); });
    refused_past_the_default("dotenv", [](const io::reader& in) { return dotenv::parse(in); });
}

TEST(ReaderBounds, AStreamPastTheDefaultBoundIsRefusedByATask) {
    auto task = async::spawn([]() -> async::task<int> {
        int ok = 0;
        {
            tracked_ptr<comment_lines> source = make_tracked<comment_lines>(Offered);
            auto r = co_await yaml::async_parse(io::reader(source));
            ok += !r && r.error().code() == errc::limit_exceeded && source->handed <= DefaultBound + 1;
        }
        {
            tracked_ptr<comment_lines> source = make_tracked<comment_lines>(Offered);
            auto r = co_await toml::async_parse(io::reader(source));
            ok += !r && r.error().code() == errc::limit_exceeded && source->handed <= DefaultBound + 1;
        }
        {
            tracked_ptr<comment_lines> source = make_tracked<comment_lines>(Offered);
            auto r = co_await ini::async_parse(io::reader(source));
            ok += !r && r.error().code() == errc::limit_exceeded && source->handed <= DefaultBound + 1;
        }
        {
            tracked_ptr<comment_lines> source = make_tracked<comment_lines>(Offered);
            auto r = co_await dotenv::async_parse(io::reader(source));
            ok += !r && r.error().code() == errc::limit_exceeded && source->handed <= DefaultBound + 1;
        }
        co_return ok;
    }());
    EXPECT_EQ(task.wait(), 4);
    async::scheduler::stop();
}
