//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding: the members of io's family of the streams that close (DESIGN
// 661, RULES §4 "Shared interfaces"; io's side: tests/io/closers.cpp). The
// encoders (base64, base32, hex, ascii85, quoted-printable) and hex's dumper
// list io::family::closer in their families line and meet its
// contract, with an async_close: close writes the last group and
// leaves the writer underneath open. The decoders have no close: they are
// outside.
#include <tests/types.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/io/family.h>
#include <sgcl/io/stream.h>

#include <string>


// The structural questions the families' contracts answer (io/family.h): a
// type with the method, declared or not; the async half is no family
template<class T>
constexpr bool has_close = sgcl::io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>>; };

template<class T>
concept has_async_read = requires(std::remove_cvref_t<T>& t, const sgcl::slice<sgcl::byte>& b) { { t.async_read(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

template<class T>
concept has_async_write = requires(std::remove_cvref_t<T>& t, const sgcl::slice<const sgcl::byte>& b) { { t.async_write(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    template<class T>
    constexpr bool member = sgcl::req::declares<T, io::family::closer> && has_async_close<T>;

    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }
}

static_assert(member<base64::encoder> && member<base32::encoder> && member<hex::encoder> && member<hex::dumper>);
static_assert(member<ascii85::encoder> && member<quoted_printable::encoder>);
static_assert(!sgcl::req::declares<base64::decoder, io::family::closer>);
static_assert(!sgcl::req::declares<hex::decoder, io::family::closer>);
static_assert(!sgcl::req::declares<base64, io::family::closer>);

// The handles stay one word
static_assert(sizeof(base64::encoder) == sizeof(void*) && sizeof(hex::dumper) == sizeof(void*) && sizeof(quoted_printable::encoder) == sizeof(void*));

// Closed through the requirement, an encoder writes its last group with the
// padding; a second close does nothing; the writer underneath stays open
TEST(EncodingClosers_Tests, AnEncoderClosedThroughTheRequirement) {
    io::buffer out;
    auto e = base64::standard.encoder_to(io::writer(out));
    ASSERT_TRUE(e.write("ab"));
    EXPECT_EQ(out.text(), "");
    ASSERT_TRUE(close_it(e));
    EXPECT_TRUE(e.is_closed());
    EXPECT_EQ(out.text(), "YWI=");   // RFC 4648 §10: "fo" is "Zm8=", the same shape
    EXPECT_TRUE(close_it(e));
    ASSERT_TRUE(out.write("!"));
    EXPECT_EQ(out.text(), "YWI=!");
}
