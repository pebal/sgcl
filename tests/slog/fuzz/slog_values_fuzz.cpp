//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's values on any bytes, written and read back (DESIGN 283, the
// auditor's condition 5). The first byte picks the path; a key and a text
// are split at a NUL. What must hold:
//   - text: a line of the text handler reads back, by a reader of
//     key=value pairs written here (Go's quoting: a text in quotes when it
//     has to be, strconv's escapes inside), to the message, the key (with
//     its group's name and a dot before it) and the value exactly as they
//     were given, whatever bytes they hold — invalid UTF-8 included,
//     which the escapes keep byte for byte;
//   - JSON: a line of the JSON handler is JSON that json::parse reads,
//     with the message, the key and the value as given, every invalid
//     byte of UTF-8 in them one U+FFFD; a vector of the texts, a
//     container of a described type written as json.Marshal does, too,
//     and a map of the key to the value beside it, the value [REDACTED]
//     where the key is on the default list (the look at a container's
//     keys, DESIGN 1005); a handler of the program reads the map's JSON
//     as the writer wrote it, and a document of the key and the value
//     given as an attribute's value as its own text, the member holding
//     [REDACTED] where the key is on the list (the look when a handler
//     reads a value, DESIGN 1005);
//   - numbers: a float reads back to its bits from both lines (NaN as
//     NaN; a NaN or an infinity in JSON as slog's error string), an
//     integer to itself, a duration's text through duration::parse;
//   - a value of the program through a view whose getter may change it
//     (DESIGN 1522; the integers' path with the first byte's high bit): a
//     vector grown, shifted or cleared, an optional emptied, a map's other
//     entries erased, at a read the input picks. Each line, text and JSON,
//     is whole (one, ended by its newline; the JSON one a document), nothing
//     thrown (DESIGN 1529), the attributes around the value as they are;
//     the error's text stands only as a whole value and only when an act
//     ran; nothing the change destroyed is read (the sanitizers').
// Built with libFuzzer (tests/fuzz/run.sh tests/slog/fuzz/slog_values_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/slog/slog.h>
#include <tests/encoding/document_values.h>
#include <sgcl/encoding/json.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/vector.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <stdexcept>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    std::string text_of(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    int hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    void put_utf8(std::string& out, uint32_t c) {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 63));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 63));
            out += char(0x80 | ((c >> 6) & 63));
            out += char(0x80 | (c & 63));
        }
    }

    // One token of a text line at `at`: a text in quotes (strconv.Unquote)
    // or a bare run to `stop`; false when the line is not well formed
    bool token(std::string_view line, size_t& at, char stop, std::string& out) {
        out.clear();
        if (at < line.size() && line[at] == '"') {
            ++at;
            while (at < line.size() && line[at] != '"') {
                char c = line[at++];
                if (c != '\\') {
                    check(!((unsigned char)c < 0x20 || c == 0x7f));   // no raw control inside quotes
                    out += c;
                    continue;
                }
                if (at >= line.size()) {
                    return false;
                }
                char e = line[at++];
                switch (e) {
                    case 'a': out += '\a'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'v': out += '\v'; break;
                    case '\\': out += '\\'; break;
                    case '"': out += '"'; break;
                    case 'x': {
                        if (at + 2 > line.size() || hex(line[at]) < 0 || hex(line[at + 1]) < 0) {
                            return false;
                        }
                        out += char(hex(line[at]) * 16 + hex(line[at + 1]));
                        at += 2;
                        break;
                    }
                    case 'u':
                    case 'U': {
                        size_t n = e == 'u' ? 4 : 8;
                        if (at + n > line.size()) {
                            return false;
                        }
                        uint32_t c = 0;
                        for (size_t i = 0; i < n; ++i) {
                            int h = hex(line[at + i]);
                            if (h < 0) {
                                return false;
                            }
                            c = c * 16 + uint32_t(h);
                        }
                        at += n;
                        put_utf8(out, c);
                        break;
                    }
                    default:
                        return false;
                }
            }
            if (at >= line.size()) {
                return false;
            }
            ++at;
            return true;
        }
        size_t start = at;
        while (at < line.size() && line[at] != stop && line[at] != '\n') {
            ++at;
        }
        out.assign(line.substr(start, at - start));
        return true;
    }

    // The bytes as JSON has them: every byte of invalid UTF-8 one U+FFFD
    std::string sanitized(std::string_view s) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            auto [c, n] = utf8::decode(s, i);
            if (c == utf8::replacement && n == 1) {
                out += "\xEF\xBF\xBD";
                i += 1;
            } else {
                out.append(s.substr(i, n));
                i += n;
            }
        }
        return out;
    }

    std::string as_std(const string& s) {
        return std::string(s.data(), s.size());
    }

    // The text handler: msg, and key=value with the group's name before
    // the key when there is one
    // Whether a key is one the default redaction hides (options::redact:
    // the OWASP list, compared without case; DESIGN 625)
    bool redacted_by_default(std::string_view key) {
        for (const string& k : slog::default_redact()) {
            if (k.size() != key.size()) {
                continue;
            }
            bool same = true;
            for (size_t i = 0; i < key.size() && same; ++i) {
                const char c = key[i] >= 'A' && key[i] <= 'Z' ? char(key[i] + 32) : key[i];
                same = c == k.as_string_view()[i];
            }
            if (same) {
                return true;
            }
        }
        return false;
    }

    void text_round_trip(std::string_view group, std::string_view key, std::string_view value) {
        io::buffer out;
        auto lg = slog::logger(slog::options{.out = out, .utc = true});
        std::string k(key);
        std::string g(group);
        const string held(value);   // the text copied into a string: a slice holds its owner (DESIGN 825)
        const string_slice v = held.as_slice();
        if (g.empty()) {
            lg.info(v, k.c_str(), v);
        } else {
            lg.group(g.c_str()).info(v, k.c_str(), v);
        }
        std::string line = text_of(out);
        check(!line.empty() && line.back() == '\n');
        check(line.find('\n') == line.size() - 1);   // one line
        size_t at = line.find(" level=INFO msg=");
        check(at != std::string::npos);
        at += 16;
        std::string msg, key_back, value_back;
        check(token(line, at, ' ', msg));
        check(msg == std::string(value));
        check(at < line.size() && line[at] == ' ');
        ++at;
        check(token(line, at, '=', key_back));
        check(at < line.size() && line[at] == '=');
        ++at;
        check(token(line, at, ' ', value_back));
        check(at == line.size() - 1);
        check(key_back == (g.empty() ? std::string(key) : g + "." + std::string(key)));
        check(value_back == (redacted_by_default(key) ? std::string("[REDACTED]") : std::string(value)));
    }

    // A logger of a list of the input's key (upper-cased: compared without
    // case) and a hook that drops the time and gives "other" the input's key:
    // both attributes come out [REDACTED] (a hook cannot un-redact by
    // renaming), never their value, and a group under the key too; any
    // key's length
    void redact_round_trip(std::string_view key, std::string_view value) {
        if (key == slog::time_key) {
            return;   // the hook drops the time by its key: an attribute of that name too
        }
        std::string upper(key);
        for (char& c : upper) {
            c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
        }
        io::buffer out;
        slog::options o{.out = out, .utc = true};
        o.redact = vector<string>{string(upper)};
        const string k(key.data(), key.size());
        o.replace_attr = [k](const slog::attr_path&, const slog::attr& a) {
            const std::string_view name(a.key().data(), a.key().size());
            if (name == slog::time_key) {
                return decision<slog::attr>::deny(string());
            }
            if (name == "other") {
                return decision<slog::attr>::replace(slog::attr(k, a.value().as_string()));
            }
            return decision<slog::attr>::allow();
        };
        slog::logger lg(o);   // any key's length
        std::string kc(key);
        const string held(value);   // the text copied into a string: a slice holds its owner (DESIGN 825)
        const string_slice v = held.as_slice();
        lg.info("m", kc.c_str(), v, "other", v);
        const std::string line = text_of(out);
        check(line.rfind("level=INFO msg=m", 0) == 0);
        size_t at = 16;
        for (int i = 0; i < 2; ++i) {
            check(at < line.size() && line[at] == ' ');
            ++at;
            std::string key_back, value_back;
            check(token(line, at, '=', key_back));
            check(at < line.size() && line[at] == '=');
            ++at;
            check(token(line, at, ' ', value_back));
            check(key_back == std::string(key));
            check(value_back == "[REDACTED]");
        }
        check(at == line.size() - 1);
        // a group under the key: written whole as [REDACTED], its fields never looked at
        if (!key.empty() && value.size() >= 4) {
            out.clear();
            lg.info("m", slog::group(kc.c_str(), "x", v, "y", 1));
            const std::string g = text_of(out);
            check(g.size() >= 12 && g.compare(g.size() - 12, 12, "=[REDACTED]\n") == 0);
            check(g.find(".y=1") == std::string::npos || kc.find(".y=1") != std::string::npos);
        }
    }

    struct Texts {
        vector<string> v;
        sorted_map<string, string> m;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("m", m);
        }
    };

    // A handler of the program: what it reads of a record's one value, as
    // a handler reads it (json(); as_string() for a string)
    struct LastRead {
        using families = sgcl::families<slog::family::handler>;
        std::string* json;
        std::string* text;

        void handle(const slog::record& r) const {
            for (slog::attr a : r) {
                slog::value v = a.value();
                *json = as_std(v.json());
                *text = v.type() == slog::value::kind::string ? as_std(v.as_string()) : std::string();
            }
        }
    };

    void json_round_trip(std::string_view key, std::string_view value) {
        io::buffer out;
        auto lg = slog::logger(slog::options{.out = out, .json = true, .utc = true}).group("g");
        std::string k(key);
        const string held(value);   // the text copied into a string: a slice holds its owner (DESIGN 825)
        const string_slice v = held.as_slice();
        Texts texts;
        texts.v.push_back(string(value.data(), value.size()));
        texts.v.push_back(string(key.data(), key.size()));
        texts.m[string(key.data(), key.size())] = string(value.data(), value.size());
        lg.info(v, k.c_str(), v);
        std::string line = text_of(out);
        check(!line.empty() && line.back() == '\n');
        check(line.find('\n') == line.size() - 1);   // one line
        auto j = encoding::json::parse(string(line.data(), line.size() - 1));
        check(j.has_value());
        check(as_std(*exact_string((*j)["msg"])) == sanitized(value));
        check(as_std(*exact_string((*j)["g"][string(sanitized(key))])) == (redacted_by_default(key) ? std::string("[REDACTED]") : sanitized(value)));
        // the same texts inside a value of the program, as json.Marshal
        out.clear();
        lg.info("m", "texts", texts);
        line = text_of(out);
        j = encoding::json::parse(string(line.data(), line.size() - 1));
        check(j.has_value());
        const auto& list = (*j)["g"]["texts"]["v"];
        check(list.size() == 2);
        check(as_std(*exact_string(list[0])) == sanitized(value));
        check(as_std(*exact_string(list[1])) == sanitized(key));
        // the map's key looked at as an attribute's is
        const auto& m = (*j)["g"]["texts"]["m"];
        check(m.size() == 1);
        check(as_std(*exact_string(m[string(sanitized(key))])) == (redacted_by_default(key) ? std::string("[REDACTED]") : sanitized(value)));
        // a handler reads the map as the writer wrote it, the look done
        std::string read_json, read_text;
        slog::logger to_handler(slog::options{.handler = slog::handler(LastRead{&read_json, &read_text}), .utc = true});
        to_handler.info("m", "texts", texts);
        auto back = encoding::json::parse(string(read_json.data(), read_json.size()));
        check(back.has_value());
        check(*back == (*j)["g"]["texts"]);
        // a document of the key and the value, given as the value: read as
        // its own text, or as the text of the same document with the
        // member holding [REDACTED] where the key is on the list; its JSON
        // that text as a string
        const string k_held(key.data(), key.size());
        const encoding::json doc = encoding::json::object({{k_held, encoding::json(held)}});
        const encoding::json expect = redacted_by_default(key) ? encoding::json::object({{k_held, encoding::json(string("[REDACTED]"))}}) : doc;
        to_handler.info("m", "doc", doc);
        check(read_text == as_std(expect.to_string()));
        back = encoding::json::parse(string(read_json.data(), read_json.size()));
        check(back.has_value() && back->is_string());
        check(as_std(*exact_string(*back)) == read_text);
    }

    void float_round_trip(double f) {
        io::buffer out;
        slog::logger(slog::options{.out = out, .utc = true}).info("m", "f", f);
        std::string line = text_of(out);
        size_t at = line.find(" f=");
        check(at != std::string::npos);
        std::string t = line.substr(at + 3, line.size() - at - 4);
        if (std::isnan(f)) {
            check(t == "NaN");
        } else if (std::isinf(f)) {
            check(t == (f < 0 ? "-Inf" : "+Inf"));
        } else {
            double back = std::strtod(t.c_str(), nullptr);
            check(std::memcmp(&back, &f, sizeof f) == 0);
        }
        out.clear();
        slog::logger(slog::options{.out = out, .json = true, .utc = true}).info("m", "f", f);
        line = text_of(out);
        auto j = encoding::json::parse(string(line.data(), line.size() - 1));
        check(j.has_value());
        const auto& v = (*j)["f"];
        if (!std::isfinite(f)) {
            check(exact_string(v).has_value());
            check(as_std(*exact_string(v)).rfind("!ERROR:json: unsupported value: ", 0) == 0);
        } else {
            auto d = exact_double(v);
            check(d.has_value());
            double back = *d;
            check(back == f && std::signbit(back) == std::signbit(f));
        }
    }

    // A value of the program's and the act its getter may run
    struct item {
        int32_t id = 0;
        string s;
    };
    struct rec {
        int32_t n = 0;
        vector<item> xs;
        optional<item> one;
        sorted_map<string, item> m;
    };
    struct act_t {
        rec* r = nullptr;
        uint8_t kind = 0;   // 0: none
        uint32_t at = 0;    // the getter's call that acts
        uint32_t calls = 0;
        bool ran = false;
    };
    act_t act;

    // reading: the id of the item whose getter acts (a map's entry of
    // that item is never erased: an entry erased by its own code is
    // core's limit, DESIGN 1510, stated on the pages)
    void act_now(int32_t reading) {
        if (!act.kind || act.calls++ != act.at) {
            return;
        }
        rec& r = *act.r;
        switch (act.kind % 5) {
            case 0:
                for (int i = 0; i < 64; ++i) {
                    r.xs.push_back(item{i, string("grown")});
                }
                break;
            case 1:
                if (!r.xs.empty()) {
                    r.xs.erase(r.xs.begin());
                }
                break;
            case 2:
                r.xs.clear();
                break;
            case 3:
                r.one.reset();
                break;
            default:
                for (auto it = r.m.begin(); it != r.m.end();) {
                    it = it->second.id == reading ? std::next(it) : r.m.erase(it);
                }
                break;
        }
        act.kind = 0;
        act.ran = true;
    }

    void kept_round_trip(std::string_view key, uint8_t pick) {
        const auto iv = mapper_view<item>({
            {"id",
             [](const item& x) {
                 const int32_t v = x.id;
                 act_now(v);
                 return v;
             }},
            {"s", &item::s},
        });
        const auto view = mapper_view<rec>({{"n", &rec::n}, {"xs", &rec::xs, iv}, {"one", &rec::one, iv}, {"m", &rec::m, iv}});
        for (bool json : {false, true}) {
            for (bool acting : {false, true}) {
                rec r;
                r.n = int32_t(key.size());
                const size_t items = key.empty() ? 0 : uint8_t(key[0]) % 9;
                for (size_t i = 0; i < items; ++i) {
                    const item x{int32_t(i), string(key.substr(std::min(i, key.size()), 3))};
                    r.xs.push_back(x);
                    r.m[string("k" + std::to_string(i))] = x;
                }
                if (pick & 0x40) {
                    r.one = item{99, string("one")};
                }
                act = act_t{};
                if (acting) {
                    act = act_t{&r, uint8_t(1 + (key.size() > 1 ? uint8_t(key[1]) : 0) % 5), key.size() > 2 ? uint8_t(key[2]) % 24u : 0u, 0, false};
                }
                io::buffer out;
                auto lg = slog::logger(slog::options{.out = out, .json = json, .utc = true});
                // nothing thrown (DESIGN 1529): the line whole, the attributes around the value as they are,
                // the error's text only where the program's code ran, standing as a whole value
                lg.info("m", "pre", 11, "r", slog::value(r, view), "post", 22);
                const std::string line = text_of(out);
                constexpr std::string_view Text = "!ERROR:slog: the program's code changed the value while it was written";
                const std::string as_value = std::string(json ? ":\"" : "=\"") + std::string(Text) + "\"";
                const size_t said = line.find(as_value);
                check(!line.empty() && line.back() == '\n' && line.find('\n') == line.size() - 1);
                check(said == std::string::npos ? line.find(Text) == std::string::npos : line.find(Text) == said + 2);   // the text only as a whole value
                check(said == std::string::npos || act.ran);
                if (said != std::string::npos) {
                    const char next = line[said + as_value.size()];
                    check(json ? (next == ',' || next == '}') : (next == ' ' || next == '\n'));
                }
                const size_t pre = line.find(json ? "\"pre\":11," : " pre=11 ");
                const size_t post = line.find(json ? ",\"post\":22}\n" : " post=22\n");
                check(pre != std::string::npos && post != std::string::npos && pre < post);
                if (json) {
                    check(encoding::json::parse(string(line.substr(0, line.size() - 1))).has_value());
                }
                act = act_t{};
            }
        }
    }

    void integer_round_trip(int64_t i) {
        io::buffer out;
        const sgcl::duration d{std::chrono::nanoseconds(i)};
        slog::logger(slog::options{.out = out, .utc = true}).info("m", "i", i, "d", d);
        std::string line = text_of(out);
        size_t a = line.find(" i=");
        size_t b = line.find(" d=");
        check(a != std::string::npos && b != std::string::npos);
        check(std::strtoll(line.c_str() + a + 3, nullptr, 10) == i);
        std::string dt = line.substr(b + 3, line.size() - b - 4);
        auto back = sgcl::duration::parse(string(dt));
        check(back.has_value());
        check(back->nanoseconds() == i);
        out.clear();
        slog::logger(slog::options{.out = out, .json = true, .utc = true}).info("m", "i", i, "d", d);
        line = text_of(out);
        auto j = encoding::json::parse(string(line.data(), line.size() - 1));
        check(j.has_value());
        check(exact_int((*j)["i"]) == i);
        check(exact_int((*j)["d"]) == i);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    size_t nul = rest.find('\0');
    std::string_view key = rest.substr(0, nul);
    std::string_view value = nul == std::string_view::npos ? std::string_view() : rest.substr(nul + 1);
    switch (mode % 6) {
        case 0:
            text_round_trip({}, key, value);
            break;
        case 1: {
            // the group's name: the key's first part, to its first space
            // or '.' (a dot inside a name would make the split ambiguous)
            size_t cut = key.find_first_of(" .");
            std::string_view g = key.substr(0, cut);
            text_round_trip(g, key, value);
            break;
        }
        case 2:
            json_round_trip(key, value);
            break;
        case 5:
            if (!key.empty()) {
                redact_round_trip(key, value);
            }
            break;
        case 3: {
            uint64_t bits = 0;
            sgcl::detail::copy_bytes(&bits, rest.data(), rest.size() < 8 ? rest.size() : 8);
            const double f = std::bit_cast<double>(bits);
            float_round_trip(f);
            break;
        }
        default: {
            if (mode & 0x80) {
                kept_round_trip(key, mode);
                break;
            }
            uint64_t bits = 0;
            sgcl::detail::copy_bytes(&bits, rest.data(), rest.size() < 8 ? rest.size() : 8);
            integer_round_trip(int64_t(bits));
            break;
        }
    }
    return 0;
}
