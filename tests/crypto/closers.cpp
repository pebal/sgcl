//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto: the member of io's family of the streams that close (DESIGN 661,
// RULES §4 "Shared interfaces"; io's side: tests/io/closers.cpp). age's
// writer declares io::family::closer and meets its contract (with an
// async_close): its close writes the last chunk, the proof of the
// end. age's reader is a member too (DESIGN 871): its close ends the stream
// before its end, the identity, the key and its buffers let go of, its
// source left open. A PKCS #11 session closes with crypto::error: no member.
#include <tests/types.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/pkcs11.h>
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
using namespace sgcl::crypto;

namespace {
    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }
}

static_assert(sgcl::req::declares<age::writer, io::family::closer> && has_async_close<age::writer>);
static_assert(sgcl::req::declares<age::reader, io::family::closer> && has_async_close<age::reader>);
static_assert(!sgcl::req::declares<pkcs11::session, io::family::closer>);

// The writer closed through the requirement writes the last chunk: the file
// decrypts; a second close does nothing
TEST(CryptoClosers_Tests, AnAgeWriterClosedThroughTheRequirement) {
    auto id = age::identity::generate();
    io::buffer out;
    age::writer w(io::writer(out), id.to_recipient());
    ASSERT_TRUE(w.write("the last chunk is the proof of the end"));
    ASSERT_TRUE(close_it(w));
    EXPECT_TRUE(close_it(w));
    auto plain = age::decrypt(out.data(), id);
    ASSERT_TRUE(plain);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(plain->data()), plain->size()), "the last chunk is the proof of the end");
}

// The reader closed through the requirement: every later read is
// io::errc::closed, a second close does nothing, the source stays open
TEST(CryptoClosers_Tests, AnAgeReaderClosedThroughTheRequirement) {
    auto id = age::identity::generate();
    io::buffer in(age::encrypt(span<const byte>(reinterpret_cast<const byte*>("closed early"), 12), id.to_recipient()));
    age::reader r(io::reader(in), id);
    byte one[1];
    ASSERT_TRUE(r.read(span<byte>(one, 1)));
    ASSERT_TRUE(close_it(r));
    EXPECT_TRUE(close_it(r));
    auto after = r.read(span<byte>(one, 1));
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::make_error_code(io::errc::closed));
}
