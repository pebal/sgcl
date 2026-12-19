//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/field_map.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/format.h>
#include <sgcl/txt/percent.h>

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        using namespace sgcl::detail;
        struct UrlAccess;
    }

    class url;

    // application/x-www-form-urlencoded (the WHATWG URL Standard, §5): a
    // list of name and value pairs in their order, a name as often as it
    // comes, as the query of a URL and the body of an HTML form carry them.
    // Go's url.Values, JavaScript's URLSearchParams.
    //
    // parse reads every text as pairs: a '+' is a space, an escape that is
    // not %XX stays as it is written, bytes that are not UTF-8 after the
    // unescaping become U+FFFD, all as the standard says. to_string writes
    // a space as '+' and escapes everything but the letters, the digits
    // and * - . _ A lookup by name walks the list, as in the standard: a
    // query is a handful of pairs, and there is no hash to be steered by
    // the sender.
    //
    // The URL's limit is kept (UrlMaxSize, 512 MiB): parse and first
    // refuse a text past it, and the length of to_string is tracked, so
    // that parse, add and set refuse pairs that would be written past it,
    // net::errc::invalid_url. to_string then never passes it, and nothing
    // here throws. The one way past it is url::query_params: a URL's query
    // is within the limit, and its pairs, written by the form's rules,
    // take at most three times it ('/' escaped), still far below the 4 GiB
    // of a string; add and set refuse to grow those further.
    class query_params
    : public mixin::field_map<query_params> {
    public:
        using families = sgcl::families<net::family::field_map>;

        query_params() noexcept = default;
        query_params(const query_params&) = default;
        query_params& operator=(const query_params&) = default;

        // A list moved from is empty, the length of its writing with it
        SGCL_INLINE_HOT query_params(query_params&& other) noexcept
        : _pairs(std::move(other._pairs))
        , _size(std::exchange(other._size, 0)) {
        }

        SGCL_INLINE_HOT query_params& operator=(query_params&& other) noexcept {
            if (this != &other) {
                _pairs = std::move(other._pairs);
                _size = std::exchange(other._size, 0);
            }
            return *this;
        }

        // "a=1&b=2&a=3"; a leading '?' is taken off first, as
        // URLSearchParams does; invalid_url past the limit
        static expected<query_params, io::error> parse(string_view text) noexcept;

        // What parse(text)->get(name) gives, found in the text: the pairs
        // walked as parse walks them, a name compared as it stands when it
        // has nothing to decode, and only the value found decoded, so that
        // one value costs one string (a request's query(name) parsed every
        // pair of the query into two strings a call). invalid_url for a
        // text past the limit; the pairs are not written, so their length
        // is not looked at
        static expected<string, io::error> first(string_view text, string_view name) noexcept;

        // The same for a literal in the program (DESIGN 234): parse's
        // value, or bad_expected_access<io::error> with parse's message;
        // parse stays for text from outside
        SGCL_INLINE_HOT explicit query_params(string_view text)
        : query_params(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit query_params(const char (&text)[N])
        : query_params(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        query_params(std::nullptr_t) = delete;

        // The first value of the name, or "" when there is none
        // (contains() tells the two apart)
        SGCL_API string get(string_view name) const noexcept;

        // Every value of the name, in their order
        SGCL_API vector<string> get_all(string_view name) const noexcept;

        SGCL_API bool contains(string_view name) const noexcept;

        // A pair at the end; invalid_url, the list as it was, when the
        // pairs would be written past the limit
        expected<void, io::error> add(const string& name, const string& value) noexcept;

        // The first pair of the name takes the value and the others of
        // the name go; a pair at the end when there was none. invalid_url,
        // the list as it was, when the pairs would be written past the limit
        SGCL_API expected<void, io::error> set(const string& name, const string& value) noexcept;

        // Every pair of the name
        SGCL_API query_params& erase(string_view name) noexcept;

        // empty(): mixin::field_map
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _pairs.size();
        }

        // The pairs, (name, value), in their order
        SGCL_INLINE_HOT auto begin() const noexcept {
            return _pairs.begin();
        }

        SGCL_INLINE_HOT auto end() const noexcept {
            return _pairs.end();
        }

        // "a=1&b=x+y"; "" for no pairs. Written once into a string of
        // the length tracked
        SGCL_API string to_string() const noexcept;

        SGCL_API bool operator==(const query_params& other) const noexcept;

    private:
        friend class url;
        friend struct detail::UrlAccess;

        // The pairs of a text, and the length of their writing, without
        // the limit: parse checks it, url::query_params need not
        SGCL_API static query_params _parse(std::string_view text) noexcept;

        // first without the limit: what a request's query(name) calls on
        // its URL's query, which is within it, so that the request pays
        // nothing for the refusal it cannot meet
        SGCL_API static string _first(std::string_view text, std::string_view name) noexcept;

        vector<pair<string, string>> _pairs;
        size_t _size = 0;   // the length of to_string()
    };

    namespace detail {
        // The longest URL text the module reads and the longest URL it
        // makes: 512 MiB. A text past it as the parser reads it (url_input:
        // tabs and newlines gone, a byte that is not UTF-8 the three of
        // U+FFFD), or one whose URL would pass it (a byte escaped written
        // as three), is invalid_url. The parser writes a byte as three at
        // most and the URL is measured before its string is made: three
        // times the limit stays below the 4 GiB of a string, so that the
        // parser, a reference against a base and the setters that can
        // refuse never throw length_error. A real URL is far shorter:
        // browsers stop near 2 MB.
        inline constexpr size_t UrlMaxSize = size_t(512) << 20;

        // The longest host IDNA is given, decoded: 1 MiB. IDNA alone can
        // grow a text past three times: a code point maps to at most 18
        // (U+FDFA) and each of those case-folds to at most 3, form C
        // grows a text at most 3 times, and Punycode writes a code point
        // above ASCII in at most 11 characters (its delta is below 2^32
        // and each digit but the last takes a tenth of it at least), with
        // "xn--" and '-' once a label: under 1800 characters a byte, so
        // that a host of 1 MiB makes under 2 GiB. A host the DNS takes is
        // at most 253 bytes.
        inline constexpr size_t UrlMaxIdnaSize = size_t(1) << 20;

        // The URL record of the standard (§4.1), as the parser builds it:
        // plain buffers, which a url is serialized from once. A path that
        // is a list is kept as its serialization ("/a/b", a '/' before
        // each segment), since a segment never holds a '/': the parser
        // splits on it and escapes nothing into one.
        enum class HostKind : uint8_t {
            none,      // null: "mailto:x", "sc:/x"
            empty,     // "file:///x", "sc:///x"
            domain,
            ipv4,
            ipv6,      // written with its brackets
            opaque     // the host of a scheme that is not special
        };

        // The userinfo of a record zeroed where it lies (its blocks freed
        // later hold none): the record's destructor, a credential replaced
        SGCL_API void url_wipe(std::string& s) noexcept;

        struct UrlRecord {
            std::string scheme;
            std::string username;
            std::string password;
            std::string host;
            HostKind host_kind = HostKind::none;
            int32_t port = -1;                 // -1: null
            bool opaque_path = false;
            std::string path;
            bool has_query = false;
            std::string query;
            bool has_fragment = false;
            std::string fragment;

            UrlRecord() = default;
            UrlRecord(const UrlRecord&) = default;
            UrlRecord(UrlRecord&&) = default;
            UrlRecord& operator=(const UrlRecord&) = default;
            UrlRecord& operator=(UrlRecord&&) = default;

            // The userinfo, a password or a token (nats's user alone),
            // zeroed before its blocks go (RULES 3.17, DESIGN 1033): a
            // record without one pays two tests
            SGCL_INLINE_HOT ~UrlRecord() {
                if (!username.empty() || !password.empty()) {
                    url_wipe(username);
                    url_wipe(password);
                }
            }

            SGCL_INLINE_HOT bool includes_credentials() const noexcept {
                return !username.empty() || !password.empty();
            }

            // "cannot have a username/password/port"
            SGCL_INLINE_HOT bool cannot_have_credentials() const noexcept {
                return host_kind == HostKind::none || host_kind == HostKind::empty || scheme == "file";
            }

            SGCL_INLINE_HOT size_t segments() const noexcept {
                return size_t(std::count(path.begin(), path.end(), '/'));
            }

            SGCL_INLINE_HOT std::string_view first_segment() const noexcept {
                std::string_view p(path);
                if (p.empty()) {
                    return p;
                }
                auto end = p.find('/', 1);
                return p.substr(1, end == std::string_view::npos ? std::string_view::npos : end - 1);
            }
        };

        enum class UrlState : uint8_t {
            scheme_start, scheme, no_scheme, special_relative_or_authority,
            path_or_authority, relative, relative_slash, special_authority_slashes,
            special_authority_ignore_slashes, authority, host, hostname, port, file,
            file_slash, file_host, path_start, path, opaque_path, query, fragment
        };

        // How a run of the parser ended: a URL, a failure, or (a setter's
        // state override) a value the standard declines to apply
        enum class UrlStep : uint8_t {
            ok,
            failure,
            refused
        };

        // How the one-pass path of url::_parse_common ended: the URL
        // written, the text left to the parser, or a URL past UrlMaxSize,
        // which the parser would make as well
        enum class UrlOnePass : uint8_t {
            done,
            parser,
            too_long
        };

        SGCL_INLINE_HOT bool url_special(std::string_view scheme) noexcept {
            return scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss"
                || scheme == "ftp" || scheme == "file";
        }

        // The default port of a special scheme, -1 for none (file, and
        // every scheme that is not special)
        SGCL_INLINE_HOT int32_t url_default_port(std::string_view scheme) noexcept {
            if (scheme == "http" || scheme == "ws") {
                return 80;
            }
            if (scheme == "https" || scheme == "wss") {
                return 443;
            }
            if (scheme == "ftp") {
                return 21;
            }
            return -1;
        }

        SGCL_INLINE_HOT bool url_alpha(int c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        }

        SGCL_INLINE_HOT bool url_digit(int c) noexcept {
            return c >= '0' && c <= '9';
        }

        SGCL_INLINE_HOT int url_hex(int c) noexcept {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        }

        SGCL_INLINE_HOT char url_lower(int c) noexcept {
            return char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        }

        // A byte kept as it is when the set holds it, %XX otherwise; the
        // UTF-8 percent-encoding of a code point is that of its bytes,
        // each over 0x7F and so always escaped
        SGCL_API void url_escape(std::string& out, char c, const txt::percent_set& keep) noexcept;

        SGCL_API void url_escape(std::string& out, std::string_view s, const txt::percent_set& keep) noexcept;

        // The standard's percent-decode: %XX to its byte, any other '%'
        // left as it is
        SGCL_API std::string url_unescape(std::string_view s) noexcept;

        // UTF-8 decode without BOM (the Encoding Standard): a sequence
        // broken off, an overlong form, a surrogate and a value past
        // U+10FFFF each become one U+FFFD for the longest start of a valid
        // sequence (the "maximal subpart"), the byte that broke it read
        // again as the start of the next
        SGCL_API void url_utf8(std::string_view s, std::string& out) noexcept;

        SGCL_API bool url_utf8_valid(std::string_view s) noexcept;

        // A Windows drive letter: "c:" or "c|"; normalized: "c:"
        SGCL_INLINE_HOT bool url_drive_letter(std::string_view s) noexcept {
            return s.size() == 2 && url_alpha(uint8_t(s[0])) && (s[1] == ':' || s[1] == '|');
        }

        SGCL_INLINE_HOT bool url_normalized_drive_letter(std::string_view s) noexcept {
            return s.size() == 2 && url_alpha(uint8_t(s[0])) && s[1] == ':';
        }

        SGCL_INLINE_HOT bool url_starts_with_drive_letter(std::string_view s) noexcept {
            if (s.size() < 2 || !url_drive_letter(s.substr(0, 2))) {
                return false;
            }
            return s.size() == 2 || s[2] == '/' || s[2] == '\\' || s[2] == '?' || s[2] == '#';
        }

        SGCL_API bool url_ascii_iequal(std::string_view a, std::string_view b) noexcept;

        SGCL_INLINE_HOT bool url_single_dot(std::string_view s) noexcept {
            return s == "." || url_ascii_iequal(s, "%2e");
        }

        SGCL_INLINE_HOT bool url_double_dot(std::string_view s) noexcept {
            return s == ".." || url_ascii_iequal(s, ".%2e") || url_ascii_iequal(s, "%2e.")
                || url_ascii_iequal(s, "%2e%2e");
        }

        // The escape sets of the standard (§1.3) as the sets of what is
        // kept, which is how txt/percent.h writes them
        struct UrlSets {
            static constexpr const txt::percent_set& c0 = txt::percent::whatwg::c0;
            static constexpr const txt::percent_set& fragment = txt::percent::whatwg::fragment;
            static constexpr const txt::percent_set& query = txt::percent::whatwg::query;
            static constexpr const txt::percent_set& special_query = txt::percent::whatwg::special_query;
            static constexpr const txt::percent_set& path = txt::percent::whatwg::path;
            static constexpr const txt::percent_set& userinfo = txt::percent::whatwg::userinfo;
            static constexpr const txt::percent_set& form = txt::percent::whatwg::form_urlencoded;
        };

        // A forbidden host code point: NUL, tab, LF, CR, space # / : < > ? @ [ \ ] ^ |;
        // a forbidden domain code point: those, the C0 controls, % and DEL.
        // Tables, so that a loop over a host reads one byte each and has no
        // branch
        struct UrlForbidden {
            bool host[256] = {};
            bool domain[256] = {};

            constexpr UrlForbidden() noexcept {
                for (char c : std::string_view("\0\t\n\r #/:<>?@[\\]^|", 17)) {
                    host[uint8_t(c)] = domain[uint8_t(c)] = true;
                }
                for (int c = 0; c <= 0x1F; ++c) {
                    domain[c] = true;
                }
                domain['%'] = domain[0x7F] = true;
            }
        };

        inline constexpr UrlForbidden url_forbidden{};

        // What a byte is to the one-pass parser of url::_parse_common, one
        // load a byte: a letter; the end of an authority or a path segment
        // (/ ? #); a byte it leaves to the parser (\\); '@'; a byte a host
        // name cannot hold as it is (a forbidden domain code point, '%',
        // above ASCII); a byte a path segment, a special query or a
        // fragment keeps as it is and that does not end it; and the byte
        // lowered
        struct UrlBytes {
            enum : uint8_t {
                Letter = 1,
                AuthorityEnd = 2,
                Backslash = 4,
                At = 8,
                NotHost = 16,
                InSegment = 32,
                InQuery = 64,
                InFragment = 128
            };
            uint8_t kind[256] = {};
            char lower[256] = {};

            constexpr UrlBytes() noexcept {
                for (int c = 0; c < 256; ++c) {
                    lower[c] = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                        kind[c] |= Letter;
                    }
                    if (UrlForbidden().domain[c] || c >= 0x80) {
                        kind[c] |= NotHost;
                    }
                    if (txt::percent::whatwg::path.holds(char(c)) && c != '/' && c != '\\') {
                        kind[c] |= InSegment;
                    }
                    if (txt::percent::whatwg::special_query.holds(char(c)) && c != '#') {
                        kind[c] |= InQuery;
                    }
                    if (txt::percent::whatwg::fragment.holds(char(c))) {
                        kind[c] |= InFragment;
                    }
                }
                kind['/'] |= AuthorityEnd;
                kind['?'] |= AuthorityEnd;
                kind['#'] |= AuthorityEnd;
                kind['\\'] |= Backslash;
                kind['@'] |= At;
            }
        };

        inline constexpr UrlBytes url_bytes{};

        SGCL_INLINE_HOT bool url_forbidden_host(uint8_t c) noexcept {
            return url_forbidden.host[c];
        }

        SGCL_INLINE_HOT bool url_forbidden_domain(uint8_t c) noexcept {
            return url_forbidden.domain[c];
        }

        // §3.5, the IPv4 number parser: the value, or -1 for failure;
        // a value past 2^32 is kept as 2^32 + 1, which every caller
        // refuses as it would the value itself
        SGCL_API int64_t url_ipv4_number(std::string_view s) noexcept;

        // "Ends in a number" (§3.5): the last label (a trailing empty
        // one dropped) is all digits, or is 0x and hex digits
        SGCL_API bool url_ends_in_number(std::string_view s) noexcept;

        // §3.5, the IPv4 parser; false for failure
        SGCL_API bool url_parse_ipv4(std::string_view s, uint32_t& out) noexcept;

        // At most 15 characters; the end of them
        SGCL_API char* url_write_ipv4(uint32_t v, char* out) noexcept;

        SGCL_INLINE_HOT void url_write_ipv4(uint32_t v, std::string& out) noexcept {
            char text[16];
            out.append(text, url_write_ipv4(v, text));
        }

        // §3.5, the IPv6 parser; false for failure
        SGCL_API bool url_parse_ipv6(std::string_view s, uint16_t (&address)[8]) noexcept;

        // §3.6, the IPv6 serializer, in brackets: the first longest run of
        // two or more zero pieces as "::", lower case, no leading zeros
        // (no dotted tail, unlike RFC 5952: "[::ffff:102:304]")
        SGCL_API char* url_write_ipv6(const uint16_t (&address)[8], char* out) noexcept;

        SGCL_INLINE_HOT void url_write_ipv6(const uint16_t (&address)[8], std::string& out) noexcept {
            char text[48];
            out.append(text, url_write_ipv6(address, text));
        }

        // The rest of the host parser over the domain in ASCII: the checks,
        // and an IPv4 address when the domain ends in a number
        SGCL_API bool url_domain_to_host(std::string ascii_domain, std::string& out, HostKind& kind) noexcept;

        // §3.5, the host parser: the host serialized and its kind, or false
        SGCL_API bool url_parse_host(std::string_view input, bool opaque, std::string& out, HostKind& kind) noexcept;

        // The basic URL parser (§4.4), over the bytes of UTF-8 text: a
        // code point above ASCII only ever goes into a buffer or is
        // escaped, byte by byte, and every decision is taken on ASCII, so
        // walking the bytes is walking the code points
        class UrlParser {
        public:
            SGCL_INLINE_HOT UrlParser(std::string_view input, const UrlRecord* base, UrlRecord& url) noexcept
            : _in(input), _base(base), _url(url) {
            }

            SGCL_API UrlStep run(UrlState state, bool override_given) noexcept;

        private:
            static constexpr int Eof = -1;

            // The byte at p, which the state takes as it is, and those after
            // it that the state would take the same way, appended at once;
            // the place of the last, which the loop steps past
            template<class Plain>
            ptrdiff_t _run(ptrdiff_t p, std::string& out, Plain plain) const noexcept {
                size_t q = size_t(p) + 1;
                while (q < _in.size() && plain(_in[q])) {
                    ++q;
                }
                out.append(_in.data() + p, q - size_t(p));
                return ptrdiff_t(q) - 1;
            }

            SGCL_INLINE_HOT void _take_authority(const UrlRecord& from) noexcept {
                _url.username = from.username;
                _url.password = from.password;
                _url.host = from.host;
                _url.host_kind = from.host_kind;
                _url.port = from.port;
            }

            SGCL_INLINE_HOT void _begin_query() noexcept {
                _url.has_query = true;
                _url.query.clear();
            }

            SGCL_INLINE_HOT void _begin_fragment() noexcept {
                _url.has_fragment = true;
                _url.fragment.clear();
            }

            // "Shorten url's path": the last segment goes, unless the path is
            // a file URL's drive letter alone
            SGCL_INLINE_HOT void _shorten() noexcept {
                if (_url.scheme == "file" && _url.segments() == 1 && url_normalized_drive_letter(_url.first_segment())) {
                    return;
                }
                auto slash = _url.path.rfind('/');
                if (slash != std::string::npos) {
                    _url.path.erase(slash);
                }
            }

            SGCL_API bool _set_host(std::string_view buffer, bool opaque) noexcept;

            std::string_view _in;
            const UrlRecord* _base;
            UrlRecord& _url;
            bool _override = false;
            UrlState _override_state = UrlState::scheme_start;
        };

        // The text as the parser takes it: the C0 controls and spaces at
        // the ends gone (when a URL is parsed, not a setter's value), every
        // tab and newline gone, and a byte that is not UTF-8 turned into
        // U+FFFD, since the standard's input is a string of code points.
        // A view of s itself when there is nothing to remove or replace
        // (nearly always), of storage otherwise
        SGCL_API std::string_view url_input(std::string_view s, bool trim, std::string& storage) noexcept;

        // url_input, or nullopt for a text past UrlMaxSize as the parser
        // reads it
        SGCL_INLINE_HOT optional<std::string_view> url_bounded_input(std::string_view s, bool trim, std::string& storage) noexcept {
            auto input = url_input(s, trim, storage);
            if (input.size() > UrlMaxSize) {
                return nullopt;
            }
            return input;
        }

        struct UrlAccess;
    }

    namespace detail {
        // The path url::parse("http://" + host + target)->path() gives, found
        // without the parse and without making anything, for the request a
        // server sees nearly always: a plain host and an origin-form
        // target ("/a/b?q=1"); a slice of the target up to its '?'. nullopt,
        // a refusal, for everything these rules do not settle, which the
        // full parse answers. The rules are here, beside the parser they
        // stand for, and nowhere else (net::http routes by them, and reads
        // the url whole only when a handler asks for it); the host's are
        // the parser's own tests, called, not copied. A differential
        // test holds them to the parser (tests/net/url_origin.cpp). Refused:
        //   - an empty target, one that does not start with '/', one that
        //     starts with "//" (read as an authority);
        //   - in the path: '%' (decoded and escaped again by rules of its
        //     own), a '.' or '..' segment (removed), '\' (a slash in a
        //     special scheme), '#' (a fragment);
        //   - in the path: a byte the path percent-encodes (a control, a
        //     space, '"', '<', '>', '`', '{', '}') and every byte past ASCII
        //     (tabs and newlines, which the parser drops, among the controls);
        //   - a host the one-pass parser (url::_parse_common) refuses or
        //     leaves to the full one, by its own tests: empty, or with a
        //     byte its table marks as no host byte (a forbidden domain code
        //     point, '%', every byte past ASCII: IDNA; '[': IPv6), or ending
        //     in a number that is not an IPv4 address (url_ends_in_number,
        //     url_parse_ipv4: "a.0x", "1.2.3.256");
        //   - a port that is not one to five digits up to 65535 (the parser
        //     reads its digits in the automaton, with no function of their
        //     own to call; it takes "h:" and "h:000080" too, refused here).
        // The query is not looked at: nothing in it changes the path.
        SGCL_API optional<std::string_view> origin_form_path(std::string_view host, std::string_view target) noexcept;
    }

    // A URL by the WHATWG URL Standard, the way browsers, curl, Node and
    // Deno read one: an immutable value, as a string is (one string of the
    // serialization and the places of its parts in it), made only by the
    // parser or by a setter of the standard, so that every url is a URL.
    // The standard's test data (urltestdata.json, setters_tests.json,
    // toascii.json of the web platform tests) is the oracle, whole.
    //
    // Unlike Go's net/url, which reads RFC 3986 loosely: a '\' in a special
    // scheme is a '/', tabs and newlines vanish, the host goes through IDNA
    // (bücher.de is xn--bcher-kva.de), an IPv4 host may be written 0x7f.1,
    // the path is resolved ("/a/../b" is "/b"), a space is escaped, and a
    // relative reference is resolved by the same parser, given a base.
    //
    // The parts come back as the standard serializes them, escaped: path()
    // is "/a%20b", not "/a b". host() is the host and the port when one
    // is written ("example.com:8443", "[::1]:8080", "10.0.0.1"), as
    // WHATWG's host and Go's URL.Host; hostname() the host alone, no port
    // and no brackets, as Go's Hostname().
    class url {
    public:
        // A URL: "https://user@example.com:8443/a/b?q=1#top"; for anything
        // else, a relative reference among it, net::errc::invalid_url, and
        // for a text past 512 MiB or a URL that would be (UrlMaxSize).
        // Not caught: a password in the text stays in the URL (a managed
        // text, zeroed by nobody, alive until the URL is collected), as in
        // the program's own text. The parser's working copies of a text
        // with a userinfo (its buffers, the record of the parts, the
        // serialization) are zeroed before they go (DESIGN 1033); a text
        // without one pays a test per run of its authority. It stops
        // holding for a program that must take a connection string with a
        // password and whose memory may be read (a core dump, a swap file)
        // while the URL lives. A password to keep out of reach goes into a
        // client's options as a crypto::secret_text, not into a URL
        SGCL_INLINE_HOT static expected<url, io::error> parse(string_view text) noexcept {
            return _parsed(_parse(text, nullptr), text);
        }

        // The URL a literal in the program spells: parse's value, or
        // bad_expected_access<io::error> with parse's message. Input is
        // parsed; a text the program itself wrote is constructed
        // (DESIGN 234). A reference relative to a base: the constructor
        // below.
        SGCL_INLINE_HOT explicit url(string_view text)
        : url(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit url(const char (&text)[N])
        : url(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        url(std::nullptr_t) = delete;

        // A URL or a reference relative to base: "../c", "?q=2", "//host/x"
        SGCL_INLINE_HOT static expected<url, io::error> parse(string_view text, const url& base) noexcept {
            auto b = base._record();
            return _parsed(_parse(text, &b), text);
        }

        // The same for a literal: parse(text, base)'s value, or its error
        // thrown, as above; an array read as the one-argument form reads it
        SGCL_INLINE_HOT explicit url(string_view text, const url& base)
        : url(parse(text, base).value()) {
        }

        template<size_t N>
        SGCL_INLINE_HOT explicit url(const char (&text)[N], const url& base)
        : url(sgcl::detail::array_text<char, std::char_traits<char>>(text), base) {
        }

        url(std::nullptr_t, const url&) = delete;

        // "https", without the ':'
        SGCL_INLINE_HOT string scheme() const noexcept {
            return _part(0, _scheme_end);
        }

        SGCL_INLINE_HOT string username() const noexcept {
            return _part(_username_begin(), _username_end);
        }

        SGCL_INLINE_HOT string password() const noexcept {   // rules-lint: ok DESIGN 761 Q9, a URL's userinfo is the program's text; a client copies it into a crypto::secret_text and keeps no string of it
            return _password_end > _username_end ? _part(_username_end + 1, _password_end) : string();
        }

        // The host and the port when one is written, as WHATWG's host and
        // Go's URL.Host have it: "example.com:8443", "[::1]:8080",
        // "xn--bcher-kva.de", "10.0.0.1"; "" when there is none (and for
        // the empty host of "file:///x"). The name alone is hostname()
        SGCL_INLINE_HOT string host() const noexcept {
            if (_port < 0) {
                return _part(_host_begin, _host_end);
            }
            return string(std::string(_part(_host_begin, _host_end).as_string_view()) + ':' + std::to_string(_port));
        }

        // The host without the port, and without the brackets of an IPv6
        // address, as Go's Hostname(): "example.com", "::1"
        SGCL_INLINE_HOT string hostname() const noexcept {
            if (_host_kind == detail::HostKind::ipv6) {
                return _part(_host_begin + 1, _host_end - 1);
            }
            return _part(_host_begin, _host_end);
        }

        SGCL_INLINE_HOT bool has_host() const noexcept {
            return _host_kind != detail::HostKind::none;
        }

        // The host when it is an IP address; nullopt for a name, and for
        // the opaque host of a scheme that is not special
        SGCL_INLINE_HOT optional<ip_address> host_address() const noexcept {
            if (_host_kind != detail::HostKind::ipv4 && _host_kind != detail::HostKind::ipv6) {
                return nullopt;
            }
            return detail::IpText::parse(detail::IpText::view(hostname()));
        }

        // The port written; nullopt when none was, and when the one
        // written is the scheme's default ("http://x:80/" has none)
        SGCL_INLINE_HOT optional<uint16_t> port() const noexcept {
            if (_port < 0) {
                return nullopt;
            }
            return uint16_t(_port);
        }

        // The port, or the scheme's default: 80 for http and ws, 443 for
        // https and wss, 21 for ftp; 0 for a scheme without one
        SGCL_INLINE_HOT uint16_t effective_port() const noexcept {
            if (_port >= 0) {
                return uint16_t(_port);
            }
            int32_t d = detail::url_default_port(_href.as_string_view().substr(0, _scheme_end));
            return d < 0 ? 0 : uint16_t(d);
        }

        // "/a/b%20c", escaped; the whole of what follows the ':' for a URL
        // without a hierarchical path ("mailto:x@example.com": "x@example.com")
        SGCL_INLINE_HOT string path() const noexcept {
            return _part(_path_begin, _path_end());
        }

        // The query without its '?', escaped; "" when there is none
        SGCL_INLINE_HOT string query() const noexcept {
            return has_query() ? _part(_query_begin + 1, _fragment_begin == Npos ? _href.size() : _fragment_begin) : string();
        }

        // The fragment without its '#'; "" when there is none
        SGCL_INLINE_HOT string fragment() const noexcept {
            return has_fragment() ? _part(_fragment_begin + 1, _href.size()) : string();
        }

        SGCL_INLINE_HOT bool has_query() const noexcept {
            return _query_begin != Npos;
        }

        SGCL_INLINE_HOT bool has_fragment() const noexcept {
            return _fragment_begin != Npos;
        }

        // A URL without a hierarchical path: "mailto:x", "data:,x"
        SGCL_INLINE_HOT bool has_opaque_path() const noexcept {
            return _opaque_path;
        }

        // A scheme the standard gives a meaning of its own: http, https,
        // ws, wss, ftp, file
        SGCL_INLINE_HOT bool is_special() const noexcept {
            return detail::url_special(_href.as_string_view().substr(0, _scheme_end));
        }

        // The origin as the standard serializes it: "https://example.com:8443"
        // for http, https, ws, wss and ftp (and a blob: of an http or https
        // URL); "null" for anything else, file included
        SGCL_API string origin() const noexcept;

        // What goes into the request line of HTTP: the path, and "?" and
        // the query when there is one
        SGCL_INLINE_HOT string request_target() const noexcept {
            return _part(_path_begin, has_fragment() ? _fragment_begin : _href.size());
        }

        // The query's pairs (application/x-www-form-urlencoded). Never
        // refused: the query is within the limit, and its pairs, written,
        // at most three times it (query_params)
        SGCL_INLINE_HOT net::query_params query_params() const noexcept {
            if (!has_query()) {
                return net::query_params();
            }
            const uint32_t end = _fragment_begin == Npos ? uint32_t(_href.size()) : _fragment_begin;
            return net::query_params::_parse(_href.as_string_view().substr(_query_begin + 1, end - _query_begin - 1));
        }

        // The reference resolved against this URL: parse(reference, *this)
        SGCL_INLINE_HOT expected<url, io::error> resolve(string_view reference) const noexcept {
            return parse(reference, *this);
        }

        // The setters of the standard (WHATWG URL §6.1), each a new URL;
        // net::errc::invalid_url where the standard refuses the value or
        // declines it: a scheme that is not
        // one, a special scheme for one that is not (or the other way), a
        // host that does not parse (or, to with_hostname, is given with a
        // port), credentials
        // or a port for a URL without a host or with file's, a host or a
        // path for a URL with an opaque path; and, as parse, a value past
        // 512 MiB or a URL that would be, the only refusal of with_query
        // and with_fragment.
        expected<url, io::error> with_scheme(string_view scheme) const noexcept;
        expected<url, io::error> with_username(string_view username) const noexcept;
        expected<url, io::error> with_password(string_view password) const noexcept;
        // The standard's host setter, the pair of host(): the host and a
        // port when the value has one ("example.com:8080"); with_hostname
        // is its hostname setter, the host alone
        expected<url, io::error> with_host(string_view host) const noexcept;
        expected<url, io::error> with_hostname(string_view hostname) const noexcept;
        expected<url, io::error> with_port(optional<uint16_t> port) const noexcept;   // nullopt removes it
        expected<url, io::error> with_path(string_view path) const noexcept;
        // A query ("" removes it, a leading '?' is dropped) and a fragment
        // (likewise with '#')
        SGCL_API expected<url, io::error> with_query(string_view query) const noexcept;
        SGCL_API expected<url, io::error> with_query(const net::query_params& params) const noexcept;   // empty: no query
        expected<url, io::error> with_fragment(string_view fragment) const noexcept;
        url without_fragment() const noexcept;

        // The serialization, href
        SGCL_INLINE_HOT string to_string() const noexcept {
            return _href;
        }

        SGCL_INLINE_HOT friend bool operator==(const url& a, const url& b) noexcept {
            return a._href == b._href;
        }

        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const url& a, const url& b) noexcept {
            return a._href.as_string_view() <=> b._href.as_string_view();
        }

    private:
        friend struct detail::UrlAccess;
        friend struct std::hash<url>;
        static constexpr uint32_t Npos = uint32_t(-1);

        url() noexcept = default;

        SGCL_INLINE_HOT static expected<url, io::error> _parsed(optional<url>&& u, std::string_view text) noexcept {
            if (u) {
                return std::move(*u);
            }
            return _failed(text);
        }

        // The error of a text that is no URL, the text copied into it: on
        // the failure path alone
        SGCL_API static expected<url, io::error> _failed(std::string_view text) noexcept;

        SGCL_API static optional<url> _parse(std::string_view text, const detail::UrlRecord* base, bool one_pass = true) noexcept;

        SGCL_API static optional<url> _parse_input(std::string_view input, const detail::UrlRecord* base, bool one_pass) noexcept;

        SGCL_API static detail::UrlOnePass _parse_common(std::string_view in, url& u) noexcept;

        SGCL_INLINE_HOT string _part(size_t from, size_t to) const noexcept {
            return to > from ? string(_href.as_string_view().substr(from, to - from)) : string();
        }

        SGCL_INLINE_HOT uint32_t _username_begin() const noexcept {
            return _host_kind == detail::HostKind::none ? _username_end : _scheme_end + 3;
        }

        SGCL_INLINE_HOT uint32_t _path_end() const noexcept {
            return has_query() ? _query_begin : has_fragment() ? _fragment_begin : uint32_t(_href.size());
        }

        // The serializer (§4.5), and where each part landed; nullopt for
        // a URL past UrlMaxSize. Out of line, as _from_any and
        // UrlAccess::made (DESIGN 823): inline, with the port's buffer on
        // the caller's stack and its view given to _write, clang kept the
        // buffer's address in a coroutine's frame and wrote the port from
        // the first run's stack after a resume elsewhere
        // (LLVM issue 236815); each ends in the out-of-line _write
        // anyway, so the call costs nothing measurable
        SGCL_API static optional<url> _from(const detail::UrlRecord& r) noexcept;

        // The same without the limit, for without_fragment, which never
        // makes a URL longer
        SGCL_API static url _from_any(const detail::UrlRecord& r) noexcept;

        // The length of the record's URL, and its port as written (":8080",
        // nothing for none)
        SGCL_API static size_t _measure(const detail::UrlRecord& r, char (&port)[8], size_t& port_size) noexcept;

        // A path without a host whose first segment is empty is written
        // after "/.", so that it does not read as a host
        SGCL_INLINE_HOT static bool _dot(const detail::UrlRecord& r) noexcept {
            return r.host_kind == detail::HostKind::none && !r.opaque_path && r.segments() > 1 && r.first_segment().empty();
        }

        // The URL of the record, of the size measured. Written into a
        // buffer on the stack (a heap one past 256 bytes), from which the
        // string is made: no std::string to grow or to allocate on the way
        SGCL_API static url _write(const detail::UrlRecord& r, size_t size, std::string_view port);

        // The record again, for a setter and for a base
        SGCL_API detail::UrlRecord _record() const noexcept;

        string _href;
        uint32_t _scheme_end = 0;
        uint32_t _username_end = 0;
        uint32_t _password_end = 0;
        uint32_t _host_begin = 0;
        uint32_t _host_end = 0;
        uint32_t _path_begin = 0;
        uint32_t _query_begin = Npos;
        uint32_t _fragment_begin = Npos;
        int32_t _port = -1;
        detail::HostKind _host_kind = detail::HostKind::none;
        bool _opaque_path = false;
    };

    namespace detail {
        // The setters of the standard (§6.1) over a url: the URL after the
        // setter, and whether the value was taken. A setter may change
        // the URL and still fail (the host setter with "example.com:99999"
        // sets the host and refuses the port), which is why both come back.
        struct UrlSetResult {
            url value;
            bool applied;
        };

        struct UrlAccess {
            // The host as the URL writes it, the brackets of an IPv6
            // address kept and no port: "[::1]" (WHATWG's hostname), what
            // a dial address and an origin put the port after
            SGCL_INLINE_HOT static string host_as_written(const url& u) noexcept {
                return u._part(u._host_begin, u._host_end);
            }

            // Where the userinfo begins in to_string() and where the host
            // begins after the userinfo's '@'; the two are equal where the
            // URL has no userinfo (net::detail::url_in_message, an error's
            // text: no hot path, so no SGCL_INLINE_HOT)
            static uint32_t userinfo_begin(const url& u) noexcept {
                return u._username_begin();
            }

            static uint32_t host_begin(const url& u) noexcept {
                return u._host_begin;
            }

            // The parser alone, and the one-pass path alone (nullopt where
            // it leaves the text to the parser): for the test that holds
            // the second to the first's answers
            SGCL_INLINE_HOT static optional<url> parse_by_parser(std::string_view text) {
                return url::_parse(text, nullptr, false);
            }

            SGCL_INLINE_HOT static optional<url> parse_in_one_pass(std::string_view text) {
                std::string storage;
                auto input = url_input(text, true, storage);
                if (url u; url::_parse_common(input, u) == UrlOnePass::done) {
                    return u;
                }
                return nullopt;
            }

            SGCL_INLINE_HOT static UrlRecord record(const url& u) noexcept {
                return u._record();
            }

            SGCL_INLINE_HOT static optional<url> make(const UrlRecord& r) noexcept {
                return url::_from(r);
            }

            // The length query_params tracks, for the tests that hold it
            // to its writing
            SGCL_INLINE_HOT static size_t written_size(const query_params& q) noexcept {
                return q._size;
            }

            // query_params::first of a URL's query, within the limit
            // (http::request::query)
            SGCL_INLINE_HOT static string query_first(const url& u, string_view name) noexcept {
                const uint32_t end = u._fragment_begin == url::Npos ? uint32_t(u._href.size()) : u._fragment_begin;
                return query_params::_first(u._href.as_string_view().substr(u._query_begin + 1, end - u._query_begin - 1), name);
            }

            SGCL_INLINE_HOT static UrlSetResult unchanged(const url& u) noexcept {
                return {u, false};
            }

            // The URL of the record, whether the value was taken; the URL
            // as it was, refused, past UrlMaxSize. Out of line as url::_from
            // (DESIGN 823)
            SGCL_API static UrlSetResult made(const url& u, const UrlRecord& r, bool applied) noexcept;

            // The setter's value through the parser from the state given;
            // a value past UrlMaxSize refused
            SGCL_API static UrlSetResult run(const url& u, std::string_view value, UrlState state) noexcept;

            // The scheme and its ':' made one text for the parser, out of
            // line (the string a call makes stays there)
            SGCL_API static UrlSetResult protocol(const url& u, std::string_view value) noexcept;

            SGCL_API static UrlSetResult username(const url& u, std::string_view value, bool password) noexcept;

            SGCL_INLINE_HOT static UrlSetResult host(const url& u, std::string_view value, bool hostname) noexcept {
                if (u.has_opaque_path()) {
                    return unchanged(u);
                }
                return run(u, value, hostname ? UrlState::hostname : UrlState::host);
            }

            SGCL_INLINE_HOT static UrlSetResult port(const url& u, std::string_view value) noexcept {
                auto r = u._record();
                if (r.cannot_have_credentials()) {
                    return unchanged(u);
                }
                if (value.empty()) {
                    r.port = -1;
                    return made(u, r, true);
                }
                return run(u, value, UrlState::port);
            }

            SGCL_API static UrlSetResult pathname(const url& u, std::string_view value) noexcept;

            // The query and the fragment: taken whatever they hold, refused
            // only past UrlMaxSize
            SGCL_API static UrlSetResult search(const url& u, std::string_view value) noexcept;

            SGCL_API static UrlSetResult hash(const url& u, std::string_view value) noexcept;
        };

        // invalid_url with what was asked, the value copied into the error:
        // the failure path of a setter alone
        SGCL_API expected<url, io::error> url_refused(const char* op, std::string_view value) noexcept;

        // A setter's result: the new URL, or invalid_url with what was
        // asked, where the standard leaves the URL as it was
        SGCL_INLINE_HOT expected<url, io::error> url_applied(const UrlSetResult& r, const char* op, std::string_view value) noexcept {
            if (!r.applied) {
                return url_refused(op, value);
            }
            return r.value;
        }
    }

    // The URL most text is, in one pass written straight into its
    // serialization: a special scheme other than file, "//", credentials, a
    // host that is an ASCII name without a '%', an IPv4 or an IPv6 address,
    // a port, a path, a query and a fragment. The parser's record, its
    // buffer, the second reading of the authority and the copies into the
    // serialization are what made a parse cost four times Go's. Anything
    // else is left to the parser (UrlOnePass::parser): a scheme that is not
    // special or is file, slashes other than two, a backslash, a host
    // needing percent-decoding or IDNA, and every input that fails, so that
    // the parser alone says why. A URL past UrlMaxSize is too_long, the
    // parser's answer as well, so that it is not made a second time. After
    // "scheme://" a base changes nothing (§4.4: the special authority
    // states read the same with a base and without), so this runs with one
    // as well.


    SGCL_INLINE_HOT expected<url, io::error> url::with_scheme(string_view scheme) const noexcept {
        return detail::url_applied(detail::UrlAccess::protocol(*this, scheme), "set URL scheme", scheme);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_username(string_view username) const noexcept {
        return detail::url_applied(detail::UrlAccess::username(*this, username, false), "set URL username", username);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_password(string_view password) const noexcept {
        return detail::url_applied(detail::UrlAccess::username(*this, password, true), "set URL password", std::string_view());
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_host(string_view host) const noexcept {
        return detail::url_applied(detail::UrlAccess::host(*this, host, false), "set URL host", host);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_hostname(string_view hostname) const noexcept {
        return detail::url_applied(detail::UrlAccess::host(*this, hostname, true), "set URL hostname", hostname);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_port(optional<uint16_t> port) const noexcept {
        const std::string digits = port ? std::to_string(*port) : std::string();   // within std::string's own buffer: nothing allocated
        return detail::url_applied(detail::UrlAccess::port(*this, digits), "set URL port", digits);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_path(string_view path) const noexcept {
        return detail::url_applied(detail::UrlAccess::pathname(*this, path), "set URL path", path);
    }

    SGCL_INLINE_HOT expected<url, io::error> url::with_query(string_view query) const noexcept {
        return detail::url_applied(detail::UrlAccess::search(*this, query), "set URL query", query);
    }



    SGCL_INLINE_HOT expected<url, io::error> url::with_fragment(string_view fragment) const noexcept {
        return detail::url_applied(detail::UrlAccess::hash(*this, fragment), "set URL fragment", fragment);
    }

    SGCL_INLINE_HOT url url::without_fragment() const noexcept {
        auto r = _record();
        r.has_fragment = false;
        r.fragment.clear();
        return _from_any(r);   // never longer than the URL itself
    }



    namespace detail {
        // The length of a name or a value as query_params::to_string
        // writes it: a space as '+', a byte the form keeps as itself,
        // any other as three
        SGCL_API size_t url_form_size(std::string_view s) noexcept;

        // The same written, at `at`; past what it wrote
        SGCL_API char* url_form_write(char* at, std::string_view s) noexcept;
    }

    SGCL_INLINE_HOT expected<query_params, io::error> query_params::parse(string_view text) noexcept {
        if (text.size() > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "parse query", string(text)));
        }
        auto out = _parse(text);
        if (out._size > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "parse query", string(text)));
        }
        return out;
    }



    SGCL_INLINE_HOT expected<string, io::error> query_params::first(string_view text, string_view name) noexcept {
        if (text.size() > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "parse query", string(text)));
        }
        return _first(text, name);
    }



    SGCL_INLINE_HOT expected<void, io::error> query_params::add(const string& name, const string& value) noexcept {
        const size_t size = _size + (_pairs.empty() ? 0 : 1) + detail::url_form_size(name.as_string_view()) + 1 + detail::url_form_size(value.as_string_view());
        if (size > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "add query pair", name));
        }
        _pairs.push_back(pair<string, string>(name, value));
        _size = size;
        return {};
    }







    // txt::format and println: {} is to_string(), the URL as the standard
    // serializes it, in the field's width, fill and alignment as a
    // string's; nothing allocated
    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const url& u, const txt::format_spec& spec) noexcept {
        txt::write_padded(out, u.to_string().as_string_view(), spec);
    }
}

// Which specifications a url takes, for the pattern checked where it is
// compiled: none but the width, the fill and the alignment; the writing is
// format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::net::url> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct std::hash<sgcl::net::url> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::net::url& u) const noexcept {
        return std::hash<sgcl::string>()(u._href);
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::query_params) == 32);
    static_assert(alignof(sgcl::net::query_params) == 8);
    static_assert(sizeof(sgcl::net::url) == 48);
    static_assert(alignof(sgcl::net::url) == 8);
}
#endif
// ABI layout end
