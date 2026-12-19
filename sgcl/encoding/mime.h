//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/array.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Media types (MIME types): their text read and written (RFC 2045 §5.1
// with RFC 2231's parameters), the type of a file by its extension and back,
// the type of bytes by their first bytes (WHATWG MIME Sniffing §7.1, as Go's
// http.DetectContentType answers), and data: URLs (RFC 2397, read as WHATWG
// Fetch §4.5 reads them). What net's file server, its forms and its
// requests, and a mail's attachments use.
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct MimeData;
        struct MimeAccess;
        struct DataUrlData;
    }

    // A media type, "text/html; charset=utf-8": its type, its subtype and
    // its parameters. Immutable, one word shared by copying; the type, the
    // subtype and the names of the parameters lower-cased, the values as
    // they were decoded (quotes and RFC 2231's percent forms taken off).
    class mime {
    public:
        using error = encoding::error;

        // A parameter: its name, lower-cased, and its value
        struct parameter {
            string name;
            string value;
        };

        // No type: empty() is true, to_string() is ""
        SGCL_API mime() noexcept;

        // parse's value, or bad_expected_access<encoding::error>
        SGCL_API explicit mime(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit mime(const char (&text)[N])
        : mime(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        mime(std::nullptr_t) = delete;

        // RFC 2045 §5.1: type "/" subtype *(";" name "=" value), white
        // space around each part; a value a token or a quoted-string (a
        // backslash quotes the character after it); RFC 2231's
        // continuations (name*0, name*1) and charset'language'%XX values of
        // UTF-8 and US-ASCII (one of another charset is left out, as Go
        // leaves it), the extended form winning over a plain one of the
        // same name. errc::syntax at the place, errc::duplicate_key for a
        // parameter named twice
        SGCL_API static expected<mime, error> parse(string_view text) noexcept;

        // The "type/subtype" of a Content-Type, lower-cased: the text
        // before the first ';', white space trimmed, nothing checked — what
        // a server compares a header with
        SGCL_API static string essence_of(string_view content_type) noexcept;

        // The type of a file by its name or by its extension (".html",
        // "photo.JPG", "a/b.tar.gz"): the extension after the last '.' of
        // the last component, in any case, looked up in the table built in
        // (Go's built-in types and the common types of the web; text types
        // with "; charset=utf-8"); "" when it is not there, or the name has
        // no extension
        SGCL_API static string type_by_extension(string_view name) noexcept;

        // The extensions of a type in the table (its parameters and case
        // ignored), each with its dot, sorted: {".jpeg", ".jpg"}
        SGCL_API static vector<string> extensions_by_type(string_view type) noexcept;

        // The type of the bytes by their first 512 (WHATWG MIME Sniffing
        // §7.1, scriptable types included): HTML, XML, PDF, PostScript, the
        // byte order marks, images, audio and video, fonts, archives, wasm;
        // then text ("text/plain; charset=utf-8") when no byte is binary,
        // or "application/octet-stream". The text as Go's
        // http.DetectContentType writes it
        static string sniff(span<const byte> data) noexcept;

        // The bytes of a text, read where they lie (a string, a text slice,
        // a std::string, a literal, a std::string_view: RULES 4 "Text in");
        // no text converts to a span of bytes, nor bytes to a view, so the
        // two forms never tie
        static string sniff(string_view data) noexcept;

        SGCL_API string type() const noexcept;
        SGCL_API string subtype() const noexcept;

        // type/subtype: "text/html"
        SGCL_API string essence() const noexcept;

        SGCL_API slice<const parameter> params() const noexcept;

        // A parameter's value (its name in any case)
        SGCL_API optional<string> param(string_view name) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        optional<string> param(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API bool empty() const noexcept;

        // New types: the parameter set (in its place, or added at the end),
        // and left out. invalid_argument for a name that is not a token
        SGCL_API mime with_param(string_view name, const string& value) const;
        SGCL_API mime without_param(string_view name) const noexcept;
        mime without_param(std::same_as<std::nullptr_t> auto) const = delete;

        // The text: type/subtype and "; name=value" for each parameter in
        // its order, a value that is not a token quoted (\" and \\), one
        // with a character past ASCII as RFC 2231's name*=utf-8''%XX
        SGCL_API string to_string() const noexcept;

        // The same type and subtype, and the same parameters with the same
        // values in any order
        friend bool operator==(const mime& a, const mime& b) noexcept;

    private:
        friend struct detail::MimeAccess;

        tracked_ptr<const detail::MimeData> _data;
    };

    // A data: URL (RFC 2397): its media type and its bytes. Read as WHATWG
    // Fetch reads one: the fragment dropped, white space around trimmed,
    // the bytes percent-decoded and then, after ";base64", decoded by the
    // forgiving base64 (white space ignored, the padding optional); a URL
    // that names no type, or one that does not read, is
    // text/plain;charset=US-ASCII. Immutable, one word shared by copying.
    class data_url {
    public:
        using error = encoding::error;

        // text/plain;charset=US-ASCII and no bytes
        SGCL_API data_url() noexcept;

        SGCL_API data_url(const mime& type, span<const byte> bytes) noexcept;

        // The characters of the text as the bytes, read where they lie (a
        // string, a text slice, a std::string, a literal, a
        // std::string_view); the text and the bytes forms never tie
        SGCL_API data_url(const mime& type, string_view text) noexcept;

        // parse's value, or bad_expected_access<encoding::error>
        SGCL_API explicit data_url(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit data_url(const char (&text)[N])
        : data_url(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        data_url(std::nullptr_t) = delete;

        // errc::syntax for a text that is not data: or has no ',';
        // errc::invalid_character for base64 that does not decode
        SGCL_API static expected<data_url, error> parse(string_view text) noexcept;

        SGCL_API mime type() const noexcept;
        SGCL_API slice<const byte> bytes() const noexcept;

        // The bytes as text
        SGCL_API string text() const noexcept;

        // data:<type>;base64,<the bytes in base64>: the type without white
        // space, a value that is not a token percent-encoded
        SGCL_API string to_string() const noexcept;

    private:
        tracked_ptr<const detail::DataUrlData> _data;
    };

    namespace detail {
        struct MimeData;   // src/encoding/mime_state.h (the library's alone)

        struct DataUrlData;   // src/encoding/mime_state.h (the library's alone)

        // RFC 2045's token: a printable ASCII character but the tspecials
        // ()<>@,;:\"/[]?= and the space
        struct MimeTokenTable {
            bool v[256] = {};

            constexpr MimeTokenTable() noexcept {
                for (int c = 0x21; c < 0x7F; ++c) {
                    v[c] = true;
                }
                for (char c : std::string_view("()<>@,;:\\\"/[]?=")) {
                    v[uint8_t(c)] = false;
                }
            }
        };

        inline constexpr MimeTokenTable MimeToken{};

        SGCL_INLINE_HOT bool mime_token_char(char c) noexcept {
            return MimeToken.v[uint8_t(c)];
        }

        SGCL_API bool mime_is_token(std::string_view s) noexcept;

        SGCL_INLINE_HOT char mime_lower(char c) noexcept {
            return char(c + ((c >= 'A' && c <= 'Z') << 5));
        }

        SGCL_API std::string mime_lowered(std::string_view s);

        SGCL_API bool mime_iequal(std::string_view a, std::string_view b) noexcept;

        SGCL_INLINE_HOT bool mime_space(char c) noexcept {
            return c == ' ' || c == '\t';
        }

        SGCL_INLINE_HOT int mime_hex(char c) noexcept {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            c = mime_lower(c);
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            return -1;
        }

        struct MimeAccess {
            SGCL_API static mime make(string type, string subtype, vector<mime::parameter> params) noexcept;

            static const MimeData& data(const mime& m) noexcept {
                return *m._data;
            }
        };

        // The reading of a media type: the place and the words of a failure
        struct MimeParse {
            errc code = errc::syntax;
            size_t at = 0;
            std::string why;

            SGCL_API bool fail(errc c, size_t place, const char* words);

            SGCL_API bool fail(errc c, size_t place) noexcept;
        };

        // A piece of a parameter before RFC 2231 joins them: name*N[*]
        struct MimePiece {
            std::string name;
            int section = -1;        // -1: not a continuation
            bool extended = false;   // name* or name*N*: charset'language'%XX
            bool taken = false;      // the piece that carries its name's joined value out
            std::string value;
            size_t at = 0;           // the offset of its name: each piece's own, in the text's order
        };

        // Pieces in the order the joining reads them: by name, a name's plain
        // value, its extended one, then its sections from 0, each plain before
        // extended; the same piece twice in the text's order
        SGCL_API bool mime_piece_before(const MimePiece& a, const MimePiece& b) noexcept;

        // Of the pieces in that order, the first in the text that makes a
        // parameter two values, or none: the same piece again with another
        // value, or a section given both plain and extended (the later of
        // the two). The same piece with the same value is taken once, as Go
        // takes it.
        SGCL_API const MimePiece* mime_named_twice(const std::vector<MimePiece>& sorted) noexcept;

        // The percent forms of an extended value decoded; false for a %
        // without two hexadecimal digits
        SGCL_API bool mime_percent_decode(std::string_view s, std::string& out);

        // An extended value's charset'language'text decoded: UTF-8 and
        // US-ASCII; nullopt for another charset or a malformed one
        SGCL_API optional<std::string> mime_extended(std::string_view v);

        // The parameters of a media type read from s at i into their pieces,
        // in the text's order; false with the place and the words
        SGCL_API bool mime_read_pieces(std::string_view s, size_t i, std::vector<MimePiece>& pieces, MimeParse& e);

        // The text of a media type read: the type, the subtype and the
        // parameters joined; false with the place and the words
        SGCL_API bool mime_read(std::string_view s, std::string& type, std::string& subtype,
                              std::vector<pair<std::string, std::string>>& params, MimeParse& e);

        // A value written: a token as it is, past ASCII as RFC 2231's
        // extended form, else quoted
        SGCL_API void mime_write_param(std::string& out, std::string_view name, std::string_view value, const char* separator, bool in_url = false);

        // The table of extensions, sorted by them (extensions_by_type
        // answers in their order); the types of Go's built-in table as Go writes them, and the common
        // types of the web (IANA's names)
        struct MimeExtension {
            std::string_view ext;
            const char* type;
        };

        inline constexpr MimeExtension MimeExtensions[] = {
            {"3gp", "video/3gpp"},
            {"7z", "application/x-7z-compressed"},
            {"aac", "audio/aac"},
            {"apng", "image/apng"},
            {"atom", "application/atom+xml"},
            {"avi", "video/x-msvideo"},
            {"avif", "image/avif"},
            {"bmp", "image/bmp"},
            {"bz2", "application/x-bzip2"},
            {"cbor", "application/cbor"},
            {"cjs", "text/javascript; charset=utf-8"},
            {"css", "text/css; charset=utf-8"},
            {"csv", "text/csv; charset=utf-8"},
            {"doc", "application/msword"},
            {"docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
            {"eml", "message/rfc822"},
            {"eot", "application/vnd.ms-fontobject"},
            {"eps", "application/postscript"},
            {"epub", "application/epub+zip"},
            {"flac", "audio/flac"},
            {"gif", "image/gif"},
            {"glb", "model/gltf-binary"},
            {"gltf", "model/gltf+json"},
            {"gz", "application/gzip"},
            {"heic", "image/heic"},
            {"heif", "image/heif"},
            {"htm", "text/html; charset=utf-8"},
            {"html", "text/html; charset=utf-8"},
            {"ico", "image/vnd.microsoft.icon"},
            {"ics", "text/calendar; charset=utf-8"},
            {"jar", "application/java-archive"},
            {"jpeg", "image/jpeg"},
            {"jpg", "image/jpeg"},
            {"js", "text/javascript; charset=utf-8"},
            {"json", "application/json"},
            {"jsonld", "application/ld+json"},
            {"jxl", "image/jxl"},
            {"m4a", "audio/mp4"},
            {"m4v", "video/mp4"},
            {"md", "text/markdown; charset=utf-8"},
            {"mid", "audio/midi"},
            {"midi", "audio/midi"},
            {"mjs", "text/javascript; charset=utf-8"},
            {"mkv", "video/x-matroska"},
            {"mov", "video/quicktime"},
            {"mp3", "audio/mpeg"},
            {"mp4", "video/mp4"},
            {"mpeg", "video/mpeg"},
            {"mpg", "video/mpeg"},
            {"odp", "application/vnd.oasis.opendocument.presentation"},
            {"ods", "application/vnd.oasis.opendocument.spreadsheet"},
            {"odt", "application/vnd.oasis.opendocument.text"},
            {"oga", "audio/ogg"},
            {"ogg", "audio/ogg"},
            {"ogv", "video/ogg"},
            {"opus", "audio/opus"},
            {"otf", "font/otf"},
            {"pdf", "application/pdf"},
            {"png", "image/png"},
            {"ppt", "application/vnd.ms-powerpoint"},
            {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
            {"ps", "application/postscript"},
            {"rar", "application/vnd.rar"},
            {"rss", "application/rss+xml"},
            {"rtf", "application/rtf"},
            {"sh", "application/x-sh"},
            {"svg", "image/svg+xml"},
            {"tar", "application/x-tar"},
            {"tif", "image/tiff"},
            {"tiff", "image/tiff"},
            {"toml", "application/toml"},
            {"ts", "video/mp2t"},
            {"ttc", "font/collection"},
            {"ttf", "font/ttf"},
            {"txt", "text/plain; charset=utf-8"},
            {"vcf", "text/vcard; charset=utf-8"},
            {"wasm", "application/wasm"},
            {"wav", "audio/wav"},
            {"weba", "audio/webm"},
            {"webm", "video/webm"},
            {"webmanifest", "application/manifest+json"},
            {"webp", "image/webp"},
            {"woff", "font/woff"},
            {"woff2", "font/woff2"},
            {"xhtml", "application/xhtml+xml"},
            {"xls", "application/vnd.ms-excel"},
            {"xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
            {"xml", "text/xml; charset=utf-8"},
            {"xz", "application/x-xz"},
            {"yaml", "application/yaml"},
            {"yml", "application/yaml"},
            {"zip", "application/zip"},
            {"zst", "application/zstd"},
        };

        inline constexpr bool mime_extensions_sorted() noexcept {
            for (size_t i = 1; i < std::size(MimeExtensions); ++i) {
                if (!(MimeExtensions[i - 1].ext < MimeExtensions[i].ext)) {
                    return false;
                }
            }
            return true;
        }

        static_assert(mime_extensions_sorted(), "the table of extensions is sorted");

        // The hash of an extension, lower-cased already (FNV-1a)
        SGCL_INLINE_HOT constexpr uint32_t mime_extension_hash(std::string_view e) noexcept {
            uint32_t h = 2166136261u;
            for (char c : e) {
                h = (h ^ uint8_t(c)) * 16777619u;
            }
            return h;
        }

        // The table by the hash of the extension, open addressing, made at
        // compile time: a lookup is one hash and, nearly always, one
        // comparison
        struct MimeExtensionIndex {
            static constexpr size_t Slots = 256;
            uint8_t slot[Slots] = {};   // 1 + the index in MimeExtensions, 0 for none

            constexpr MimeExtensionIndex() noexcept {
                for (size_t i = 0; i < std::size(MimeExtensions); ++i) {
                    size_t h = mime_extension_hash(MimeExtensions[i].ext) & (Slots - 1);
                    while (slot[h]) {
                        h = (h + 1) & (Slots - 1);
                    }
                    slot[h] = uint8_t(i + 1);
                }
            }
        };

        inline constexpr MimeExtensionIndex MimeIndex{};
        static_assert(std::size(MimeExtensions) < MimeExtensionIndex::Slots / 2, "the index of extensions is half empty");

        // The type of an extension (without its dot, any case), nullptr
        // when the table has none
        SGCL_API const char* mime_type_of_extension(std::string_view e) noexcept;

        // The extension of a file's name: after the last '.' of its last
        // component (empty when there is none)
        SGCL_API std::string_view mime_extension_of(std::string_view name) noexcept;

        // --- sniffing (WHATWG MIME Sniffing §7.1) ---

        // A pattern with its mask: data[i] & mask[i] == pattern[i]
        SGCL_INLINE_HOT bool sniff_masked(std::string_view d, size_t at, std::string_view pattern, std::string_view mask) noexcept {
            if (d.size() < at + pattern.size()) {
                return false;
            }
            bool ok = true;
            for (size_t i = 0; i < pattern.size(); ++i) {
                ok &= (uint8_t(d[at + i]) & uint8_t(mask[i])) == uint8_t(pattern[i]);
            }
            return ok;
        }

        SGCL_INLINE_HOT bool sniff_exact(std::string_view d, size_t at, std::string_view pattern) noexcept {
            return d.size() >= at + pattern.size() && d.substr(at, pattern.size()) == pattern;
        }

        // The white space the HTML and XML patterns skip: TAB LF FF CR SP
        SGCL_INLINE_HOT bool sniff_space(uint8_t c) noexcept {
            return c == 0x09 || c == 0x0A || c == 0x0C || c == 0x0D || c == 0x20;
        }

        // An HTML pattern after the leading white space, letters in any case,
        // followed by a tag-terminating byte (a space or '>')
        SGCL_API bool sniff_html(std::string_view d, size_t at, std::string_view upper) noexcept;

        // The signature of MP4 (§6.2.1): an ftyp box whose brand or one of
        // whose compatible brands starts with "mp4"
        SGCL_API bool sniff_mp4(std::string_view d) noexcept;

        // The signature of WebM (§6.2.2): an EBML header whose DocType
        // element, within its first 38 bytes, is "webm"
        SGCL_API bool sniff_webm(std::string_view d) noexcept;

        SGCL_API const char* sniff_type(std::string_view d) noexcept;

        // The strings of the tables, made once a thread: a lookup that
        // answers with one of them copies a word, where making the string
        // again was a managed allocation each time
        struct MimeStrings {
            static constexpr size_t Slots = 256;
            const char* keys[Slots] = {};
            array<string, Slots> values;
        };

        SGCL_API string mime_interned(const char* literal) noexcept;

        // ASCII white space of WHATWG: TAB LF FF CR SP
        SGCL_INLINE_HOT bool url_space(char c) noexcept {
            return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
        }

        SGCL_API std::string_view url_trim(std::string_view s) noexcept;
    }

    // --- mime ---

    inline string mime::sniff(span<const byte> data) noexcept {
        return detail::mime_interned(detail::sniff_type(std::string_view(reinterpret_cast<const char*>(data.data()), data.size())));
    }

    inline string mime::sniff(string_view data) noexcept {
        return detail::mime_interned(detail::sniff_type(data));
    }

    SGCL_API bool operator==(const mime& a, const mime& b) noexcept;

    // --- data_url ---

    inline data_url::data_url() noexcept
    : data_url(mime(string("text/plain;charset=US-ASCII")), span<const byte>()) {
    }

    inline data_url::data_url(const mime& type, string_view text) noexcept
    : data_url(type, span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())) {
    }

    namespace detail {
        // A data: URL read: its type's text and its bytes; false with the
        // error. The type's text is read by mime::parse (a failure there is
        // text/plain;charset=US-ASCII)
        SGCL_API bool data_url_read(std::string_view s, std::string& type_text, vector<byte>& bytes, error& failed);

    }

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::mime) == 8);
    static_assert(alignof(sgcl::encoding::mime) == 8);
    static_assert(sizeof(sgcl::encoding::data_url) == 8);
    static_assert(alignof(sgcl::encoding::data_url) == 8);
}
#endif
// ABI layout end
