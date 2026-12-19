//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of encoding outside the document formats after the
// string_view migration (DESIGN 962, 970): a function that only reads a text
// takes string_view — the codecs' text forms (hex, ascii85,
// quoted_printable, the provider binary_text of base64 and base32), the
// parses and the literal constructors (pem, uuid, recurrence, mime,
// data_url, email, email::address, content_line, icalendar, vcard), the
// lookups by name (email's and a part's headers, a content line's, a
// calendar's and a card's properties, mime's parameters, a compound file's
// paths), the paths of load, save, attach and embed (the copy, where a
// file's handle keeps it, made beside the open) and error::locate — and one
// that keeps it takes const string& (a header set or added, a subject, an
// address's name and addr-spec, a content line's value, a parameter's
// value, a group, a fallback returned as it is, a PEM type, an error's
// detail and path). What each form takes and what it refuses, at compile
// time and both ways (RULES 7 "Compile-time properties"); the literal
// constructors refuse 0 and nullptr (DESIGN 962 Q2); a view is read to its
// length: a piece of a longer text is the piece, at run time; the codecs'
// text and bytes forms never tie, the TextArgument templates being gone.
// A text built per call (a document node, a class with as_string() alone)
// reaches a read-only form through its as_string(), spelled at the call.
// The kept forms take every text but a std::string_view, whose copy is
// spelled string(sv) (DESIGN 985).
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/text_kinds.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/encoding/vcard.h>

#include <cstddef>
#include <fstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;
using sgcl_test::each_text_and_view;
using sgcl_test::same_as_string_and_view;

namespace {
    // A text of the program's with a view of its own: it converts to a
    // string_view (mixin::text's operator view_type)
    struct Viewed : sgcl::mixin::text<Viewed> {
        using families = sgcl::families<sgcl::family::text>;
        std::string_view as_string_view() const noexcept {
            return "Subject";
        }
    };

    // A text built on each call (a document node's shape): no view, so a
    // read-only form refuses it and the call writes .as_string(); a kept
    // form takes it through string's constructor
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("Subject");
        }
    };

    // Every text a caller holds converts to the view and none to a span of
    // bytes; bytes convert to the span and never to the view: the codecs'
    // two forms never tie
    template<class T>
    constexpr bool text_only = std::is_convertible_v<const T&, std::string_view> && !std::is_convertible_v<const T&, span<const byte>>;
    template<class T>
    constexpr bool bytes_only = std::is_convertible_v<const T&, span<const byte>> && !std::is_convertible_v<const T&, std::string_view>;
    static_assert(text_only<string> && text_only<string_slice> && text_only<const char*> && text_only<char[4]> && text_only<std::string>
                  && text_only<std::string_view> && text_only<Viewed>);
    static_assert(bytes_only<vector<byte>> && bytes_only<slice<const byte>> && bytes_only<span<const byte>> && bytes_only<std::vector<byte>>);

    // --- the codecs: encode of a text and of bytes, decode of a text
    template<class T>
    concept Codes = requires(const T& t, span<const byte> b) {
        { hex::encode(t) } -> std::same_as<string>;
        { hex::encode_upper(t) } -> std::same_as<string>;
        { hex::dump(t) } -> std::same_as<string>;
        { hex::decode(t) } -> std::same_as<expected<vector<byte>, error>>;
        { ascii85::encode(t) } -> std::same_as<string>;
        { ascii85::decode(t) } -> std::same_as<expected<vector<byte>, error>>;
        { quoted_printable::standard.encode(t) } -> std::same_as<string>;
        { quoted_printable::standard.decode(t) } -> std::same_as<expected<vector<byte>, error>>;
        { base64::standard.encode(t) } -> std::same_as<string>;
        { base64::standard.decode(t) } -> std::same_as<expected<vector<byte>, error>>;
        { base32::standard.encode(t) } -> std::same_as<string>;
        { base32::standard.decode(t) } -> std::same_as<expected<vector<byte>, error>>;
        { mime::sniff(t) } -> std::same_as<string>;
        data_url(mime(), t);
    };
    template<class T>
    concept EncodesBytes = requires(const T& t) {
        hex::encode(t); hex::encode_upper(t); hex::dump(t); ascii85::encode(t); quoted_printable::standard.encode(t);
        base64::standard.encode(t); base32::standard.encode(t); mime::sniff(t); data_url(mime(), t);
    };
    static_assert(Codes<string> && Codes<string_slice> && Codes<const char*> && Codes<char[4]> && Codes<std::string> && Codes<std::string_view>
                  && Codes<Viewed>);
    static_assert(!Codes<Built> && !Codes<int> && !Codes<vector<byte>> && !Codes<double>);
    static_assert(EncodesBytes<vector<byte>> && EncodesBytes<slice<const byte>> && EncodesBytes<span<const byte>>);
    static_assert(!EncodesBytes<vector<int>> && !EncodesBytes<Built>);
    // a text built per call through its as_string(), spelled at the call
    static_assert(Codes<decltype(std::declval<const Built&>().as_string())>);
    // the families keep their members
    static_assert(req::declares<hex, encoding::family::binary_text> && req::declares<ascii85, encoding::family::binary_text>
                  && req::declares<base64, encoding::family::binary_text> && req::declares<base32, encoding::family::binary_text>
                  && req::declares<quoted_printable, encoding::family::binary_text>);

    // --- the parses and the lookups that only read
    template<class T>
    concept Reads = requires(const T& t, const email& m, const email::part& p, const content_line& l, const icalendar& c, const vcard& v,
                             const mime& mt, const compound_file& f, compound_file_writer& w, error& e) {
        pem::parse(t); pem::parse_all(t); uuid::parse(t); recurrence::parse(t); mime::parse(t); data_url::parse(t);
        mime::essence_of(t); mime::type_by_extension(t); mime::extensions_by_type(t); mt.param(t); mt.with_param(t, string("v"));
        mt.without_param(t);
        email::parse(t); email::parse(t, email::limits{}); email::address::parse(t); email::address::parse_list(t);
        m.header(t); m.header_all(t); m.has_header(t); p.header(t); p.header_all(t); p.has_header(t); p.param(t);
        content_line::parse(t); content_line::text(t, t); content_line(t, string("v")); l.param(t); l.param(t, string("f"));
        l.with_param(t, string("v"));
        icalendar::parse(t); icalendar::parse(t, icalendar::options{}); icalendar::parse_all(t); c.property_of(t); c.properties_of(t);
        c.text(t, string("f")); c.components_of(t); c.erase(t);
        vcard::parse(t); vcard::parse(t, vcard::options{}); vcard::parse_all(t); v.property_of(t); v.properties_of(t); v.text(t, string("f"));
        v.erase(t);
        f.find(t); f.stream(t); f.open_stream(t); w.add_storage(t); w.add_stream(t, vector<byte>());
        e.locate(t);
    };
    template<class T>
    concept Changes = requires(const T& t, email& m, email::part& p) {
        m.remove_header(t); m.set_from(t); m.add_to(t); m.add_cc(t); m.add_bcc(t); m.add_reply_to(t); m.set_message_id(t);
        m.set_text(t); m.set_html(t); m.attach(t, span<const byte>()); m.attach(t, span<const byte>(), t); m.embed(t, span<const byte>());
        p.remove_header(t); p.set_filename(t); p.set_content_id(t);
        email::part(t, t); email::part(t, span<const byte>());
        email(t, vector<string>(), string("s"), t);
    };
    template<class T>
    constexpr bool reads = Reads<T> && Changes<T>;
    static_assert(reads<string> && reads<string_slice> && reads<const char*> && reads<char[8]> && reads<std::string> && reads<std::string_view>
                  && reads<Viewed>);
    static_assert(!Reads<Built> && !Changes<Built> && !Reads<int> && !Changes<int>);
    static_assert(reads<decltype(std::declval<const Built&>().as_string())>);

    // --- the paths: load, save, attach, embed, load_all read the path
    template<class T>
    concept TakesPath = requires(const T& t, const email& m, email& w, const icalendar& c) {
        email::load(t); email::load(t, email::limits{}); m.save(t); m.save(t, email::write_options{}); w.attach(t); w.embed(t);
        icalendar::load(t); c.save(t); vcard::load(t); vcard::load_all(t); compound_file::load(t);
        json::load(t);
    };
    static_assert(TakesPath<string> && TakesPath<string_slice> && TakesPath<const char*> && TakesPath<std::string> && TakesPath<std::string_view>
                  && TakesPath<Viewed>);
    static_assert(!TakesPath<Built> && !TakesPath<int>);
    // the family's contract still met by its members (a path given as a string)
    static_assert(req::declares<icalendar, encoding::family::file_format> && req::declares<vcard, encoding::family::file_format>
                  && req::declares<email, encoding::family::file_format> && req::declares<json, encoding::family::file_format>);

    // --- the kept forms: const string&, every text but a view (DESIGN 985),
    // each form asked alone, so a view refused by one is no answer for another
    template<class T>
    constexpr bool kept_forms[] = {
        requires(const T& t, email& m) { m.set_header(t, string("v")); },
        requires(const T& t, email& m) { m.set_header(string("X-A"), t); },
        requires(const T& t, email& m) { m.add_header(t, string("v")); },
        requires(const T& t, email& m) { m.add_header(string("X-A"), t); },
        requires(const T& t, email& m) { m.set_subject(t); },
        requires(const T& t, email::part& p) { p.set_header(t, string("v")); },
        requires(const T& t, email::part& p) { p.set_header(string("X-A"), t); },
        requires(const T& t, email::part& p) { p.add_header(t, string("v")); },
        requires(const T& t, email::part& p) { p.add_header(string("X-A"), t); },
        requires(const T& t) { email::address(t, string("a@x")); },
        requires(const T& t) { email::address(string("A"), t); },
        requires(const T& t) { email(std::string_view("a@x"), vector<string>(), t, std::string_view("x")); },
        requires(const T& t) { content_line(std::string_view("X"), t); },
        requires(const T& t) { content_line(std::string_view("X"), vector<content_line::parameter>(), t); },
        requires(const T& t, const content_line& l) { l.with_param(std::string_view("X"), t); },
        requires(const T& t, const content_line& l) { l.with_group(t); },
        requires(const T& t, const content_line& l) { l.param(std::string_view("X"), t); },
        requires(const T& t, const icalendar& c) { c.text(std::string_view("X"), t); },
        requires(const T& t, const vcard& v) { v.text(std::string_view("X"), t); },
        requires(const T& t, const mime& mt) { mt.with_param(std::string_view("x"), t); },
        requires(const T& t) { pem(t, vector<byte>()); },
        requires(const T& t) { error(errc::syntax, 0, t); },
        requires(const T& t, error& e) { e.set_path(t); },
    };
    template<class T>
    constexpr bool keeps_every = [] {
        for (bool b : kept_forms<T>) {
            if (!b) {
                return false;
            }
        }
        return true;
    }();
    template<class T>
    constexpr bool keeps_none = [] {
        for (bool b : kept_forms<T>) {
            if (b) {
                return false;
            }
        }
        return true;
    }();
    static_assert(keeps_every<string> && keeps_every<string_slice> && keeps_every<const char*> && keeps_every<std::string> && keeps_every<Built>);
    static_assert(keeps_none<std::string_view> && keeps_none<int> && keeps_none<double>);
    // the view's copy spelled at the call
    static_assert(keeps_every<decltype(string(std::declval<std::string_view>()))>);

    // --- the literal constructors: a literal, a string, a view; never 0 or
    // nullptr (DESIGN 962 Q2), explicit
    template<class X>
    concept FromZero = requires { X(0); };
    template<class X>
    concept FromNull = requires { X(nullptr); };
    template<class X, class T>
    concept FromText = requires(const T& t) { X(t); };
    template<class X>
    constexpr bool literal_constructor = FromText<X, string> && FromText<X, string_slice> && FromText<X, const char*> && FromText<X, std::string>
                                      && FromText<X, std::string_view> && !FromZero<X> && !FromNull<X> && !FromText<X, Built>
                                      && !std::is_convertible_v<const char*, X> && !std::is_convertible_v<std::string_view, X>;
    static_assert(literal_constructor<pem> && literal_constructor<uuid> && literal_constructor<recurrence> && literal_constructor<mime>
                  && literal_constructor<data_url> && literal_constructor<email::address> && literal_constructor<email::part>
                  && literal_constructor<icalendar>);
    static_assert(requires { uuid("123e4567-e89b-12d3-a456-426614174000"); });   // the literal's consteval form stays
    // a decoding answers through expected and throws nothing (RULES 4
    // "noexcept"), the quoted-printable one as base64's and hex's
    static_assert(noexcept(quoted_printable::standard.decode(std::string_view())) && noexcept(base64::standard.decode(std::string_view()))
                  && noexcept(hex::decode(std::string_view())));
    // content_line has no constructor of one text: a name alone is no line
    static_assert(!std::is_constructible_v<content_line, std::string_view>);

    // A char array is read up to its first NUL or its end, never past (RULES
    // 4, DESIGN 980): each literal constructor has the array form beside the
    // view, explicit, taking a const and a mutable array; a string, a slice
    // and a pointer still reach the view form (literal_constructor above),
    // an array the better match, the reference binding of the array form
    template<class T, size_t N>
    constexpr bool from_array = std::is_constructible_v<T, const char (&)[N]> && std::is_constructible_v<T, char (&)[N]>
                             && !std::is_convertible_v<const char (&)[N], T> && !std::is_convertible_v<char (&)[N], T>;
    static_assert(from_array<pem, 8> && from_array<recurrence, 8> && from_array<mime, 8> && from_array<data_url, 8>
                  && from_array<email::address, 8> && from_array<email::part, 8> && from_array<icalendar, 8>);
    static_assert(std::is_nothrow_constructible_v<icalendar, const char (&)[8]>);   // as its view form

    // An array filled to the brim, without a NUL, and what lies after it in
    // memory: text that changes the answer (or refuses it) if a strlen reads
    // on into it
    template<size_t N>
    struct Unterminated {
        char text[N];      // the text, no NUL
        char after[16];    // what follows it in memory, NUL-terminated
    };

    template<size_t M>
    Unterminated<M - 1> unterminated(const char (&text)[M], const char* after) {
        Unterminated<M - 1> u{};
        for (size_t i = 0; i + 1 < M; ++i) {
            u.text[i] = text[i];
        }
        for (size_t i = 0; after[i] != 0 && i + 1 < sizeof u.after; ++i) {
            u.after[i] = after[i];
        }
        return u;
    }

    template<size_t N>
    std::string_view whole(const Unterminated<N>& u) {
        return std::string_view(u.text, N);
    }

    // A piece of a longer text, viewed to its length: what reads it reads
    // the piece and nothing after it
    std::string_view piece(const std::string& whole, size_t n) {
        return std::string_view(whole).substr(0, n);
    }

    std::string s(const string& t) {
        return std::string(t.as_string_view());
    }

    std::string s(const vector<byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }
}

TEST(EncodingRestStringForms_Tests, CodecsReadEveryTextAsTheString) {
    same_as_string_and_view(each_text_and_view("Hi!", [](const auto& t) { return hex::encode(t); }));
    same_as_string_and_view(each_text_and_view("Hi!", [](const auto& t) { return hex::encode_upper(t); }));
    same_as_string_and_view(each_text_and_view("Hi!", [](const auto& t) { return hex::dump(t); }));
    same_as_string_and_view(each_text_and_view("4869", [](const auto& t) { return s(*hex::decode(t)); }));
    same_as_string_and_view(each_text_and_view("Hello", [](const auto& t) { return ascii85::encode(t); }));
    same_as_string_and_view(each_text_and_view("87cURD]i", [](const auto& t) { return s(*ascii85::decode(t)); }));
    same_as_string_and_view(each_text_and_view("caf\xC3\xA9", [](const auto& t) { return quoted_printable::standard.encode(t); }));
    same_as_string_and_view(each_text_and_view("caf=C3=A9", [](const auto& t) { return s(*quoted_printable::standard.decode(t)); }));
    same_as_string_and_view(each_text_and_view("user:pass", [](const auto& t) { return base64::standard.encode(t); }));
    same_as_string_and_view(each_text_and_view("dXNlcjpwYXNz", [](const auto& t) { return s(*base64::standard.decode(t)); }));
    same_as_string_and_view(each_text_and_view("<!DOCTYPE html>", [](const auto& t) { return mime::sniff(t); }));
    // RFC 4648 section 8 and 10: "foobar" is 666f6f626172, Zm9vYmFy, MZXW6YTBOI======
    EXPECT_EQ(s(hex::encode("foobar")), "666f6f626172");
    EXPECT_EQ(s(base64::standard.encode(std::string("foobar"))), "Zm9vYmFy");
    EXPECT_EQ(s(base32::standard.encode(std::string_view("foobar"))), "MZXW6YTBOI======");
    // the text and the bytes give the same characters
    const std::string text = "foobar";
    EXPECT_EQ(hex::encode(text), hex::encode(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())));
    EXPECT_EQ(s(hex::encode(Built().as_string())), s(hex::encode("Subject")));
}

TEST(EncodingRestStringForms_Tests, AViewIsReadToItsLength) {
    const std::string digits = "4142zz";
    EXPECT_EQ(s(*hex::decode(piece(digits, 4))), "AB");
    EXPECT_FALSE(hex::decode(digits));
    const std::string b64 = "QUI=!!";
    EXPECT_EQ(s(*base64::standard.decode(piece(b64, 4))), "AB");
    EXPECT_FALSE(base64::standard.decode(b64));
    const std::string id = "123e4567-e89b-12d3-a456-426614174000-and-more";
    ASSERT_TRUE(uuid::parse(piece(id, 36)));
    EXPECT_EQ(*uuid::parse(piece(id, 36)), uuid("123e4567-e89b-12d3-a456-426614174000"));
    EXPECT_FALSE(uuid::parse(id));
    const std::string type = "text/html; charset=utf-8; q=";
    ASSERT_TRUE(mime::parse(piece(type, 24)));
    EXPECT_EQ(s(mime::parse(piece(type, 24))->to_string()), "text/html; charset=utf-8");
    EXPECT_FALSE(mime::parse(type));
    EXPECT_EQ(s(mime::essence_of(piece(type, 9))), "text/html");
    const std::string rule = "FREQ=WEEKLY;COUNT=3;BYDAY=";
    ASSERT_TRUE(recurrence::parse(piece(rule, 19)));
    EXPECT_EQ(s(recurrence::parse(piece(rule, 19))->to_string()), "FREQ=WEEKLY;COUNT=3");
    EXPECT_FALSE(recurrence::parse(rule));
    const std::string addr = "Alice <alice@example.com>, junk";
    ASSERT_TRUE(email::address::parse(piece(addr, 25)));
    EXPECT_EQ(s(email::address::parse(piece(addr, 25))->addr()), "alice@example.com");
    EXPECT_FALSE(email::address::parse(addr));
    const std::string line = "SUMMARY;LANGUAGE=en:Lunch\r\nX";
    ASSERT_TRUE(content_line::parse(piece(line, 25)));
    EXPECT_EQ(s(content_line::parse(piece(line, 25))->value()), "Lunch");
    EXPECT_EQ(s(*content_line::parse(piece(line, 25))->param(piece(line, 16).substr(8))), "en");
}

TEST(EncodingRestStringForms_Tests, LookupsByNameTakeAPiece) {
    const string wire("From: a@example.com\r\nSubject: Hi there\r\nX-Two: 1\r\nX-Two: 2\r\n\r\nbody\r\n");
    auto m = email::parse(wire);
    ASSERT_TRUE(m);
    const std::string names = "SubjectX-Two!";
    EXPECT_EQ(s(m->header(piece(names, 7))), "Hi there");
    EXPECT_TRUE(m->has_header(std::string_view(names).substr(7, 5)));
    EXPECT_EQ(m->header_all(std::string_view(names).substr(7, 5)).size(), 2u);
    EXPECT_FALSE(m->has_header(names));
    EXPECT_EQ(s(m->header(Viewed())), "Hi there");
    EXPECT_EQ(s(m->header(Built().as_string())), "Hi there");
    each_text_and_view("subject", [&](const auto& t) { EXPECT_EQ(s(m->header(t)), "Hi there"); return 0; });
    m->remove_header(std::string_view(names).substr(7, 5));
    EXPECT_FALSE(m->has_header("x-two"));

    auto cal = icalendar::parse("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:x\r\nBEGIN:VEVENT\r\nSUMMARY:Lunch\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n");
    ASSERT_TRUE(cal);
    const std::string kinds = "VEVENTS";
    ASSERT_EQ(cal->components_of(piece(kinds, 6)).size(), 1u);
    EXPECT_TRUE(cal->components_of(kinds).empty());
    const auto event = cal->components_of(piece(kinds, 6))[0];
    EXPECT_EQ(s(event.text(std::string_view("summaryx").substr(0, 7), string("none"))), "Lunch");
    const string fallback("none");
    EXPECT_EQ(s(event.text("location", fallback)), "none");
    EXPECT_EQ(event.text("location", fallback).as_string_view().data(), fallback.as_string_view().data());   // the fallback itself

    auto card = vcard::parse("BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Alice\r\nEND:VCARD\r\n");
    ASSERT_TRUE(card);
    EXPECT_EQ(s(card->text(std::string_view("fn:").substr(0, 2), string())), "Alice");
    EXPECT_TRUE(card->property_of(std::string_view("FNX").substr(0, 2)));
    EXPECT_EQ(card->erase(std::string_view("FNX").substr(0, 2)).properties().size(), 1u);

    const mime type("multipart/form-data; boundary=xyz");
    EXPECT_EQ(s(*type.param(std::string_view("BOUNDARY!").substr(0, 8))), "xyz");
    EXPECT_FALSE(type.without_param(std::string_view("boundary?").substr(0, 8)).param("boundary"));
}

TEST(EncodingRestStringForms_Tests, KeptTextIsTheCallersString) {
    // a header's value and an address's parts kept: from a string the same
    // object, read back as it was given
    email m;
    const string value("A value kept");
    m.set_header("X-Kept", value);
    EXPECT_EQ(s(m.header("x-kept")), "A value kept");
    const string name("Alice"), spec("alice@example.com");
    const email::address a(name, spec);
    EXPECT_EQ(a.name().as_string_view().data(), name.as_string_view().data());
    EXPECT_EQ(a.addr().as_string_view().data(), spec.as_string_view().data());
    const content_line l("SUMMARY", value);
    EXPECT_EQ(l.value().as_string_view().data(), value.as_string_view().data());
    // a literal makes its string once at the call
    m.set_subject("Hi");
    EXPECT_EQ(s(m.subject()), "Hi");
    error e(errc::syntax, 3, string("detail"));
    e.set_path(string("/a/b"));
    EXPECT_EQ(s(e.path()), "/a/b");
    // locate reads a view of the text: a piece is the text
    const std::string text = "ab\ncd\nef";
    error at(errc::syntax, 4);
    at.locate(piece(text, 5));
    EXPECT_EQ(at.line(), 2u);
    EXPECT_EQ(at.column(), 2u);
}

TEST(EncodingRestStringForms_Tests, PathsAreReadAndCopiedBesideTheOpen) {
    const sgcl_test::TempDir dir("encoding-rest-forms");
    const std::string ics = (dir.path() / "cal.ics").string();
    const std::string vcf = (dir.path() / "card.vcf").string();
    const std::string eml = (dir.path() / "m.eml").string();
    const std::string bin = (dir.path() / "data.bin").string();
    {
        std::ofstream(ics, std::ios::binary) << "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:x\r\nEND:VCALENDAR\r\n";
        std::ofstream(vcf, std::ios::binary) << "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:A\r\nEND:VCARD\r\nBEGIN:VCARD\r\nVERSION:4.0\r\nFN:B\r\nEND:VCARD\r\n";
        std::ofstream(bin, std::ios::binary) << "bytes";
    }
    // each path given as the piece of a longer text: the piece is the path
    const std::string ics_more = ics + ".missing";
    ASSERT_TRUE(icalendar::load(piece(ics_more, ics.size())));
    EXPECT_FALSE(icalendar::load(ics_more));
    const std::string vcf_more = vcf + "x";
    ASSERT_TRUE(vcard::load_all(piece(vcf_more, vcf.size())));
    EXPECT_EQ(vcard::load_all(piece(vcf_more, vcf.size()))->size(), 2u);
    EXPECT_FALSE(vcard::load_all(vcf_more));
    // attach: the file read, its name the path's last element, where it lies
    email m("a@example.com", {"b@example.com"}, "S", "text");
    const std::string bin_more = bin + "~";
    ASSERT_TRUE(m.attach(piece(bin_more, bin.size())));
    EXPECT_FALSE(m.attach(bin_more));
    ASSERT_EQ(m.attachments().size(), 1u);
    EXPECT_EQ(s(m.attachments()[0].filename()), "data.bin");
    EXPECT_EQ(s(m.attachments()[0].content()), "bytes");
    auto id = m.embed(piece(bin_more, bin.size()));
    ASSERT_TRUE(id);
    EXPECT_FALSE(id->empty());
    // save and load of a message by a piece of a path
    const std::string eml_more = eml + ".tmp";
    ASSERT_TRUE(m.save(piece(eml_more, eml.size())));
    EXPECT_TRUE(std::ifstream(eml).good());
    EXPECT_FALSE(std::ifstream(eml_more).good());
    auto back = email::load(piece(eml_more, eml.size()));
    ASSERT_TRUE(back);
    EXPECT_EQ(s(back->subject()), "S");
    // the mixin's save of a format kept in a file
    auto cal = icalendar::load(ics);
    ASSERT_TRUE(cal);
    const std::string out = (dir.path() / "out.ics").string();
    const std::string out_more = out + "-not";
    ASSERT_TRUE(cal->save(piece(out_more, out.size())));
    EXPECT_TRUE(std::ifstream(out).good());
    EXPECT_FALSE(std::ifstream(out_more).good());
}

TEST(EncodingRestStringForms_Tests, ALiteralConstructorReadsTheText) {
    EXPECT_EQ(uuid(std::string_view("123e4567-e89b-12d3-a456-426614174000")), uuid("123e4567-e89b-12d3-a456-426614174000"));
    EXPECT_EQ(mime(std::string("text/plain")).essence(), string("text/plain"));
    EXPECT_EQ(recurrence(string("FREQ=DAILY;COUNT=2")).count(), optional<int64_t>(2));
    EXPECT_EQ(s(email::address(std::string_view("b@example.com")).addr()), "b@example.com");
    EXPECT_EQ(s(email::part(std::string_view("text/plain"), std::string_view("hi")).content_type()), "text/plain");
    EXPECT_EQ(s(icalendar(std::string_view("vevent")).name()), "VEVENT");
    EXPECT_EQ(s(data_url(std::string_view("data:,A%20B")).text()), "A B");
    EXPECT_THROW(uuid(std::string_view("not a uuid")), bad_expected_access<error>);
    // parse's error, as every literal constructor of the module throws; on
    // 7348e34ea std::invalid_argument (the module review's D1)
    try {
        email::address refused(std::string_view("not an address"));
        ADD_FAILURE() << "constructed";
    } catch (const bad_expected_access<error>& e) {
        auto parsed = email::address::parse("not an address");
        ASSERT_FALSE(parsed);
        EXPECT_EQ(e.error().message(), parsed.error().message());
    }
}

TEST(EncodingRestStringForms_Tests, AnArrayIsReadToItsEnd) {
    // the array's N characters are the whole text: what follows in memory
    // would make the PEM's end line whole, the address longer, a parameter
    // or a count appear, the data and the name longer
    auto block = unterminated("-----BEGIN A-----\nQUJD\n-----END A----", "-\n");
    EXPECT_THROW(pem(block.text), bad_expected_access<error>);
    EXPECT_FALSE(pem::parse(whole(block)).has_value());
    EXPECT_TRUE(pem::parse("-----BEGIN A-----\nQUJD\n-----END A-----\n").has_value());   // the text the strlen would read
    auto addr = unterminated("bob@example.co", "m");
    EXPECT_EQ(s(email::address(addr.text).addr()), "bob@example.co");
    auto type = unterminated("text/plain", ";charset=x");
    EXPECT_EQ(s(mime(type.text).to_string()), s(mime(whole(type)).to_string()));
    EXPECT_FALSE(mime(type.text).param("charset").has_value());
    auto part_type = unterminated("text/plai", "n");   // a part keeps its type's essence: a longer subtype shows
    EXPECT_EQ(s(email::part(part_type.text).content_type()), "text/plai");
    auto url = unterminated("data:,AB", "CD");
    EXPECT_EQ(s(data_url(url.text).text()), "AB");
    auto rule = unterminated("FREQ=DAILY", ";COUNT=3");
    EXPECT_EQ(recurrence(rule.text).count(), optional<int64_t>());
    auto name = unterminated("vevent", "x");
    EXPECT_EQ(s(icalendar(name.text).name()), "VEVENT");
    // a NUL inside the array ends the text, as before
    const char with_nul[] = "bob@example.co\0m";
    EXPECT_EQ(s(email::address(with_nul).addr()), "bob@example.co");
}

TEST(EncodingRestStringForms_Tests, AHeaderReadsAsItsUnfoldedDecodedText) {
    // header()'s one-copy path (a value from the wire with no line break and
    // no encoded word: its text trimmed) against what unfolding and decoding
    // give the others (RFC 5322 section 2.2.3, RFC 2047 section 6.2); the
    // expected texts written by hand from those sections
    const string wire("Subject:   Plain text, spaces around  \r\n"
                      "X-Folded: one\r\n two\r\n\tthree\r\n"
                      "X-Word: =?utf-8?q?caf=C3=A9?= au lait\r\n"
                      "X-Words: =?utf-8?q?a?= =?utf-8?q?b?=\r\n"
                      "X-Equals: a = b =? c\r\n"
                      "X-Empty:\r\n"
                      "\r\nbody\r\n");
    auto m = email::parse(wire);
    ASSERT_TRUE(m);
    EXPECT_EQ(s(m->header("subject")), "Plain text, spaces around");
    EXPECT_EQ(s(m->header("x-folded")), "one two\tthree");
    EXPECT_EQ(s(m->header("x-word")), "caf\xC3\xA9 au lait");
    EXPECT_EQ(s(m->header("x-words")), "ab");
    EXPECT_EQ(s(m->header("x-equals")), "a = b =? c");
    EXPECT_EQ(s(m->header("x-empty")), "");
    EXPECT_EQ(s(m->header("x-none")), "");
    // a value the program set comes back as it was given, its own string
    email w;
    const string mine("  kept as given  ");
    w.set_header("X-Mine", mine);
    EXPECT_EQ(w.header("x-mine").as_string_view().data(), mine.as_string_view().data());
    const auto all = m->header_all("X-Folded");
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(s(all[0]), "one two\tthree");
    bool listed = false;
    for (auto& [name, value] : m->headers()) {
        listed |= name == string("Subject") && value == string("Plain text, spaces around");
    }
    EXPECT_TRUE(listed);
}

TEST(EncodingRestStringForms_Tests, APlainValueIsKeptAsItsTextAndWrittenBack) {
    // a one-line wire value with one space after the colon, no blank at its
    // end and no encoded word is kept as its text: header() hands out that
    // string itself, and the message is written back as it came; every
    // other shape keeps its text after the colon as before
    const std::string head[] = {
        "Subject: Quarterly report",   // plain
        "X-One: x",                    // plain, the shortest
        "X-Two:  two spaces",          // two spaces after the colon
        "X-Tab: \ttab",                // a tab after the space
        "X-End: trailing ",            // a blank at the end
        "X-Tight:nospace",             // no space
        "X-Word: =?utf-8?q?a?=",       // an encoded word
        "X-Fold: first\r\n second",    // plain on its first line, folded
        "X-Cr: a\rb",                  // plain, a CR inside the line (text the unfolding keeps)
        "X-Cr-End: a\r",               // a CR at its end (the trim takes it)
    };
    std::string text;
    for (const auto& line : head) {
        text += line + "\r\n";
    }
    text += "\r\nbody\r\n";
    auto m = email::parse(string(text));
    ASSERT_TRUE(m);
    EXPECT_EQ(s(m->header("Subject")), "Quarterly report");
    EXPECT_EQ(m->header("Subject").as_string_view().data(), m->header("subject").as_string_view().data());   // the same string
    EXPECT_EQ(s(m->header("X-One")), "x");
    EXPECT_EQ(s(m->header("X-Two")), "two spaces");
    EXPECT_EQ(s(m->header("X-Tab")), "tab");
    EXPECT_EQ(s(m->header("X-End")), "trailing");
    EXPECT_EQ(s(m->header("X-Tight")), "nospace");
    EXPECT_EQ(s(m->header("X-Word")), "a");
    EXPECT_EQ(s(m->header("X-Fold")), "first second");
    EXPECT_EQ(s(m->header("X-Cr")), "a\rb");
    EXPECT_EQ(s(m->header("X-Cr-End")), "a");
    const std::string out = s(m->to_string());
    for (const auto& line : head) {
        EXPECT_NE(out.find(line + "\r\n"), std::string::npos) << line;
    }
    // a value the program sets in place of a plain one is its own again
    m->set_header("Subject", string("  new  "));
    EXPECT_EQ(s(m->header("Subject")), "  new  ");
    auto again = email::parse(m->to_string());
    ASSERT_TRUE(again);
    EXPECT_EQ(s(again->header("X-One")), "x");
}

// No lookup by a name or a path of the formats outside the documents takes
// the null pointer (a C++20 view takes one and reads address 0): each refuses
// it at compile time beside its view form. On 7348e34ea every one below
// compiled (the module review's D3, probe p14). Each line: a view compiles,
// the null pointer does not
#define SGCL_KEY_LOOKUP(D, call)                                                                                          \
    static_assert(std::is_invocable_v<decltype([](D& d, auto k) -> decltype(call, void()) {}), D&, std::string_view>      \
                      && !std::is_invocable_v<decltype([](D& d, auto k) -> decltype(call, void()) {}), D&, std::nullptr_t>, \
                  #D ": " #call)

TEST(EncodingRestStringForms_Tests, NoLookupTakesTheNullPointer) {
    SGCL_KEY_LOOKUP(const mime, d.param(k));
    SGCL_KEY_LOOKUP(const mime, d.without_param(k));
    SGCL_KEY_LOOKUP(const email, d.header(k));
    SGCL_KEY_LOOKUP(const email, d.header_all(k));
    SGCL_KEY_LOOKUP(const email, d.has_header(k));
    SGCL_KEY_LOOKUP(email, d.remove_header(k));
    SGCL_KEY_LOOKUP(const email::part, d.param(k));
    SGCL_KEY_LOOKUP(const email::part, d.header(k));
    SGCL_KEY_LOOKUP(const email::part, d.header_all(k));
    SGCL_KEY_LOOKUP(const email::part, d.has_header(k));
    SGCL_KEY_LOOKUP(email::part, d.remove_header(k));
    SGCL_KEY_LOOKUP(const content_line, d.param(k));
    SGCL_KEY_LOOKUP(const content_line, d.param(k, string("x")));
    SGCL_KEY_LOOKUP(const icalendar, d.property_of(k));
    SGCL_KEY_LOOKUP(const icalendar, d.properties_of(k));
    SGCL_KEY_LOOKUP(const icalendar, d.text(k, string("x")));
    SGCL_KEY_LOOKUP(const icalendar, d.components_of(k));
    SGCL_KEY_LOOKUP(const icalendar, d.erase(k));
    SGCL_KEY_LOOKUP(const vcard, d.property_of(k));
    SGCL_KEY_LOOKUP(const vcard, d.properties_of(k));
    SGCL_KEY_LOOKUP(const vcard, d.text(k, string("x")));
    SGCL_KEY_LOOKUP(const vcard, d.erase(k));
    SGCL_KEY_LOOKUP(const compound_file, d.find(k));
    SGCL_KEY_LOOKUP(const compound_file, d.stream(k));
    SGCL_KEY_LOOKUP(const compound_file, d.open_stream(k));
    // a literal and a string reach the view forms as before
    const mime m("text/plain; charset=utf-8");
    EXPECT_EQ(m.param("charset"), string("utf-8"));
    EXPECT_EQ(m.param(string("charset")), string("utf-8"));
    email e;
    e.set_header("X-A", "1");
    EXPECT_TRUE(e.has_header("x-a"));
    EXPECT_EQ(e.header(string("X-A")), "1");
}
#undef SGCL_KEY_LOOKUP
