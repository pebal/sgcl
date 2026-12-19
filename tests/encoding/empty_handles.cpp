//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The streams of encoding on an empty handle, and the places of encoding that
// keep a reader or a writer the program gives (DESIGN 782). A stream handle
// made by its default constructor, or a copy of one (base64, base32,
// ascii85 and hex encoder and decoder, hex::dumper, quoted_printable encoder
// and decoder): operator bool is false and == compares; every other
// operation, the forms of mixin::reader and mixin::writer included, throws
// std::logic_error at the call, an async form before a task is made. On
// b593a7d4d an own operation ended in SIGSEGV (a null state read; the assert
// of _get() is gone in Release), a provider's sync form threw the logic_error
// of an empty io value ("sgcl::io::writer: …", the wrong type) and its async
// form, noexcept, ended in std::terminate. The factories (encoder_to,
// decoder_from, dumper_to) and the readers and writers of json, csv and xml
// refuse an empty value with std::invalid_argument at the call; on
// b593a7d4d they took it.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/msgpack.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/vcard.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io/stream.h>

#include <stdexcept>
#include <string>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    struct Block {
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();

        slice<byte> out() const {
            return slice<byte>(block, block->data(), block->size());
        }

        slice<const byte> in() const {
            return slice<const byte>(block, block->data(), block->size());
        }
    };

    // The message of the exception E an operation throws, empty when it
    // throws none
    template<class E, class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const E& e) {
            return e.what();
        }
        return {};
    }

    std::string empty_message(const char* type) {
        return std::string("sgcl::encoding::") + type + ": an operation on an empty handle (default-constructed)";
    }

    io::writer some_writer() {
        return io::writer(io::buffer());
    }

    io::reader some_reader() {
        return io::reader(io::buffer());
    }

    // Every operation of an empty writer handle W and of its copy
    template<class W>
    void expect_empty_writer(const char* type) {
        Block b;
        W w;
        const W copy = w;
        EXPECT_FALSE(w);
        EXPECT_FALSE(copy);
        EXPECT_TRUE(w == copy);
        EXPECT_EQ(thrown<std::logic_error>([&] { return copy.write(b.in()); }), empty_message(type));
        EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_copy_from(some_reader()); }), empty_message(type));
        for (const W& h : {w, copy}) {
            EXPECT_THROW((void)h.write(b.in()), std::logic_error);
            EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
            EXPECT_THROW((void)h.write("x"), std::logic_error);
            EXPECT_THROW((void)h.write(byte(1)), std::logic_error);
            EXPECT_THROW((void)h.async_write("x"), std::logic_error);
            EXPECT_THROW((void)h.async_write(byte(1)), std::logic_error);
            EXPECT_THROW((void)h.close(), std::logic_error);
            EXPECT_THROW((void)h.async_close(), std::logic_error);
            EXPECT_THROW((void)h.is_closed(), std::logic_error);
            EXPECT_THROW((void)h.copy_from(some_reader()), std::logic_error);
            EXPECT_THROW((void)h.async_copy_from(some_reader()), std::logic_error);
        }
    }

    template<class R>
    void expect_empty_reader(const char* type) {
        Block b;
        R r;
        const R copy = r;
        EXPECT_FALSE(r);
        EXPECT_FALSE(copy);
        EXPECT_TRUE(r == copy);
        EXPECT_EQ(thrown<std::logic_error>([&] { return copy.read(b.out()); }), empty_message(type));
        EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_read_all(); }), empty_message(type));
        for (const R& h : {r, copy}) {
            EXPECT_THROW((void)h.read(b.out()), std::logic_error);
            EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
            EXPECT_THROW((void)h.last_error(), std::logic_error);
            EXPECT_THROW((void)h.read_full(b.out()), std::logic_error);
            EXPECT_THROW((void)h.async_read_full(b.out()), std::logic_error);
            EXPECT_THROW((void)h.read_all(), std::logic_error);
            EXPECT_THROW((void)h.async_read_all(), std::logic_error);
            EXPECT_THROW((void)h.read_all_text(), std::logic_error);
            EXPECT_THROW((void)h.async_read_all_text(), std::logic_error);
            EXPECT_THROW((void)h.copy_to(some_writer()), std::logic_error);
            EXPECT_THROW((void)h.async_copy_to(some_writer()), std::logic_error);
        }
    }
}

// An empty handle's async forms throw at the call: not noexcept; operator
// bool and == stay noexcept
static_assert(!noexcept(std::declval<const base64::encoder&>().async_write(std::declval<const slice<const byte>&>())));
static_assert(!noexcept(std::declval<const base64::encoder&>().async_write(byte(1))));
static_assert(!noexcept(std::declval<const base64::encoder&>().async_close()));
static_assert(!noexcept(std::declval<const base64::encoder&>().is_closed()));
static_assert(!noexcept(std::declval<const hex::dumper&>().async_copy_from(std::declval<io::reader>())));
static_assert(!noexcept(std::declval<const base64::decoder&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const base64::decoder&>().async_read_all()));
static_assert(!noexcept(std::declval<const quoted_printable::decoder&>().last_error()));
static_assert(noexcept(bool(std::declval<const base64::encoder&>())));
static_assert(noexcept(std::declval<const base64::decoder&>() == std::declval<const base64::decoder&>()));
// The factories refuse an empty value: not noexcept
static_assert(!noexcept(base64::standard.encoder_to(std::declval<const io::writer&>())));
static_assert(!noexcept(hex::dumper_to(std::declval<const io::writer&>())));
static_assert(!noexcept(quoted_printable::standard.decoder_from(std::declval<const io::reader&>())));
static_assert(!noexcept(json::reader(std::declval<const io::reader&>())));
static_assert(!noexcept(xml::writer(std::declval<const io::writer&>())));

TEST(EncodingEmptyHandles_Tests, AnEmptyEncoderThrowsLogicError) {
    expect_empty_writer<base64::encoder>("base64::encoder");
    expect_empty_writer<base32::encoder>("base32::encoder");
    expect_empty_writer<ascii85::encoder>("ascii85::encoder");
    expect_empty_writer<hex::encoder>("hex::encoder");
    expect_empty_writer<hex::dumper>("hex::dumper");
    expect_empty_writer<quoted_printable::encoder>("quoted_printable::encoder");
}

TEST(EncodingEmptyHandles_Tests, AnEmptyDecoderThrowsLogicError) {
    expect_empty_reader<base64::decoder>("base64::decoder");
    expect_empty_reader<base32::decoder>("base32::decoder");
    expect_empty_reader<ascii85::decoder>("ascii85::decoder");
    expect_empty_reader<hex::decoder>("hex::decoder");
    expect_empty_reader<quoted_printable::decoder>("quoted_printable::decoder");
}

// A handle assigned a stream later works
TEST(EncodingEmptyHandles_Tests, AHandleAssignedLaterWorks) {
    io::buffer out;
    base64::encoder e;
    e = base64::standard.encoder_to(io::writer(out));
    ASSERT_TRUE(e);
    ASSERT_TRUE(e.write("ab").has_value());
    ASSERT_TRUE(e.close().has_value());
    EXPECT_EQ(out.text(), "YWI=");
}

// The factories and the token readers and writers refuse an empty value at
// the call, before anything is made
TEST(EncodingEmptyHandles_Tests, AnEmptyValueIsRefusedWhereItIsKept) {
    const io::writer w;
    const io::reader r;
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return base64::standard.encoder_to(w); }), "sgcl::encoding::base64::encoder: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return base64::standard.decoder_from(r); }), "sgcl::encoding::base64::decoder: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return base32::standard.encoder_to(w); }), "sgcl::encoding::base32::encoder: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return base32::standard.decoder_from(r); }), "sgcl::encoding::base32::decoder: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return ascii85::encoder_to(w); }), "sgcl::encoding::ascii85::encoder: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return ascii85::decoder_from(r); }), "sgcl::encoding::ascii85::decoder: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return hex::encoder_to(w); }), "sgcl::encoding::hex::encoder: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return hex::decoder_from(r); }), "sgcl::encoding::hex::decoder: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return hex::dumper_to(w); }), "sgcl::encoding::hex::dumper: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return quoted_printable::standard.encoder_to(w); }), "sgcl::encoding::quoted_printable::encoder: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return quoted_printable::standard.decoder_from(r); }), "sgcl::encoding::quoted_printable::decoder: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { json::reader x(r); return 0; }), "sgcl::encoding::json::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { json::reader x(r, json::options()); return 0; }), "sgcl::encoding::json::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { json::writer x(w); return 0; }), "sgcl::encoding::json::writer: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { json::writer x(w, json::compact); return 0; }), "sgcl::encoding::json::writer: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { csv::reader x(r); return 0; }), "sgcl::encoding::csv::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { csv::reader x(r, csv::options()); return 0; }), "sgcl::encoding::csv::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { csv::writer x(w); return 0; }), "sgcl::encoding::csv::writer: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { csv::writer x(w, csv::options()); return 0; }), "sgcl::encoding::csv::writer: an empty writer");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { xml::reader x(r); return 0; }), "sgcl::encoding::xml::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { xml::reader x(r, xml::options()); return 0; }), "sgcl::encoding::xml::reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { xml::writer x(w); return 0; }), "sgcl::encoding::xml::writer: an empty writer");
}

// The parses of a stream that read it whole (vCard, iCalendar, e-mail),
// given an empty io::reader: the logic_error of the empty value at the call
// (DESIGN 781), as on cb6e0d9e0. On 7ea7299aa (the package before its fix)
// each ended in SIGSEGV: the question whether the source reads through io's
// bounce (io::detail::reads_through_async), asked before anything touched
// the value, read its null table (the review of 836, finding 1)
TEST(EncodingEmptyHandles_Tests, AParseOfAnEmptyReaderThrowsLogicError) {
    const io::reader r;
    const std::string empty_reader = "sgcl::io::reader: an operation on an empty value (default-constructed)";
    EXPECT_EQ(thrown<std::logic_error>([&] { return vcard::parse(r); }), empty_reader);
    EXPECT_EQ(thrown<std::logic_error>([&] { return icalendar::parse(r); }), empty_reader);
    EXPECT_EQ(thrown<std::logic_error>([&] { return email::parse(r); }), empty_reader);
    EXPECT_EQ(thrown<std::logic_error>([&] { return cbor::parse(r); }), empty_reader);   // the bounce question not asked of it (DESIGN 869)
    EXPECT_EQ(thrown<std::logic_error>([&] { return msgpack::parse(r); }), empty_reader);
}

// The same for the validation of a stream: its position tap answered the
// question for its empty source
TEST(EncodingEmptyHandles_Tests, AValidationOfAnEmptyReaderThrowsLogicError) {
    const io::reader r;
    const std::string empty_reader = "sgcl::io::reader: an operation on an empty value (default-constructed)";
    auto schema = xml_schema::parse(string("<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"><xs:element name=\"a\" type=\"xs:int\"/></xs:schema>"));
    ASSERT_TRUE(schema.has_value());
    EXPECT_EQ(thrown<std::logic_error>([&] { return schema->validate(r); }), empty_reader);
}
