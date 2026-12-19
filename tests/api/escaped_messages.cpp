//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Every error type whose message() writes text from outside (lint_rules_grep
// E13; DESIGN 1036) escapes it as RULES 4 "Errors" says: "text from outside
// goes into it through detail::escape_controls, which keeps valid UTF-8 and
// writes as \xHH what a terminal or a log would act on (control characters,
// the controls of bidirectional text, line and paragraph separators) and
// bytes that are not UTF-8". The text fed through the public path that fills
// each member: an SGR sequence (ESC [ 3 1 m), CR LF, U+2028 (E2 80 A8), the
// letter z with a dot above (C5 BC, valid UTF-8) and a lone FF (no UTF-8).
// Derived by hand from that sentence, byte by byte:
//   ESC  -> \x1B, then "[31m" kept (printable ASCII)
//   CR   -> \x0D, LF -> \x0A (control characters)
//   E2 80 A8 -> \xE2\x80\xA8 (the line separator, each byte of its UTF-8)
//   C5 BC    -> kept as it is (valid UTF-8, no control)
//   FF       -> \xFF (not UTF-8)
#include <tests/types.h>

#include <sgcl/async/pool.h>
#include <sgcl/async/supervisor.h>
#include <sgcl/codec/error.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/mapper.h>
#include <sgcl/crypto/error.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/math/graph.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/office/error.h>
#include <sgcl/time/error.h>
#include <sgcl/txt/transliterate.h>

#include <chrono>
#include <string>

using namespace sgcl;

namespace {
    // The text from outside and its escaped form (the derivation above)
    string raw() {
        return string("\x1b[31m\r\n\xE2\x80\xA8\xC5\xBC\xFF");
    }
    const std::string Escaped = "\\x1B[31m\\x0D\\x0A\\xE2\\x80\\xA8" "\xC5\xBC" "\\xFF";

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }
}

TEST(ApiEscapedMessages, TimeError) {
    // escaped once where the sentence is stored (the constructor)
    EXPECT_EQ(text(time::error(raw(), 3).message()), Escaped);
    EXPECT_EQ(time::error(raw(), 3).offset(), 3u);
    const string plain("no such day");
    EXPECT_EQ(time::error(plain).message(), plain);
}

TEST(ApiEscapedMessages, TxtTransformError) {
    EXPECT_EQ(text(txt::transform_error(0, raw()).message()), Escaped);
    EXPECT_EQ(text(txt::transform_error(txt::transform_error::reason::limit_exceeded, 7, raw()).message()), Escaped);
    // A parse failure quoting the rules' text: a property name no script,
    // category or other name of Unicode's goes by, "Zz" ESC "Q" CR LF U+202E
    // (E2 80 AE, the right-to-left override) and the letter z with a dot above
    // (C5 BC). The sentence is the parser's, the name escaped as RULES 4
    // "Errors" says, derived by hand byte by byte: "Zz" kept, ESC -> \x1B,
    // "Q" kept, CR -> \x0D, LF -> \x0A (control characters), E2 80 AE ->
    // \xE2\x80\xAE (a control of bidirectional text, each byte of its UTF-8),
    // C5 BC kept (valid UTF-8, no control)
    auto t = txt::transliterator::from_rules(string("[:Zz\x1bQ\r\n\xE2\x80\xAE\xC5\xBC:] > a;"));
    ASSERT_FALSE(t);
    EXPECT_EQ(text(t.error().message()),
              "a property no script, category or other name of Unicode's goes by: "
              "Zz\\x1BQ\\x0D\\x0A\\xE2\\x80\\xAE" "\xC5\xBC");
}

TEST(ApiEscapedMessages, AsyncPoolError) {
    EXPECT_EQ(text(async::pool_error(async::pool_error::reason::failed, raw()).message()), "the resource could not be made: " + Escaped);
}

TEST(ApiEscapedMessages, AsyncSupervisorError) {
    const duration within = std::chrono::seconds(1);
    const async::supervisor_error e(raw(), raw(), 3, within);
    EXPECT_EQ(text(e.message()), "the child " + Escaped + " ended more than 3 times within " + text(within.to_string()) + ": " + Escaped);
}

TEST(ApiEscapedMessages, CodecError) {
    EXPECT_EQ(text(codec::error(codec::errc::corrupt, 5, raw()).message()), "offset 5: " + Escaped);
}

TEST(ApiEscapedMessages, CompressError) {
    EXPECT_EQ(text(compress::error(compress::errc::corrupt, 5, raw()).message()), "offset 5: " + Escaped);
}

TEST(ApiEscapedMessages, MapperError) {
    EXPECT_EQ(text(mapper_error(mapper_error::reason::refused, raw(), raw()).message()), Escaped + ": " + Escaped);
    EXPECT_EQ(text(mapper_error(mapper_error::reason::unknown_field, raw()).message()), Escaped + ": no such entry");
}

TEST(ApiEscapedMessages, CryptoError) {
    EXPECT_EQ(text(crypto::error(crypto::errc::malformed, raw()).message()), Escaped);
    EXPECT_EQ(text(crypto::error(crypto::errc::malformed, 9, raw()).message()), "offset 9: " + Escaped);
}

TEST(ApiEscapedMessages, EncodingError) {
    encoding::error e(encoding::errc::invalid_value, 5, raw());
    e.set_path(raw());
    EXPECT_EQ(text(e.message()), "offset 5 " + Escaped + ": " + Escaped);
    EXPECT_EQ(e.path(), raw());   // the member stays the bytes given
}

TEST(ApiEscapedMessages, IoError) {
    const io::error e(io::errc::closed, "read", raw());
    EXPECT_EQ(text(e.message()), "read " + Escaped + ": " + io::make_error_code(io::errc::closed).message());
    EXPECT_EQ(e.path(), raw());
}

TEST(ApiEscapedMessages, MathCycleError) {
    math::cycle_error e;
    e.cycle.push_back(raw());
    e.cycle.push_back(string("b"));
    EXPECT_EQ(text(e.message()), "math: the graph has a cycle: " + Escaped + " -> b -> " + Escaped);
}

TEST(ApiEscapedMessages, GrpcError) {
    const net::grpc::error e(net::grpc::code::internal, raw());
    EXPECT_EQ(text(e.message()), text(net::grpc::to_string(net::grpc::code::internal)) + ": " + Escaped);
}

TEST(ApiEscapedMessages, OAuth2Error) {
    EXPECT_EQ(text(net::oauth2::error(raw(), raw()).message()), Escaped + ": " + Escaped);
    EXPECT_EQ(text(net::oauth2::error(raw(), string()).message()), Escaped);
}

TEST(ApiEscapedMessages, S3Error) {
    EXPECT_EQ(text(net::s3::error(raw(), raw(), 403).message()), Escaped + ": " + Escaped + " (403)");
}

TEST(ApiEscapedMessages, OfficeError) {
    EXPECT_EQ(text(office::error(office::error::reason::corrupt, raw(), raw(), raw()).message()), Escaped + " " + Escaped + ": " + Escaped);
}
