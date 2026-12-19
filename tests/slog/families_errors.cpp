//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog and the family of the errors (DESIGN 655, 794: family::error, the
// `families` line): a record takes as a value any error of the library's,
// io::error as before and every other member now, written as the text of its
// message(), which a string of that text gives too; a program's error that
// declares the family the same way, and one that does not (a message() alone) is refused as
// before (tests/compile_fail would say; here the requirement in both
// directions). The members of the modules without a test program of their
// families (codec, compress, crypto, encoding, office, time) are checked
// here, where each of them is written.
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <tests/slog/common.h>
#include <sgcl/codec/error.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/req.h>
#include <sgcl/crypto/error.h>
#include <sgcl/encoding/error.h>
#include <sgcl/office/error.h>
#include <sgcl/time/error.h>

#include <concepts>
#include <string>
#include <system_error>
#include <utility>

using slog_test::text_of;

namespace {
    struct Declared {
        using families = sgcl::families<family::error>;   // DESIGN 734: the declaration is the line
        string message() const {
            return "the program's own failed";
        }
    };

    struct Undeclared {
        string message() const {
            return "not a member";
        }
    };

    // A type with a text of its own and the family: its to_string, as before
    // the error came in (a category before the error's)
    struct DeclaredWithText {
        using families = sgcl::families<family::error>;   // DESIGN 734: the declaration is the line
        string message() const {
            return "the message";
        }

        string to_string() const {
            return "the text";
        }
    };

    // The line a value gives from the message on, in the text form and in
    // JSON (the time before it is the clock's)
    template<class V>
    std::pair<std::string, std::string> written(const V& v) {
        auto [text, json] = slog_test::both([&](const slog::logger& lg) { lg.info("m", "e", v); });
        auto t = text.find(" msg=");
        auto j = json.find("\"msg\"");
        return {t == std::string::npos ? text : text.substr(t), j == std::string::npos ? json : json.substr(j)};
    }

    template<class E>
    void same_as_its_message(const E& e) {
        static_assert(req::declares<E, family::error>);
        auto as_error = written(e);
        auto as_text = written(std::string(e.message().as_string_view()));
        EXPECT_EQ(as_error.first, as_text.first);
        EXPECT_EQ(as_error.second, as_text.second);
    }
}

// The members of the modules below
static_assert(req::declares<codec::error, family::error>);
static_assert(req::declares<compress::error, family::error>);
static_assert(req::declares<crypto::error, family::error>);
static_assert(req::declares<encoding::error, family::error>);
static_assert(req::declares<office::error, family::error>);
static_assert(req::declares<time::error, family::error>);
static_assert(!req::declares<codec::errc, family::error> && !req::declares<compress::errc, family::error> && !req::declares<crypto::errc, family::error> && !req::declares<encoding::errc, family::error>);
static_assert(!req::declares<office::error::reason, family::error>);

// Each as it was: the sizes the ABI fixes, the == each had
static_assert(sizeof(codec::error) == 64 && sizeof(compress::error) == 64 && sizeof(crypto::error) == 24);
static_assert(sizeof(encoding::error) == 80 && sizeof(office::error) == 32 && sizeof(time::error) == 16);
static_assert(std::equality_comparable<codec::error> && std::equality_comparable<compress::error> && std::equality_comparable<crypto::error>);
static_assert(std::equality_comparable<encoding::error> && std::equality_comparable<office::error> && std::equality_comparable<time::error>);
static_assert(!std::equality_comparable_with<codec::error, compress::error>);
static_assert(std::is_nothrow_copy_constructible_v<codec::error> && std::is_nothrow_move_constructible_v<encoding::error>);

static_assert(req::declares<Declared, family::error>);
static_assert(!req::declares<Undeclared, family::error>);

TEST(SlogFamiliesErrors_Tests, AnyErrorIsWrittenAsItsMessage) {
    same_as_its_message(codec::error(codec::errc::checksum, 17));
    same_as_its_message(codec::error());   // "no error"
    same_as_its_message(compress::error(compress::errc::corrupt, 3, "gzip: CRC-32 mismatch"));
    same_as_its_message(crypto::error(crypto::errc::malformed, 4, "DER: length past the end"));
    same_as_its_message(encoding::error(encoding::errc::syntax, 0, "invalid character '*'"));
    same_as_its_message(office::error(office::error::reason::corrupt, "xl/workbook.xml", "B2", "a cell past the grid"));
    same_as_its_message(time::error("not a date", 5));
    same_as_its_message(number_error(number_error::reason::empty, 0));
    same_as_its_message(Declared());
    // A message with a quote, a new line and a byte past ASCII: escaped as
    // the same text is
    same_as_its_message(time::error("a \"quoted\"\nline \xC3\xA9", 0));
    // A moved-from one: what its move left, the same as the text of that
    codec::error moved(codec::errc::corrupt, 1, "x");
    codec::error to = std::move(moved);
    same_as_its_message(moved);
    same_as_its_message(to);
}

TEST(SlogFamiliesErrors_Tests, IoErrorAndAnErrorCodeAsBefore) {
    auto ioe = io::error(std::make_error_code(std::errc::no_such_file_or_directory), "open", "log.txt");
    auto a = written(ioe);
    auto b = written(std::string(ioe.message().as_string_view()));
    EXPECT_EQ(a.first, b.first);
    auto ec = std::make_error_code(std::errc::broken_pipe);
    EXPECT_EQ(written(ec).first, written(ec.message()).first);
}

// What says a text of its own is written by it, as before the family
TEST(SlogFamiliesErrors_Tests, ATextOfItsOwnComesFirst) {
    EXPECT_EQ(written(DeclaredWithText()).first, written(std::string("the text")).first);
}

// Several errors in one record, and an error in a group
TEST(SlogFamiliesErrors_Tests, ErrorsAmongOtherValues) {
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .utc = true});
    lg.info("m", "a", crypto::error(crypto::errc::malformed), "n", 1, "b", time::error("late"));
    auto line = text_of(out);
    EXPECT_NE(line.find("a=\"" + std::string(crypto::error(crypto::errc::malformed).message().as_string_view()) + "\""), std::string::npos) << line;
    EXPECT_NE(line.find("n=1"), std::string::npos) << line;
    EXPECT_NE(line.find("b=late"), std::string::npos) << line;
}
