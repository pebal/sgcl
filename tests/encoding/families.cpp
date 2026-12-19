//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding: the families of the module (DESIGN 649, 734, 784, 785; MIXINS.md §9):
// every member lists its tag (encoding/family.h) and meets its contract, a
// type outside the family does not, a look-alike of the program's with the
// methods and no line either (membership is nominal), nor a class with the
// line and without the contract; every operation of each family called
// through the form a function takes (`const req::declares<F> auto&`, `auto&`
// where it changes the object, a template parameter for file_format's static
// load) on every member and on a minimal class of the test's own that gives
// only the contract; the forms a provider carries exist where the member
// derives it and nowhere else; the providers in the §6 form (a public default
// constructor, the copy protected); the members keep their layout; and the
// forms give what the members' own bodies gave: the radix codecs' forms (RFC
// 4648 section 10's vectors), the value with a fallback of the tree formats
// (mixin::document_ops, DESIGN 785; its table is tests/encoding/document_ops.cpp),
// the files of every format and their tasks.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <sgcl/encoding/encoding.h>
#include <sgcl/encoding/family.h>
#include <sgcl/immutable/map.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/slog/record.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>

using namespace sgcl;
using encoding::ascii85;
using encoding::base32;
using encoding::base64;
using encoding::cbor;
using encoding::csv;
using encoding::dotenv;
using encoding::email;
using encoding::hex;
using encoding::icalendar;
using encoding::ini;
using encoding::json;
using encoding::plist;
using encoding::quoted_printable;
using encoding::toml;
using encoding::vcard;
using encoding::xml;
using encoding::yaml;
namespace ef = sgcl::encoding::family;
using sgcl::req::declares;

namespace {
    // Classes of the program's with the operations of a family, the
    // contract met, which do not declare it: membership is nominal
    struct LookAlikeCodec {
        string encode(span<const byte>) const;
        string encode(const string&) const;
        expected<vector<byte>, encoding::error> decode(const string&) const noexcept;
        base64::encoder encoder_to(const io::writer&) const;
        base64::decoder decoder_from(const io::reader&) const;
    };

    struct LookAlikeDocument {
        encoding::value_kind value_kind() const noexcept;
        string as_string() const;
        size_t size() const noexcept;
        LookAlikeDocument operator[](const string&) const noexcept;
        LookAlikeDocument operator[](size_t) const noexcept;
        bool contains(const string&) const noexcept;
        slice<const LookAlikeDocument> elements() const noexcept;
    };

    struct LookAlikeFile {
        static expected<LookAlikeFile, encoding::error> load(const string&);
        static async::task<expected<LookAlikeFile, encoding::error>> async_load(const string&);
        expected<void, encoding::error> save(const string&) const;
        async::task<expected<void, encoding::error>> async_save(const string&) const;
    };

    struct LookAlikeReader {
        optional<json::token> next();
        async::task<optional<json::token>> async_next();
        const optional<encoding::error>& last_error() const noexcept;
    };

    struct LookAlikeWriter {
        expected<void, io::error> flush();
        async::task<expected<void, io::error>> async_flush();
    };

    struct LookAlikeBuilder {
        LookAlikeBuilder& push_back(const json&);
        LookAlikeBuilder& set(const string&, const json&);
        json build() noexcept;
    };

    // The line without the contract: refused too
    struct Liar {
        using families = sgcl::families<ef::binary_text, ef::document, ef::file_format, ef::token_reader, ef::token_writer, ef::builder>;
    };

    // The forms a mixin carries, asked of a type
    template<class T>
    concept RadixForms = requires(const T& c, size_t n, span<char> out, span<const byte> data) {
        c.padded();
        c.is_lenient();
        c.lenient();
        c.without_padding();
        c.encoded_size(n);
        c.max_decoded_size(n);
        c.encode_to(out, data);
        c.encode(data);
        c.decode(string());
    };

    template<class T>
    concept EncodesInto = requires(const T& c, span<char> out, span<const byte> data) { c.encode_to(out, data); };

    template<class T>
    concept HasPadded = requires(const T& c) { c.padded(); };

    template<class T>
    concept HasEncodedSize = requires(const T& c, size_t n) { c.encoded_size(n); };

    template<class T>
    concept HasFallbacks = requires(const T& v) {
        { v.as_bool() } -> std::same_as<optional<bool>>;
        { v.as_int() } -> std::same_as<optional<int64_t>>;
        { v.as_double() } -> std::same_as<optional<double>>;
        { v.as_bool(true) } -> std::same_as<bool>;
        { v.as_int(int64_t(1)) } -> std::same_as<int64_t>;
        { v.as_double(1.0) } -> std::same_as<double>;
        { v.empty() } -> std::same_as<bool>;
    };

    // as_string(fallback) is gone (DESIGN 857): a string node's text, else
    // a fallback, is is_string() ? as_string() : fallback
    template<class T>
    concept HasStringFallback = requires(const T& v, const string& s) { v.as_string(s); };

    template<class T>
    concept HasUintFallback = requires(const T& v) { { v.as_uint(uint64_t(1)) } -> std::same_as<uint64_t>; };

    template<class T>
    concept HasFileForms = requires(const T& v, const string& p) {
        { T::load(p) } -> std::same_as<expected<T, encoding::error>>;
        { T::async_load(p) } -> std::same_as<async::task<expected<T, encoding::error>>>;
        { v.save(p) } -> std::same_as<expected<void, encoding::error>>;
        { v.async_save(p) } -> std::same_as<async::task<expected<void, encoding::error>>>;
    };

    std::string text_of(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    string path_of(const std::filesystem::path& p) {
        return string(p.string());
    }

    std::string str(const string& s) {
        return std::string(s.as_string_view());
    }

    std::string str(const vector<byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // What a file's error looks like when the text is not to blame: the
    // stream's, without a place
    void expect_placeless(const encoding::error& e) {
        auto m = std::string(e.message().as_string_view());
        EXPECT_EQ(e.code(), encoding::errc::io) << m;
        EXPECT_TRUE(e.io_error()) << m;
        EXPECT_EQ(e.offset(), 0u) << m;
        EXPECT_EQ(e.line(), 0u) << m;
    }
}

// --- the families, both ways ---

// the contracts hold on the look-alikes: the line alone decides
static_assert(ef::binary_text::contract<LookAlikeCodec> && ef::file_format::contract<LookAlikeFile>
              && ef::token_reader::contract<LookAlikeReader> && ef::token_writer::contract<LookAlikeWriter>
              && ef::builder::contract<LookAlikeBuilder>);
static_assert(ef::document::contract<LookAlikeDocument>);
static_assert(!declares<Liar, ef::binary_text> && !declares<Liar, ef::document> && !declares<Liar, ef::file_format> && !declares<Liar, ef::token_reader>
              && !declares<Liar, ef::token_writer> && !declares<Liar, ef::builder>);

static_assert(declares<base32, ef::binary_text> && declares<base64, ef::binary_text> && declares<hex, ef::binary_text>
              && declares<ascii85, ef::binary_text> && declares<quoted_printable, ef::binary_text>);
static_assert(declares<const base64&, ef::binary_text> && declares<base64&&, ef::binary_text>);
static_assert(!declares<LookAlikeCodec, ef::binary_text> && !declares<encoding::pem, ef::binary_text>
              && !declares<json, ef::binary_text> && !declares<base64::encoder, ef::binary_text> && !declares<int, ef::binary_text>);

static_assert(declares<json, ef::file_format> && declares<toml, ef::file_format> && declares<yaml, ef::file_format>
              && declares<xml, ef::file_format> && declares<ini, ef::file_format> && declares<dotenv, ef::file_format>
              && declares<icalendar, ef::file_format> && declares<vcard, ef::file_format> && declares<email, ef::file_format>
              && declares<plist, ef::file_format>);
static_assert(!declares<LookAlikeFile, ef::file_format> && !declares<csv, ef::file_format> && !declares<cbor, ef::file_format>
              && !declares<net::http::cookie_jar, ef::file_format> && !declares<int, ef::file_format>);

static_assert(declares<json::reader, ef::token_reader> && declares<xml::reader, ef::token_reader>
              && declares<csv::reader, ef::token_reader>);
static_assert(!declares<LookAlikeReader, ef::token_reader> && !declares<io::buffered_reader, ef::token_reader>
              && !declares<json, ef::token_reader> && !declares<base64::decoder, ef::token_reader>);

static_assert(declares<json::writer, ef::token_writer> && declares<xml::writer, ef::token_writer>
              && declares<csv::writer, ef::token_writer>);
// io::buffered_writer has the shape (flush, async_flush) and no line
static_assert(ef::token_writer::contract<io::buffered_writer> && !declares<io::buffered_writer, ef::token_writer>);
static_assert(!declares<LookAlikeWriter, ef::token_writer> && !declares<base64::encoder, ef::token_writer>
              && !declares<json::builder, ef::token_writer>);

static_assert(declares<json::builder, ef::builder> && declares<xml::builder, ef::builder>);
static_assert(!declares<LookAlikeBuilder, ef::builder> && !declares<json, ef::builder>
              && !declares<immutable::map<int, int>::builder, ef::builder> && !declares<json::writer, ef::builder>);

// The documents (DESIGN 785): json, toml, yaml, cbor, plist; text by
// implication (their as_string(), built for a number: no bytes); json::token
// derives the provider and declares nothing (its text is the reader's block)
static_assert(declares<json, ef::document> && declares<toml, ef::document> && declares<yaml, ef::document>
              && declares<cbor, ef::document> && declares<plist, ef::document>);
static_assert(declares<json, sgcl::family::text> && declares<toml, sgcl::family::text> && declares<yaml, sgcl::family::text>
              && declares<cbor, sgcl::family::text> && declares<plist, sgcl::family::text>);
static_assert(!declares<json, sgcl::family::bytes> && !declares<cbor, sgcl::family::bytes> && !declares<plist, sgcl::family::bytes>);
static_assert(!declares<LookAlikeDocument, ef::document> && !declares<xml, ef::document> && !declares<json::token, ef::document>
              && !declares<json::token, sgcl::family::text> && !declares<slog::value, ef::document> && !declares<ini, ef::document>
              && !declares<string, ef::document> && !declares<csv, ef::document>);
// equality stays structural beside the node's own == (with a node, a string)
static_assert(req::equatable<json> && req::equatable<toml> && req::equatable<yaml> && req::equatable<cbor> && req::equatable<plist>);
static_assert(!std::is_copy_constructible_v<encoding::mixin::document_ops<json>>
              && std::is_nothrow_default_constructible_v<encoding::mixin::document_ops<json>>);

// Only document implies another family (text): a member of one is no member of the rest
static_assert(!declares<base64, ef::file_format> && !declares<json, ef::token_reader> && !declares<json::reader, ef::builder>
              && !declares<json::writer, ef::token_reader> && !declares<cbor, ef::file_format> && !declares<base64, ef::document>);

// The documents derive mixin::document_ops (DESIGN 785): asked here of the base
template<class T>
concept ProvidesDocument = std::derived_from<T, encoding::mixin::document_ops<T>>;

static_assert(ProvidesDocument<json> && ProvidesDocument<toml> && ProvidesDocument<yaml> && ProvidesDocument<cbor>
              && ProvidesDocument<plist>);
static_assert(ProvidesDocument<json::token> && !ProvidesDocument<LookAlikeDocument> && !ProvidesDocument<xml>
              && !ProvidesDocument<slog::value> && !ProvidesDocument<ini> && !ProvidesDocument<string>);

// The providers in the §6 form: who derives which; a public default
// constructor, the copy protected (never taken by value from outside)
static_assert(std::derived_from<base64, encoding::mixin::binary_text<base64>>
              && std::derived_from<base32, encoding::mixin::binary_text<base32>>);
static_assert(!std::is_base_of_v<encoding::mixin::binary_text<hex>, hex>
              && !std::is_base_of_v<encoding::mixin::binary_text<ascii85>, ascii85>
              && !std::is_base_of_v<encoding::mixin::binary_text<quoted_printable>, quoted_printable>);
static_assert(std::derived_from<toml, encoding::mixin::file_format<toml>> && std::derived_from<email, encoding::mixin::file_format<email>>);
static_assert(!std::is_copy_constructible_v<encoding::mixin::binary_text<base64>>
              && !std::is_copy_assignable_v<encoding::mixin::binary_text<base64>>
              && !std::is_copy_constructible_v<encoding::mixin::file_format<json>>
              && !std::is_copy_assignable_v<encoding::mixin::file_format<json>>);
static_assert(std::is_nothrow_default_constructible_v<encoding::mixin::file_format<json>>);

// --- the forms where the member has what they are made of ---

// The radix forms: base64 and base32 alone (they derive the provider); hex
// and ascii85 encode into a buffer through static forms of their own;
// quoted_printable has neither
static_assert(RadixForms<base64> && RadixForms<base32>);
static_assert(!HasPadded<hex> && !HasPadded<ascii85> && !HasPadded<quoted_printable>);
static_assert(HasEncodedSize<hex> && !HasEncodedSize<ascii85> && !HasEncodedSize<quoted_printable>);
static_assert(EncodesInto<hex> && EncodesInto<ascii85> && !EncodesInto<quoted_printable>);

// constants, as before: the forms are constexpr
static_assert(!base64::raw_url.padded() && base64::url.padded() && base64::standard.lenient().is_lenient());
static_assert(base64::standard.encoded_size(4) == 8 && base64::raw_standard.encoded_size(4) == 6);
static_assert(base32::standard.encoded_size(1) == 8 && base32::hex.without_padding().encoded_size(1) == 2);
static_assert(base64::standard.max_decoded_size(8) == 6 && base32::standard.max_decoded_size(8) == 5);

// The value with a fallback and empty(): every member, as_uint too (a
// TOML integer is signed: a non-negative one converts, DESIGN 785 Q10)
static_assert(HasFallbacks<json> && HasFallbacks<toml> && HasFallbacks<yaml> && HasFallbacks<cbor> && HasFallbacks<plist>);
static_assert(!HasStringFallback<json> && !HasStringFallback<toml> && !HasStringFallback<yaml> && !HasStringFallback<cbor>
              && !HasStringFallback<plist> && !HasStringFallback<json::token>);
static_assert(HasUintFallback<json> && HasUintFallback<yaml> && HasUintFallback<cbor> && HasUintFallback<plist>
              && HasUintFallback<toml>);

// load, save and their tasks: every member, a property list's new
static_assert(HasFileForms<json> && HasFileForms<toml> && HasFileForms<yaml> && HasFileForms<xml> && HasFileForms<ini>
              && HasFileForms<dotenv> && HasFileForms<icalendar> && HasFileForms<vcard> && HasFileForms<email>
              && HasFileForms<plist>);

// the members' own forms beside the mixins' stay
static_assert(requires { json::load<int>(string()); json::async_load<int>(string()); });
static_assert(requires(const email& m) { email::async_load(string(), email::limits()); m.async_save(string(), email::write_options()); });
static_assert(requires(const plist& p) { p.save(string(), plist::format::binary); });

// --- the members keep their layout and their manners ---

static_assert(sizeof(base64) == 336 && sizeof(base32) == 304 && sizeof(quoted_printable) == 2);
static_assert(sizeof(json) == 24 && sizeof(toml) == 24 && sizeof(yaml) == 24 && sizeof(cbor) == 24 && sizeof(plist) == 8);
static_assert(sizeof(xml) == 8 && sizeof(ini) == 16 && sizeof(dotenv) == 16 && sizeof(icalendar) == 8 && sizeof(vcard) == 8
              && sizeof(email) == 8);
static_assert(sizeof(json::builder) == 56 && sizeof(xml::builder) == 56);
static_assert(std::is_trivially_copyable_v<base64> && std::is_trivially_copyable_v<base32>
              && std::is_trivially_copyable_v<quoted_printable> && std::is_standard_layout_v<base64>);
static_assert(std::is_aggregate_v<hex> && std::is_aggregate_v<ascii85>);
static_assert(std::is_nothrow_move_constructible_v<json> && std::is_nothrow_move_constructible_v<plist>
              && std::is_nothrow_copy_constructible_v<json::reader> && std::is_nothrow_move_constructible_v<xml::reader>);

// Every member with a default constructor is built with {} and value-initialized,
// as it was before the mixins: hex and ascii85 are aggregates of no base
template<class T>
concept BuiltEmpty = requires { T{}; T(); new T{}; };

static_assert(BuiltEmpty<hex> && BuiltEmpty<ascii85>);
static_assert(BuiltEmpty<json> && BuiltEmpty<toml> && BuiltEmpty<yaml> && BuiltEmpty<cbor> && BuiltEmpty<plist>
              && BuiltEmpty<xml> && BuiltEmpty<ini> && BuiltEmpty<dotenv> && BuiltEmpty<icalendar> && BuiltEmpty<vcard>
              && BuiltEmpty<email> && BuiltEmpty<json::builder>);

TEST(EncodingFamilies_Tests, EveryMemberBuildsWithBracesAndValueInitialization) {
    hex h{};
    ascii85 a{};
    auto h2 = hex();
    auto a2 = ascii85();
    EXPECT_EQ(str(h.encode("a")), "61");
    EXPECT_EQ(str(h2.encode("a")), "61");
    EXPECT_EQ(str(a.encode("Hello")), "87cURDZ");
    EXPECT_EQ(str(a2.encode("Hello")), "87cURDZ");
    EXPECT_TRUE(json{}.is_null() && json().is_null());
    EXPECT_TRUE(toml{}.empty() && toml().empty());
    EXPECT_TRUE(yaml{}.is_null() && yaml().is_null());
    EXPECT_TRUE(cbor{}.is_null() && cbor().is_null());
    EXPECT_TRUE(plist{}.empty() && plist().empty());
    EXPECT_EQ(xml{}, xml());
    EXPECT_EQ(ini{}, ini());
    EXPECT_EQ(dotenv{}, dotenv());
    EXPECT_EQ(icalendar{}, icalendar());
    EXPECT_EQ(vcard{}, vcard());
    EXPECT_FALSE(str(email{}.to_string()).empty());
    EXPECT_EQ(json::builder{}.build(), json::array({}));
    EXPECT_EQ(json::builder().build(), json::array({}));
}

// --- the radix forms give what the codecs gave ---

// RFC 4648 section 10, both codecs, padded and not, through every form the
// mixin carries
TEST(EncodingFamilies_Tests, TheRadixFormsGiveTheVectorsOfTheRfc) {
    const char* in[] = {"", "f", "fo", "foo", "foob", "fooba", "foobar"};
    const char* b64[] = {"", "Zg==", "Zm8=", "Zm9v", "Zm9vYg==", "Zm9vYmE=", "Zm9vYmFy"};
    const char* b32[] = {"", "MY======", "MZXQ====", "MZXW6===", "MZXW6YQ=", "MZXW6YTB", "MZXW6YTBOI======"};
    const char* b32h[] = {"", "CO======", "CPNG====", "CPNMU===", "CPNMUOG=", "CPNMUOJ1", "CPNMUOJ1E8======"};
    for (size_t i = 0; i < std::size(in); ++i) {
        std::string data = in[i];
        EXPECT_EQ(str(base64::standard.encode(data)), b64[i]);
        EXPECT_EQ(str(base64::standard.encode(string(data))), b64[i]);
        EXPECT_EQ(str(base64::standard.encode(string(data).as_span())), b64[i]);
        EXPECT_EQ(str(base32::standard.encode(data)), b32[i]);
        EXPECT_EQ(str(base32::hex.encode(data)), b32h[i]);
        std::string raw = b64[i];
        raw.erase(raw.find_last_not_of('=') + 1);
        EXPECT_EQ(str(base64::raw_standard.encode(data)), raw);
        EXPECT_EQ(str(value_of(base64::standard.decode(string(b64[i])))), data);
        EXPECT_EQ(str(value_of(base64::raw_standard.decode(string(raw)))), data);
        EXPECT_EQ(str(value_of(base32::standard.decode(string(b32[i])))), data);
        EXPECT_EQ(str(value_of(base32::hex.decode(string(b32h[i])))), data);
        EXPECT_EQ(base64::standard.encoded_size(data.size()), std::strlen(b64[i]));
        EXPECT_EQ(base32::standard.encoded_size(data.size()), std::strlen(b32[i]));

        std::string out(base64::standard.encoded_size(data.size()), '?');
        EXPECT_EQ(base64::standard.encode_to(span<char>(out.data(), out.size()), string(data).as_span()), out.size());
        EXPECT_EQ(out, b64[i]);
        std::string back(base32::standard.max_decoded_size(std::strlen(b32[i])), '\0');
        auto n = base32::standard.decode_to(span<byte>(reinterpret_cast<byte*>(back.data()), back.size()), b32[i]);
        ASSERT_TRUE(n);
        EXPECT_EQ(back.substr(0, *n), data);
    }
}

// Strict by default, lenient on request; a codec without padding refuses
// it; the place of the first character that is not of the text
TEST(EncodingFamilies_Tests, TheRadixFormsAtTheirEdges) {
    auto wrapped = base64::standard.decode(string("Zm9v\r\nYmFy"));
    ASSERT_FALSE(wrapped);
    EXPECT_EQ(wrapped.error().code(), encoding::errc::invalid_character);
    EXPECT_EQ(wrapped.error().offset(), 4u);
    EXPECT_EQ(str(value_of(base64::standard.lenient().decode(string("Zm9v\r\nYmFy")))), "foobar");
    EXPECT_FALSE(base64::raw_standard.decode(string("Zg==")));
    EXPECT_FALSE(base64::standard.decode(string("Zh==")));   // bits past the data (section 3.5)
    EXPECT_EQ(str(value_of(base64::standard.lenient().decode(string("Zh==")))), "f");
    EXPECT_FALSE(base32::standard.decode(string("my======")));   // lower case is outside the alphabet

    // sizes at the edge of size_t
    EXPECT_EQ(base64::standard.encoded_size(std::numeric_limits<size_t>::max()), std::numeric_limits<size_t>::max());
    EXPECT_EQ(base32::standard.encoded_size(std::numeric_limits<size_t>::max()), std::numeric_limits<size_t>::max());
    EXPECT_EQ(base64::standard.max_decoded_size(0), 0u);

    // a buffer smaller than the size asked for is a mistake of the program
    char small[3];
    std::string data = "foo";
    EXPECT_THROW((void)base64::standard.encode_to(span<char>(small, 3), string(data).as_span()), length_error);
    byte none[1];
    EXPECT_THROW((void)base32::standard.decode_to(span<byte>(none, 1), "MZXW6==="), length_error);
    EXPECT_EQ(value_of(base32::standard.decode_to(span<byte>(none, size_t(0)), "")), 0u);

    // a codec of the program's alphabet and padding
    constexpr base64 dots("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:", '-');
    EXPECT_EQ(str(dots.encode("f")), "Zg--");
    EXPECT_TRUE(dots.padded());
    EXPECT_FALSE(dots.without_padding().padded());
    EXPECT_EQ(str(value_of(dots.decode(string("Zg--")))), "f");
}

// The streams the mixin makes are the codec's own handles, fed in pieces
TEST(EncodingFamilies_Tests, TheRadixStreams) {
    std::string data = "foobar, and more of it";
    tracked_ptr out = make_tracked<io::buffer>();
    base64::encoder e = base64::standard.encoder_to(io::writer(out));
    for (char c : data) {
        ASSERT_TRUE(e.write(span<const byte>(reinterpret_cast<const byte*>(&c), 1)));
    }
    ASSERT_TRUE(e.close());
    EXPECT_EQ(out->text(), base64::standard.encode(data));

    tracked_ptr in = make_tracked<io::buffer>(base32::standard.encode(data));
    base32::decoder d = base32::standard.decoder_from(io::reader(in));
    std::string back;
    byte piece[3];
    for (;;) {
        auto n = d.read(span<byte>(piece, 3));
        ASSERT_TRUE(n);
        if (*n == 0) {
            break;
        }
        back.append(reinterpret_cast<const char*>(piece), *n);
    }
    EXPECT_EQ(back, data);
}

// --- the value with a fallback ---

namespace {
    // Every form of a member: the value of its kind, the fallback for
    // another kind and for a value that does not fit
    template<class D>
    void expect_fallbacks(const D& yes, const D& number, const D& text, const D& other, const D& negative) {
        EXPECT_TRUE(yes.as_bool(false));
        EXPECT_TRUE(number.as_bool(true));
        EXPECT_FALSE(other.as_bool(false));
        EXPECT_EQ(number.as_int(-1), 42);
        EXPECT_EQ(text.as_int(-1), -1);
        EXPECT_EQ(number.as_double(-1.5), 42.0);
        EXPECT_EQ(text.as_double(-1.5), -1.5);
        EXPECT_EQ(str(text.as_string()), "abc");
        EXPECT_TRUE(text.is_string());
        EXPECT_FALSE(number.is_string());
        EXPECT_EQ(str(number.as_string()), "42");
        EXPECT_EQ(negative.as_int(0), -7);
        if constexpr (HasUintFallback<D>) {
            EXPECT_EQ(number.as_uint(9), 42u);
            EXPECT_EQ(negative.as_uint(9), 9u);
            EXPECT_EQ(text.as_uint(9), 9u);
        }
        EXPECT_TRUE(number.empty());
        EXPECT_TRUE(text.empty());
    }
}

TEST(EncodingFamilies_Tests, TheFallbacksOfEveryDocument) {
    expect_fallbacks(json(true), json(42), json("abc"), json(), json(-7));
    expect_fallbacks(toml(true), toml(42), toml("abc"), toml::array({}), toml(-7));
    expect_fallbacks(yaml(true), yaml(42), yaml("abc"), yaml(), yaml(-7));
    expect_fallbacks(cbor(true), cbor(42), cbor("abc"), cbor(), cbor(-7));
    expect_fallbacks(plist(true), plist(42), plist("abc"), plist(), plist(-7));
}

// What each member's own as_x() answers at its edges is what the fallback
// form follows: a number that does not fit an int64 is the fallback of
// as_int and the value of as_uint; 2.5 converts to 2 (DESIGN 857)
TEST(EncodingFamilies_Tests, TheFallbacksAtTheEdges) {
    const uint64_t big = uint64_t(std::numeric_limits<int64_t>::max()) + 1;
    EXPECT_EQ(json(big).as_int(5), 5);
    EXPECT_EQ(json(big).as_uint(5), big);
    EXPECT_EQ(json(2.5).as_int(5), 2);
    EXPECT_EQ(json(2.0).as_int(5), 2);
    EXPECT_EQ(cbor(big).as_int(5), 5);
    EXPECT_EQ(cbor(big).as_uint(5), big);
    EXPECT_EQ(plist(big).as_int(5), 5);
    EXPECT_EQ(plist(big).as_uint(5), big);
    EXPECT_EQ(plist(std::numeric_limits<int64_t>::min()).as_int(5), std::numeric_limits<int64_t>::min());
    EXPECT_EQ(yaml(std::numeric_limits<int64_t>::min()).as_int(5), std::numeric_limits<int64_t>::min());
    EXPECT_EQ(toml(std::numeric_limits<int64_t>::min()).as_int(5), std::numeric_limits<int64_t>::min());
    // a member of a map that is not there is the empty value, whose
    // fallback is the fallback
    json j = value_of(json::parse(string(R"({"port": 8080, "name": "n"})")));
    EXPECT_EQ(j["port"].as_int(80), 8080);
    EXPECT_EQ(j["none"].as_int(80), 80);
    EXPECT_FALSE(j["none"].is_string());
    toml t = value_of(toml::parse(string("port = 8080\n")));
    EXPECT_EQ(t["port"].as_int(80), 8080);
    EXPECT_EQ(t["none"].as_int(80), 80);
    plist d = plist::dictionary({{"port", 8080}});
    EXPECT_EQ(d["port"].as_int(80), 8080);
    EXPECT_EQ(d["none"].as_int(80), 80);
}

// empty(): no elements and no members, as size() says
TEST(EncodingFamilies_Tests, EmptyOfEveryDocument) {
    EXPECT_TRUE(json::array({}).empty());
    EXPECT_FALSE(json::array({1}).empty());
    EXPECT_FALSE(json::object({{"a", 1}}).empty());
    EXPECT_TRUE(toml::table({}).empty());
    EXPECT_FALSE(toml::table({{"a", 1}}).empty());
    EXPECT_TRUE(yaml::sequence({}).empty());
    EXPECT_FALSE(yaml::mapping({{"a", 1}}).empty());
    EXPECT_TRUE(cbor::array({}).empty());
    EXPECT_FALSE(cbor::map({{1, 2}}).empty());
    EXPECT_TRUE(plist().empty());   // an empty dictionary
    EXPECT_TRUE(plist::array({}).empty());
    EXPECT_FALSE(plist::array({1}).empty());
    EXPECT_FALSE(plist::dictionary({{"a", 1}}).empty());
    EXPECT_TRUE(plist::data(span<const byte>()).empty());
}

// --- the files ---

// Every member saved and loaded back: the text the class wrote, the same
// value; json's and xml's save end the text with a new line (their own
// save), the rest write it as it is (the mixin's)
TEST(EncodingFamilies_Tests, EveryFormatSavesAndLoads) {
    sgcl_test::TempDir dir("sgcl-families");
    json j = json::object({{"a", 1}});
    ASSERT_TRUE(j.save(path_of(dir / "a.json")));
    EXPECT_EQ(text_of(dir / "a.json"), str(j.to_string()) + "\n");
    EXPECT_EQ(value_of(json::load(path_of(dir / "a.json"))), j);
    xml x = xml("a", "b");
    ASSERT_TRUE(x.save(path_of(dir / "a.xml")));
    EXPECT_EQ(text_of(dir / "a.xml"), str(x.to_string()) + "\n");
    EXPECT_EQ(value_of(xml::load(path_of(dir / "a.xml"))), x);
    toml t = toml::table({{"a", 1}});
    ASSERT_TRUE(t.save(path_of(dir / "a.toml")));
    EXPECT_EQ(text_of(dir / "a.toml"), str(t.to_string()));
    EXPECT_EQ(value_of(toml::load(path_of(dir / "a.toml"))), t);
    yaml y = yaml::mapping({{"a", 1}});
    ASSERT_TRUE(y.save(path_of(dir / "a.yaml")));
    EXPECT_EQ(text_of(dir / "a.yaml"), str(y.to_string()));
    EXPECT_EQ(value_of(yaml::load(path_of(dir / "a.yaml"))), y);
    ini c = ini().set("s", "k", "v");
    ASSERT_TRUE(c.save(path_of(dir / "a.ini")));
    EXPECT_EQ(text_of(dir / "a.ini"), str(c.to_string()));
    EXPECT_EQ(value_of(ini::load(path_of(dir / "a.ini"))), c);
    dotenv e = dotenv::from({{"A", "1"}});
    ASSERT_TRUE(e.save(path_of(dir / "a.env")));
    EXPECT_EQ(text_of(dir / "a.env"), str(e.to_string()));
    EXPECT_EQ(value_of(dotenv::load(path_of(dir / "a.env"))), e);
    icalendar cal;
    ASSERT_TRUE(cal.save(path_of(dir / "a.ics")));
    EXPECT_EQ(text_of(dir / "a.ics"), str(cal.to_string()));
    EXPECT_EQ(value_of(icalendar::load(path_of(dir / "a.ics"))), cal);
    vcard v = vcard().add(encoding::content_line::text("FN", "Jan"));
    ASSERT_TRUE(v.save(path_of(dir / "a.vcf")));
    EXPECT_EQ(text_of(dir / "a.vcf"), str(v.to_string()));
    EXPECT_EQ(value_of(vcard::load(path_of(dir / "a.vcf"))), v);
    email m;
    m.set_subject("s");
    ASSERT_TRUE(m.save(path_of(dir / "a.eml")));
    EXPECT_EQ(text_of(dir / "a.eml"), str(m.to_string()));
    EXPECT_EQ(str(value_of(email::load(path_of(dir / "a.eml"))).subject()), "s");
    plist p = plist::dictionary({{"a", 1}});
    ASSERT_TRUE(p.save(path_of(dir / "a.plist")));
    EXPECT_EQ(text_of(dir / "a.plist"), str(p.to_xml()));
    EXPECT_EQ(value_of(plist::load(path_of(dir / "a.plist"))), p);
}

// The tasks of every member: the file the plain form writes, the value it
// reads; the value copied into the frame, so the task outlives the object
// it was made from
TEST(EncodingFamilies_Tests, TheTasksOfEveryFormat) {
    sgcl_test::TempDir dir("sgcl-families");
    auto saved = [&](auto make, const char* name) {
        auto task = [&] {
            auto value = make();
            return value.async_save(path_of(dir / name));   // the value goes out of scope here
        }();
        collector::force_collect(true);
        return bool(task.wait());
    };
    ASSERT_TRUE(saved([] { return json::object({{"a", 1}}); }, "t.json"));
    ASSERT_TRUE(saved([] { return xml("a", "b"); }, "t.xml"));
    ASSERT_TRUE(saved([] { return toml::table({{"a", 1}}); }, "t.toml"));
    ASSERT_TRUE(saved([] { return yaml::sequence({1, 2}); }, "t.yaml"));
    ASSERT_TRUE(saved([] { return ini().set("s", "k", "v"); }, "t.ini"));
    ASSERT_TRUE(saved([] { return dotenv::from({{"A", "1"}}); }, "t.env"));
    ASSERT_TRUE(saved([] { return icalendar(); }, "t.ics"));
    ASSERT_TRUE(saved([] { return vcard().add(encoding::content_line::text("FN", "Jan")); }, "t.vcf"));
    ASSERT_TRUE(saved([] { email m; m.set_subject("s"); return m; }, "t.eml"));
    ASSERT_TRUE(saved([] { return plist::dictionary({{"a", 1}}); }, "t.plist"));

    EXPECT_EQ(text_of(dir / "t.json"), str(json::object({{"a", 1}}).to_string()) + "\n");
    EXPECT_EQ(text_of(dir / "t.xml"), str(xml("a", "b").to_string()) + "\n");
    EXPECT_EQ(text_of(dir / "t.toml"), str(toml::table({{"a", 1}}).to_string()));
    EXPECT_EQ(text_of(dir / "t.plist"), str(plist::dictionary({{"a", 1}}).to_xml()));   // the XML form, as save(path)

    EXPECT_EQ(value_of(json::async_load(path_of(dir / "t.json")).wait()), json::object({{"a", 1}}));
    EXPECT_EQ(value_of(xml::async_load(path_of(dir / "t.xml")).wait()), xml("a", "b"));
    EXPECT_EQ(value_of(toml::async_load(path_of(dir / "t.toml")).wait()), toml::table({{"a", 1}}));
    EXPECT_EQ(value_of(yaml::async_load(path_of(dir / "t.yaml")).wait()), yaml::sequence({1, 2}));
    EXPECT_EQ(value_of(ini::async_load(path_of(dir / "t.ini")).wait()), ini().set("s", "k", "v"));
    EXPECT_EQ(value_of(dotenv::async_load(path_of(dir / "t.env")).wait()), dotenv::from({{"A", "1"}}));
    EXPECT_EQ(value_of(icalendar::async_load(path_of(dir / "t.ics")).wait()), icalendar());
    EXPECT_TRUE(vcard::async_load(path_of(dir / "t.vcf")).wait());
    EXPECT_EQ(str(value_of(email::async_load(path_of(dir / "t.eml")).wait()).subject()), "s");
    EXPECT_EQ(value_of(plist::async_load(path_of(dir / "t.plist")).wait()), plist::dictionary({{"a", 1}}));

    // a property list's binary file read by the task, as load reads it
    ASSERT_TRUE(plist::array({1, "x"}).save(path_of(dir / "b.plist"), plist::format::binary));
    EXPECT_EQ(value_of(plist::async_load(path_of(dir / "b.plist")).wait()), plist::array({1, "x"}));

    // a task not awaited does nothing (the file is not there)
    {
        auto never = json(1).async_save(path_of(dir / "never.json"));
    }
    EXPECT_FALSE(std::filesystem::exists(dir / "never.json"));
}

// A file that does not open or write is errc::io without a place, in every
// form; what a task gives is what the plain form gives
TEST(EncodingFamilies_Tests, TheErrorsOfTheFiles) {
    sgcl_test::TempDir dir("sgcl-families");
    auto none = [&](const char* name) { return path_of(dir / name); };
    auto nodir = [&](const char* name) { return path_of(dir / "no" / name); };
    expect_placeless(error_of(json::load(none("a.json"))));
    expect_placeless(error_of(json::async_load(none("a.json")).wait()));
    expect_placeless(error_of(xml::async_load(none("a.xml")).wait()));
    expect_placeless(error_of(toml::async_load(none("a.toml")).wait()));
    expect_placeless(error_of(yaml::async_load(none("a.yaml")).wait()));
    expect_placeless(error_of(ini::async_load(none("a.ini")).wait()));
    expect_placeless(error_of(dotenv::async_load(none("a.env")).wait()));
    expect_placeless(error_of(icalendar::async_load(none("a.ics")).wait()));
    expect_placeless(error_of(vcard::async_load(none("a.vcf")).wait()));
    EXPECT_EQ(error_of(email::async_load(none("a.eml")).wait()).code(), encoding::errc::io);
    EXPECT_EQ(error_of(plist::async_load(none("a.plist")).wait()).code(), encoding::errc::io);

    expect_placeless(error_of(json(1).async_save(nodir("a.json")).wait()));
    expect_placeless(error_of(xml("a").async_save(nodir("a.xml")).wait()));
    expect_placeless(error_of(toml().async_save(nodir("a.toml")).wait()));
    expect_placeless(error_of(yaml(1).async_save(nodir("a.yaml")).wait()));
    expect_placeless(error_of(ini().async_save(nodir("a.ini")).wait()));
    expect_placeless(error_of(dotenv().async_save(nodir("a.env")).wait()));
    expect_placeless(error_of(icalendar().async_save(nodir("a.ics")).wait()));
    expect_placeless(error_of(vcard().async_save(nodir("a.vcf")).wait()));
    EXPECT_EQ(error_of(email().async_save(nodir("a.eml")).wait()).code(), encoding::errc::io);
    EXPECT_EQ(error_of(plist().async_save(nodir("a.plist")).wait()).code(), encoding::errc::io);
    EXPECT_EQ(error_of(plist().save(nodir("a.plist"))).code(), encoding::errc::io);

    // a text that does not parse keeps its place through the task
    std::ofstream(dir / "bad.toml") << "a = 1\nb = ";
    EXPECT_EQ(str(error_of(toml::async_load(none("bad.toml")).wait()).message()), "2:5: a value expected");
    std::ofstream(dir / "bad.plist") << "<plist><dict><key>a</key></plist>";
    EXPECT_NE(error_of(plist::async_load(none("bad.plist")).wait()).code(), encoding::errc::io);

    // the empty path, the edge of every name
    EXPECT_EQ(error_of(json::load(string())).code(), encoding::errc::io);
    EXPECT_EQ(error_of(plist::async_load(string()).wait()).code(), encoding::errc::io);
    EXPECT_EQ(error_of(toml::table({}).async_save(string()).wait()).code(), encoding::errc::io);
}

// --- every operation of each family, through the form a function takes ---

namespace {
    // What the operations of binary_text gave: encode of bytes and of a
    // string, decode back, the encoder and the decoder over io streams
    struct CodecResult {
        string of_bytes;
        string of_string;
        vector<byte> back;
        string streamed;
        vector<byte> unstreamed;
    };

    CodecResult codec_ops(const declares<ef::binary_text> auto& c, const string& data) {
        CodecResult r;
        r.of_bytes = c.encode(data.as_span());
        r.of_string = c.encode(data);
        r.back = value_of(c.decode(r.of_bytes));
        tracked_ptr out = make_tracked<io::buffer>();
        auto e = c.encoder_to(io::writer(out));
        EXPECT_TRUE(e.write(data.as_span()));
        if constexpr (declares<decltype(e), io::family::closer>) {
            EXPECT_TRUE(e.close());   // the last group of a radix
        }
        r.streamed = out->text();
        tracked_ptr in = make_tracked<io::buffer>(r.of_bytes);
        r.unstreamed = value_of(io::read_all(io::reader(c.decoder_from(io::reader(in)))));
        return r;
    }

    // A file format: saved and loaded back, by the plain forms and the tasks
    template<class F>
    requires declares<F, ef::file_format>
    pair<F, F> file_ops(const F& value, const string& sync_path, const string& task_path) {
        EXPECT_TRUE(value.save(sync_path));
        EXPECT_TRUE(value.async_save(task_path).wait());
        return {value_of(F::load(sync_path)), value_of(F::async_load(task_path).wait())};
    }

    // A token reader to its end: the first token in a task, the rest on the
    // thread; npos where it stopped on an error
    size_t token_ops(declares<ef::token_reader> auto& r) {
        size_t n = r.async_next().wait() ? 1 : 0;
        while (r.next()) {
            ++n;
        }
        return r.last_error() ? std::string::npos : n;
    }

    bool flush_now(declares<ef::token_writer> auto& w) {
        return bool(w.flush());
    }

    bool flush_in_task(declares<ef::token_writer> auto& w) {
        return bool(w.async_flush().wait());
    }

    // A builder: a node of one member set, then a node holding it
    template<class B>
    requires declares<B, ef::builder>
    auto builder_ops(B& b) -> decltype(b.build()) {
        auto part = b.set(string("k"), string("v")).build();
        return b.push_back(part).build();
    }

    // The minimal classes of the program's: the line and the contract, and
    // nothing else (MIXINS.md §9: what a function over the family may call)
    struct MinEncoder {
        using families = sgcl::families<io::family::writer>;
        io::writer out;

        expected<size_t, io::error> write(span<const byte> data) {
            return out.write(data);
        }
    };

    struct MinDecoder {
        using families = sgcl::families<io::family::reader>;
        io::reader in;

        expected<size_t, io::error> read(span<byte> data) {
            return in.read(data);
        }
    };

    // The identity codec: the text is the bytes
    struct MinCodec {
        using families = sgcl::families<ef::binary_text>;

        string encode(span<const byte> data) const {
            return string(reinterpret_cast<const char*>(data.data()), data.size());
        }

        string encode(const string& text) const {
            return text;
        }

        expected<vector<byte>, encoding::error> decode(const string& text) const {
            vector<byte> v;
            for (char ch : text) {
                v.push_back(byte(ch));
            }
            return v;
        }

        MinEncoder encoder_to(const io::writer& out) const {
            return MinEncoder{out};
        }

        MinDecoder decoder_from(const io::reader& in) const {
            return MinDecoder{in};
        }
    };

    // A number kept in a file as its decimal text
    struct MinFile {
        using families = sgcl::families<ef::file_format>;
        int64_t n = 0;

        static expected<MinFile, encoding::error> load(const string& path) {
            std::ifstream in(std::string(path.as_string_view()));
            MinFile f;
            if (!(in >> f.n)) {
                return unexpected(encoding::error(encoding::errc::type_mismatch, 0));
            }
            return f;
        }

        static async::task<expected<MinFile, encoding::error>> async_load(string path) {
            co_return load(path);
        }

        expected<void, encoding::error> save(const string& path) const {
            std::ofstream(std::string(path.as_string_view())) << n;
            return {};
        }

        async::task<expected<void, encoding::error>> async_save(string path) const {
            co_return save(path);
        }
    };

    // The same through the provider: the class gives parse and to_string
    struct ProvidedFile
    : encoding::mixin::file_format<ProvidedFile> {
        using families = sgcl::families<ef::file_format>;
        string text;

        static expected<ProvidedFile, encoding::error> parse(const io::reader& in) {
            ProvidedFile f;
            f.text = value_of(io::read_all_text(in));
            return f;
        }

        string to_string() const {
            return text;
        }
    };

    // k tokens, then the end
    struct MinTokens {
        using families = sgcl::families<ef::token_reader>;
        int left = 0;
        optional<encoding::error> error;

        optional<int> next() {
            return left > 0 ? optional<int>(left--) : nullopt;
        }

        async::task<optional<int>> async_next() {
            co_return next();
        }

        const optional<encoding::error>& last_error() const noexcept {
            return error;
        }
    };

    struct MinWriter {
        using families = sgcl::families<ef::token_writer>;
        int flushed = 0;

        expected<void, io::error> flush() {
            ++flushed;
            return {};
        }

        async::task<expected<void, io::error>> async_flush() {
            co_return flush();
        }
    };

    // Numbers gathered; set adds the length of its name and value
    struct MinBuilder {
        using families = sgcl::families<ef::builder>;
        int64_t sum = 0;

        int64_t build() {
            return std::exchange(sum, 0);
        }

        MinBuilder& push_back(int64_t v) {
            sum += v;
            return *this;
        }

        MinBuilder& set(const string& name, const string& value) {
            sum += int64_t(name.size() + value.size());
            return *this;
        }
    };
}

static_assert(declares<MinCodec, ef::binary_text> && declares<MinFile, ef::file_format>
              && declares<ProvidedFile, ef::file_format> && declares<MinTokens, ef::token_reader>
              && declares<MinWriter, ef::token_writer> && declares<MinBuilder, ef::builder>);

// RFC 4648 sections 4, 6 and 8, Ascii85 and RFC 2045 section 6.7 of
// "foo\xffbar" (the expected texts printed by Python's base64, binascii and
// quopri: b64encode, b32encode, hexlify, a85encode, encodestring), through
// every operation of the family on every member and on the program's codec
TEST(EncodingFamilies_Tests, EveryOperationOfBinaryTextOnEveryMember) {
    const string data("foo\xff" "bar");
    auto check = [&](const auto& codec, const char* text) {
        CodecResult r = codec_ops(codec, data);
        EXPECT_EQ(str(r.of_bytes), text);
        EXPECT_EQ(str(r.of_string), text);
        EXPECT_EQ(str(r.back), str(data));
        EXPECT_EQ(str(r.streamed), text);
        EXPECT_EQ(str(r.unstreamed), str(data));
    };
    check(base64::standard, "Zm9v/2Jhcg==");
    check(base32::standard, "MZXW773CMFZA====");
    check(hex{}, "666f6fff626172");
    check(ascii85{}, "AoDVf@UX9");
    check(quoted_printable::standard, "foo=FFbar");
    check(MinCodec{}, "foo\xff" "bar");

    // the empty input, the edge of every member
    for (CodecResult r : {codec_ops(base64::standard, string()), codec_ops(hex{}, string()), codec_ops(ascii85{}, string()),
                          codec_ops(quoted_printable::standard, string()), codec_ops(MinCodec{}, string())}) {
        EXPECT_TRUE(r.of_bytes.empty() && r.of_string.empty() && r.back.empty() && r.streamed.empty() && r.unstreamed.empty());
    }
}

TEST(EncodingFamilies_Tests, EveryOperationOfFileFormatOnEveryMember) {
    sgcl_test::TempDir dir("sgcl-families");
    auto path = [&](const char* name) { return path_of(dir / name); };
    auto same_text = [](const auto& value, const auto& loaded) {
        EXPECT_EQ(str(loaded.first.to_string()), str(value.to_string()));
        EXPECT_EQ(str(loaded.second.to_string()), str(value.to_string()));
    };
    json j = json::object({{"a", 1}});
    same_text(j, file_ops(j, path("a.json"), path("b.json")));
    toml t = toml::table({{"a", 1}});
    same_text(t, file_ops(t, path("a.toml"), path("b.toml")));
    yaml y = yaml::mapping({{"a", 1}});
    same_text(y, file_ops(y, path("a.yaml"), path("b.yaml")));
    xml x = xml("a", "b");
    same_text(x, file_ops(x, path("a.xml"), path("b.xml")));
    ini c = ini().set("s", "k", "v");
    same_text(c, file_ops(c, path("a.ini"), path("b.ini")));
    dotenv e = dotenv::from({{"A", "1"}});
    same_text(e, file_ops(e, path("a.env"), path("b.env")));
    icalendar cal;
    same_text(cal, file_ops(cal, path("a.ics"), path("b.ics")));
    vcard v = vcard().add(encoding::content_line::text("FN", "Jan"));
    same_text(v, file_ops(v, path("a.vcf"), path("b.vcf")));
    email m;
    m.set_subject("s");
    auto mails = file_ops(m, path("a.eml"), path("b.eml"));
    EXPECT_EQ(str(mails.first.subject()), "s");
    EXPECT_EQ(str(mails.second.subject()), "s");
    plist p = plist::dictionary({{"a", 1}});
    auto lists = file_ops(p, path("a.plist"), path("b.plist"));
    EXPECT_EQ(lists.first, p);
    EXPECT_EQ(lists.second, p);

    auto mine = file_ops(MinFile{42}, path("a.num"), path("b.num"));
    EXPECT_EQ(mine.first.n, 42);
    EXPECT_EQ(mine.second.n, 42);
    ProvidedFile given;
    given.text = string("as it is");
    auto provided = file_ops(given, path("a.txt"), path("b.txt"));
    EXPECT_EQ(str(provided.first.text), "as it is");
    EXPECT_EQ(str(provided.second.text), "as it is");
    EXPECT_EQ(text_of(dir / "a.txt"), "as it is");   // the provider's save writes the text as it is

    // a file that is not there: errc::io without a place, through the provider
    expect_placeless(error_of(ProvidedFile::load(path("none.txt"))));
    expect_placeless(error_of(ProvidedFile::async_load(path("none.txt")).wait()));
}

// json's tokens of {"a": [1, 2]}: { a [ 1 2 ] } (RFC 8259's structural
// characters and values, as json::reader gives them); xml's of <a>t</a>: the
// start, the text, the end; csv's of two lines: two records (no header by
// default); the program's reader: its three
TEST(EncodingFamilies_Tests, EveryOperationOfTokenReaderOnEveryMember) {
    json::reader j(string(R"({"a": [1, 2]})"));
    EXPECT_EQ(token_ops(j), 7u);
    xml::reader x(string("<a>t</a>"));
    EXPECT_EQ(token_ops(x), 3u);
    csv::reader c(string("x,y\n1,2\n"));
    EXPECT_EQ(token_ops(c), 2u);
    MinTokens mine{3, nullopt};
    EXPECT_EQ(token_ops(mine), 3u);

    // the empty text: no token; a text that stops on an error says so
    json::reader none(string(""));
    EXPECT_EQ(token_ops(none), 0u);
    csv::reader empty_csv(string(""));
    EXPECT_EQ(token_ops(empty_csv), 0u);
    json::reader broken(string("[1, }"));
    EXPECT_EQ(token_ops(broken), std::string::npos);
    MinTokens failed{0, encoding::error(encoding::errc::io, 0)};
    EXPECT_EQ(token_ops(failed), std::string::npos);
}

// The writes gather in the writer: nothing reaches the stream before a
// flush, the plain one or the task's
TEST(EncodingFamilies_Tests, EveryOperationOfTokenWriterOnEveryMember) {
    tracked_ptr out = make_tracked<io::buffer>();
    {
        json::writer w{io::writer(out)};
        w.begin_array().end_array();
        EXPECT_EQ(str(out->text()), "");
        ASSERT_TRUE(flush_now(w));
        EXPECT_EQ(str(out->text()), "[]\n");   // a value at the top level ends its line
        w.begin_object().end_object();
        ASSERT_TRUE(flush_in_task(w));
        EXPECT_EQ(str(out->text()), "[]\n{}\n");
    }
    out = make_tracked<io::buffer>();
    {
        xml::writer w{io::writer(out)};
        w.start("a").end();
        ASSERT_TRUE(flush_now(w));
        EXPECT_EQ(str(out->text()), "<a/>");   // no content: <empty/>
        w.start("b").end();
        ASSERT_TRUE(flush_in_task(w));
        EXPECT_EQ(str(out->text()), "<a/><b/>");
    }
    out = make_tracked<io::buffer>();
    {
        csv::writer w{io::writer(out)};
        w.write({string("x"), string("y")});
        ASSERT_TRUE(flush_now(w));
        EXPECT_EQ(str(out->text()), "x,y\n");
        w.write({string("1"), string("2")});
        ASSERT_TRUE(flush_in_task(w));
        EXPECT_EQ(str(out->text()), "x,y\n1,2\n");
    }
    MinWriter mine;
    EXPECT_TRUE(flush_now(mine) && flush_in_task(mine));
    EXPECT_EQ(mine.flushed, 2);
}

// set then build, push_back of what was built then build: a node of one
// member, then a node holding it
TEST(EncodingFamilies_Tests, EveryOperationOfBuilderOnEveryMember) {
    json::builder jb;
    EXPECT_EQ(builder_ops(jb), json::array({json::object({{"k", "v"}})}));
    EXPECT_EQ(jb.build(), json::array({}));   // left empty

    xml::builder xb(string("root"));
    xml built = builder_ops(xb);
    EXPECT_EQ(str(built.name()), "root");
    ASSERT_EQ(built.children().size(), 1u);
    EXPECT_EQ(str(built.children()[0].name()), "root");
    EXPECT_EQ(str(built.children()[0].attribute(string("k"), string("-"))), "v");
    EXPECT_FALSE(built.attribute(string("k")));   // the builder was left empty after the first build

    MinBuilder mine;
    EXPECT_EQ(builder_ops(mine), 2);
}

// --- the documents through the family's form (MIXINS §9) ---

namespace {
    // A tree of the program's: a map of string values, only the contract
    class MinTree {
    public:
        using families = sgcl::families<ef::document>;

        MinTree() = default;
        explicit MinTree(string text) : _text(std::move(text)), _kind(encoding::value_kind::string) {}
        MinTree(const string& key, const string& value) : _kind(encoding::value_kind::map), _key(key) {
            _members.push_back(MinTree(value));
        }

        encoding::value_kind value_kind() const noexcept { return _kind; }
        string as_string() const { return _kind == encoding::value_kind::map ? string("{map}") : _text; }
        size_t size() const noexcept { return _members.size(); }
        MinTree operator[](const string& key) const { return key == _key && !_members.empty() ? _members[0] : MinTree(); }
        MinTree operator[](size_t i) const { return i < _members.size() ? _members[i] : MinTree(); }
        bool contains(const string& key) const noexcept { return key == _key && !_members.empty(); }
        slice<const MinTree> elements() const noexcept { return {}; }

    private:
        string _text;
        encoding::value_kind _kind = encoding::value_kind::null;
        string _key;
        vector<MinTree> _members;
    };

    // What a function over any document reads: every operation of the
    // contract, by name, on the full class
    struct DocumentResult {
        encoding::value_kind kind;
        std::string text;            // of the member "a"
        encoding::value_kind member;
        size_t size;
        bool has, lacks;
        size_t elements;
        std::string by_index;
    };

    DocumentResult document_ops_of(const req::declares<ef::document> auto& d) {
        DocumentResult r;
        r.kind = d.value_kind();
        r.text = std::string(d[string("a")].as_string().as_string_view());
        r.member = d[string("a")].value_kind();
        r.size = d.size();
        r.has = d.contains(string("a"));
        r.lacks = d.contains(string("zz"));
        r.elements = d.elements().size();
        r.by_index = std::string(d[size_t(0)].as_string().as_string_view());
        return r;
    }

    // The provider's operations through the same form, on a library member
    template<class D>
    requires req::declares<D, ef::document>
    std::string provided_of(const D& d) {
        const auto& a = d[string("a")];
        return std::to_string(a.as_int(-1)) + "," + std::to_string(a.is_int()) + "," + std::to_string(a.as_bool(false)) + ","
             + std::string((a.is_string() ? a.as_string() : string("?")).as_string_view()) + "," + std::to_string(d.empty());
    }
}

static_assert(declares<MinTree, ef::document> && declares<MinTree, sgcl::family::text>);

// {"a": "8080"} in every member and in the program's tree, through the
// family's form: the kinds, the text, a member by key and by position
TEST(EncodingFamilies_Tests, EveryOperationOfDocumentOnEveryMember) {
    auto check = [](const auto& d, const char* by_index) {
        DocumentResult r = document_ops_of(d);
        EXPECT_EQ(r.kind, encoding::value_kind::map);
        EXPECT_EQ(r.text, "8080");
        EXPECT_EQ(r.member, encoding::value_kind::string);
        EXPECT_EQ(r.size, 1u);
        EXPECT_TRUE(r.has);
        EXPECT_FALSE(r.lacks);
        EXPECT_EQ(r.elements, 0u);
        EXPECT_EQ(r.by_index, by_index);
    };
    const json j = value_of(json::parse(string(R"({"a": "8080"})")));
    const toml t = value_of(toml::parse(string("a = \"8080\"\n")));
    const yaml y = value_of(yaml::parse(string("a: \"8080\"\n")));
    const cbor c = cbor::map({{cbor(string("a")), cbor(string("8080"))}});
    const plist p = plist::dictionary({{"a", plist(string("8080"))}});
    // an element asked of a map: null (json, yaml, cbor) or the empty table or dictionary
    check(j, "");
    check(t, "");
    check(y, "");
    check(c, "");
    check(p, str(plist().as_string()).c_str());   // the empty dictionary's to_xml()
    check(MinTree(string("a"), string("8080")), "8080");
    for (const std::string& s : {provided_of(j), provided_of(t), provided_of(y), provided_of(c), provided_of(p)}) {
        // "8080" converts to 8080 and to true, and is no int (DESIGN 857)
        EXPECT_EQ(s, "8080,0,1,8080,0");
    }
    // a document is text wherever text is kept: its as_string()
    EXPECT_EQ(str(string(j["a"])), "8080");
    EXPECT_EQ(str(string(MinTree(string("x")))), "x");
}
