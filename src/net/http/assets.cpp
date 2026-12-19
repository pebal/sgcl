//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::assets (assets.h): fingerprinted static files, their precompressed
// variants, the import map, the modules' preload lists, SRI
#include <sgcl/compress/level.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/assets.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/serve.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/glob.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/url.h>
#include <sgcl/txt/stencil.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/http/detail/js_imports.h>
#include <src/net/http/detail/mime.h>
#include <src/net/http/detail/negotiate.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // hex characters of the SHA-256 in a name: 48 bits. Hex, not base32:
        // a file_server knows a fingerprint by a digit among its characters
        // (a word of 8 letters is no fingerprint), and base32's digits are
        // 2-7 alone (12.5 % of 10 characters have none); 12 hex characters
        // lack one once in 130 000
        inline constexpr size_t AssetFingerprintSize = 12;

        struct AssetFile {
            string name;            // in the tree: "lib/x.js"
            string fingerprinted;   // "lib/x.3f9a1c0b7e21.js"
            string type;            // its Content-Type
            string integrity;       // "sha384-…"
            string tag;             // the whole SHA-256 in hex: the strong ETag's text
            vector<byte> bytes;
            vector<byte> variants[3];   // br, zstd, gzip (empty: none)
            vector<uint32_t> imports;   // the static imports' files, as written
        };

        // A URL path under the prefix and its file: a fingerprinted one or
        // the logical name
        struct AssetPath {
            string path;
            uint32_t file = 0;
            bool fingerprinted = false;
        };

        struct AssetsState {
            string prefix;
            vector<AssetFile> files;   // sorted by name
            vector<AssetPath> paths;   // sorted by path
            string import_map;
        };

        // The variants' order in AssetFile::variants
        SGCL_INLINE_HOT unsigned variant_coding(size_t i) noexcept {
            return i == 0 ? CodingBr : i == 1 ? CodingZstd : CodingGzip;
        }

        string hex_of(span<const byte> data) {
            static constexpr char digits[] = "0123456789abcdef";
            std::string s;
            s.reserve(data.size() * 2);
            for (byte b : data) {
                s += digits[uint8_t(b) >> 4];
                s += digits[uint8_t(b) & 15];
            }
            return string(std::string_view(s));
        }

        // "dir/stem.ext" → "dir/stem.<fp>.ext"; a name without an extension:
        // "name.<fp>"
        string fingerprint_name(std::string_view name, std::string_view fp) {
            const size_t slash = name.rfind('/');
            const size_t start = slash == std::string_view::npos ? 0 : slash + 1;
            const size_t dot = name.rfind('.');
            if (dot == std::string_view::npos || dot <= start) {
                return string::concat(name, ".", fp);
            }
            return string::concat(name.substr(0, dot), ".", fp, name.substr(dot));
        }

        bool compressible(std::string_view type) noexcept {
            const std::string_view t = type.substr(0, type.find(';'));
            return t.starts_with("text/") || t == "application/javascript" || t == "application/json" || t == "image/svg+xml" ||
                   t == "application/xml" || t == "application/wasm" || t == "application/manifest+json" || t.ends_with("+json") ||
                   t.ends_with("+xml");
        }

        bool module_type(std::string_view name) noexcept {
            return name.ends_with(".js") || name.ends_with(".mjs");
        }

        // What an import map may resolve: modules, JSON, CSS, WebAssembly
        bool importable(std::string_view name) noexcept {
            return module_type(name) || name.ends_with(".json") || name.ends_with(".css") || name.ends_with(".wasm");
        }

        const AssetFile* find_file(const AssetsState& s, std::string_view name) noexcept {
            auto it = std::lower_bound(s.files.begin(), s.files.end(), name, [](const AssetFile& f, std::string_view n) {
                return f.name.as_string_view() < n;
            });
            return it != s.files.end() && it->name.as_string_view() == name ? &*it : nullptr;
        }

        const AssetPath* find_path(const AssetsState& s, std::string_view path) noexcept {
            auto it = std::lower_bound(s.paths.begin(), s.paths.end(), path, [](const AssetPath& p, std::string_view n) {
                return p.path.as_string_view() < n;
            });
            return it != s.paths.end() && it->path.as_string_view() == path ? &*it : nullptr;
        }

        // The prefix a URL of the map begins with: "/" … "/" (a valid URL
        // string of the map's values, a key that is URL-like)
        bool valid_prefix(std::string_view p) noexcept {
            return p.size() >= 1 && p.front() == '/' && p.back() == '/' && p.find_first_of("?#\\ ") == std::string_view::npos && !p.starts_with("//");
        }

        const AssetFile& file_or_throw(const AssetsState* s, string_view name) {
            const AssetFile* f = s ? find_file(*s, name) : nullptr;
            if (!f) {
                throw out_of_range(std::string("http::assets: no file ") + std::string(name));
            }
            return *f;
        }

        // A name of the tree as the path of a URL (WHATWG URL's path
        // percent-encode set: the C0 controls, space, " # < > ? ` { }, every
        // byte past ASCII; and "%" itself, so a name's "%" never reads as an
        // escape): the form a browser's URL parser keeps unchanged, so the
        // import map's keys and the specifiers resolved against them compare
        // as the browser compares them
        std::string url_path(std::string_view name) {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string out;
            out.reserve(name.size());
            for (unsigned char c : name) {
                if (c < 0x20 || c >= 0x7f || c == ' ' || c == '"' || c == '#' || c == '<' || c == '>' || c == '?' || c == '`' || c == '{' ||
                    c == '}' || c == '%') {
                    out += '%';
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else {
                    out += char(c);
                }
            }
            return out;
        }

        string url_of(std::string_view prefix, std::string_view name) {
            return string::concat(prefix, url_path(name));
        }

        // A URL path's "." and ".." segments (WHATWG URL: "%2e" in any case
        // is a dot too) taken off, ".." stopping at the root
        std::string remove_dot_segments(std::string_view path) {
            std::vector<std::string_view> parts;
            auto single = [](std::string_view p) {
                return p == "." || (p.size() == 3 && p[0] == '%' && p[1] == '2' && (p[2] == 'e' || p[2] == 'E'));
            };
            auto twin = [&](std::string_view p) {
                if (p == "..") {
                    return true;
                }
                // ".%2e", "%2e.", "%2e%2e"
                const auto dot_at = [&](std::string_view q) {
                    return q == "." || single(q);
                };
                if (p.size() == 4) {
                    return dot_at(p.substr(0, 1)) && dot_at(p.substr(1)) ? true : dot_at(p.substr(0, 3)) && dot_at(p.substr(3));
                }
                return p.size() == 6 && single(p.substr(0, 3)) && single(p.substr(3));
            };
            std::string_view rest = path.substr(1);   // past the root's "/"
            bool trailing = false;
            while (true) {
                const size_t slash = rest.find('/');
                const std::string_view part = rest.substr(0, slash);
                const bool last = slash == std::string_view::npos;
                if (twin(part)) {
                    if (!parts.empty()) {
                        parts.pop_back();
                    }
                    trailing = true;
                } else if (single(part)) {
                    trailing = true;
                } else {
                    parts.push_back(part);
                    trailing = false;
                }
                if (last) {
                    break;
                }
                rest = rest.substr(slash + 1);
            }
            std::string out;
            for (auto& p : parts) {
                out += '/';
                out += p;
            }
            if (out.empty() || trailing) {
                out += '/';
            }
            return out;
        }

        // A URL's text as a browser's URL parser serializes a path: the
        // bytes of the path percent-encode set encoded, "%" kept as it is
        std::string serialize_path(std::string_view p) {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string out;
            for (unsigned char c : p) {
                if (c < 0x20 || c >= 0x7f || c == ' ' || c == '"' || c == '#' || c == '<' || c == '>' || c == '?' || c == '`' || c == '{' || c == '}') {
                    out += '%';
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else {
                    out += char(c);
                }
            }
            return out;
        }

        // A specifier of the module named `from` as a name of the tree, by
        // the WHATWG HTML's resolve a module specifier against the import map
        // this makes (no scopes): a URL-like specifier ("/", "./", "../")
        // parsed against the module's URL (prefix + its path; a "\" is a
        // "/" in an http(s) URL), its dot segments taken off ("%2e" too,
        // ".." stopping at the root), then matched with a key of the map
        // exactly as the browser does — a query or a fragment, or "//"
        // (another host), matches no key; a specifier that parses as an
        // absolute URL (a scheme) is no file of these; any other is bare,
        // matched with the keys of names exactly. nullopt: no file
        optional<std::string> resolve_specifier(std::string_view spec, std::string_view from, std::string_view prefix) {
            if (spec.empty()) {
                return nullopt;
            }
            const bool url_like = spec.starts_with("/") || spec.starts_with("./") || spec.starts_with("../");
            if (!url_like) {
                // a scheme: ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":"
                const size_t colon = spec.find(':');
                if (colon != std::string_view::npos && colon > 0 && std::isalpha((unsigned char)spec[0])) {
                    bool scheme = true;
                    for (char c : spec.substr(0, colon)) {
                        scheme = scheme && (std::isalnum((unsigned char)c) || c == '+' || c == '-' || c == '.');
                    }
                    if (scheme) {
                        return nullopt;
                    }
                }
                return std::string(spec);   // bare: the key of a name, byte for byte
            }
            std::string s(spec);
            for (char& c : s) {
                if (c == '\\') {
                    c = '/';
                }
            }
            if (s.starts_with("//") || s.find_first_of("?#") != std::string::npos) {
                return nullopt;
            }
            std::string path;
            if (s.front() == '/') {
                path = s;
            } else {
                // the module's URL: prefix + its path; its directory then
                const std::string base = std::string(prefix) + url_path(from);
                path = base.substr(0, base.rfind('/') + 1) + s;
            }
            const std::string serialized = serialize_path(remove_dot_segments(path));
            if (!serialized.starts_with(prefix)) {
                return nullopt;
            }
            // the key a name has is prefix + url_path(name): the serialized
            // path decoded, then kept when it encodes back to itself
            const std::string_view rest = std::string_view(serialized).substr(prefix.size());
            std::string name = net::detail::url_unescape(rest);
            if (url_path(name) != rest) {
                return nullopt;
            }
            return name;
        }

        // The files of the tree that match the pattern, by a walk of its
        // directories with a stack of its own; at most max_files of them
        // and max_bytes in all (stat before a read), and at most 16 entries
        // looked at per file allowed (a tree of empty directories ends too)
        expected<vector<pair<string, vector<byte>>>, io::error> read_tree(const io::fs& tree, const assets_options& o) {
            auto pattern = io::glob_pattern::parse(o.pattern);
            if (!pattern) {
                return unexpected(pattern.error());
            }
            vector<pair<string, vector<byte>>> out;   // managed: the strings and bytes are tracked words
            vector<string> dirs{string(".")};
            uint64_t bytes = 0;
            const uint64_t entries_max = uint64_t(o.max_files) * 16 + 4096;
            uint64_t entries = 0;
            auto too_many = [](const char* what) {
                return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), string("assets"), string(what)));
            };
            while (!dirs.empty()) {
                const string dir = std::move(dirs.back());
                dirs.pop_back();
                auto listing = tree.read_dir(dir);
                if (!listing) {
                    return unexpected(listing.error());
                }
                for (auto& e : *listing) {
                    if (++entries > entries_max) {
                        return too_many("the tree's entries pass 16 per file of max_files");
                    }
                    const string name = dir == "." ? e.name : string::concat(dir.as_string_view(), "/", e.name.as_string_view());
                    if (e.is_directory()) {
                        dirs.push_back(name);
                        continue;
                    }
                    if (!pattern->match(name)) {
                        continue;
                    }
                    auto st = tree.stat(name);
                    if (!st || !st->is_regular()) {
                        continue;
                    }
                    if (out.size() >= o.max_files) {
                        return too_many("more files than max_files");
                    }
                    if (st->size > o.max_bytes - std::min(bytes, o.max_bytes)) {
                        return too_many("more bytes than max_bytes");
                    }
                    auto data = tree.read_file(name);
                    if (!data) {
                        return unexpected(data.error());
                    }
                    bytes += data->size();
                    if (bytes > o.max_bytes) {
                        return too_many("more bytes than max_bytes");
                    }
                    out.push_back(pair<string, vector<byte>>(name, std::move(*data)));
                }
            }
            std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
                return a.first.as_string_view() < b.first.as_string_view();
            });
            return out;
        }

        // The paths by which the files are served, sorted; the import map
        void finish(AssetsState& s, const assets_options& o) {
            const std::string_view prefix = s.prefix.as_string_view();
            for (uint32_t i = 0; i < s.files.size(); ++i) {
                s.paths.push_back(AssetPath{s.files[i].fingerprinted, i, true});
                s.paths.push_back(AssetPath{s.files[i].name, i, false});
            }
            std::sort(s.paths.begin(), s.paths.end(), [](const AssetPath& a, const AssetPath& b) {
                return a.path.as_string_view() < b.path.as_string_view() || (a.path.as_string_view() == b.path.as_string_view() && a.fingerprinted > b.fingerprinted);
            });
            // a logical name that is another file's fingerprinted name: the
            // fingerprinted one kept (sorted first)
            s.paths.erase(std::unique(s.paths.begin(), s.paths.end(), [](const AssetPath& a, const AssetPath& b) {
                return a.path.as_string_view() == b.path.as_string_view();
            }), s.paths.end());
            // the import map (WHATWG HTML §8.1.5.2): each importable file by
            // its logical URL (a URL-like key: relative imports resolve to it)
            // and by its name (a bare key), to its fingerprinted URL; and the
            // integrity of each fingerprinted URL, which the browser checks the
            // static imports with too. Every key nonempty, every value a URL
            // string beginning with "/": a valid module specifier map
            encoding::json::builder imports;
            encoding::json::builder integrity;
            for (auto& f : s.files) {
                if (!importable(f.name.as_string_view())) {
                    continue;
                }
                const string to = url_of(prefix, f.fingerprinted.as_string_view());
                imports.set(url_of(prefix, f.name.as_string_view()), to);
                imports.set(f.name, to);
                integrity.set(to, f.integrity);
            }
            encoding::json::builder map;
            map.set("imports", imports.size() ? imports.build() : encoding::json::object({}));
            map.set("integrity", integrity.size() ? integrity.build() : encoding::json::object({}));
            s.import_map = map.build().to_string();
            (void)o;
        }

        // The modules' static imports as files
        void module_graph(AssetsState& s) {
            const std::string_view prefix = s.prefix.as_string_view();
            for (uint32_t i = 0; i < s.files.size(); ++i) {
                AssetFile& f = s.files[i];
                if (!module_type(f.name.as_string_view())) {
                    continue;
                }
                const std::string_view text(reinterpret_cast<const char*>(f.bytes.data()), f.bytes.size());
                const JsImports found = js_imports(text);
                for (auto& sp : found.specifiers) {
                    if (sp.dynamic) {
                        continue;
                    }
                    auto name = resolve_specifier(text.substr(sp.at, sp.size), f.name.as_string_view(), prefix);
                    if (!name) {
                        continue;
                    }
                    const AssetFile* target = find_file(s, *name);
                    if (!target || target == &f) {
                        continue;
                    }
                    const uint32_t t = uint32_t(target - s.files.data());
                    if (std::find(f.imports.begin(), f.imports.end(), t) == f.imports.end()) {
                        f.imports.push_back(t);
                    }
                }
            }
        }

        vector<byte> compressed(unsigned coding, const vector<byte>& data, const assets_options& o) {
            if (coding == CodingBr) {
                return compress::brotli::compress(data.as_slice(), compress::brotli::options{compress::brotli::level(std::clamp(o.brotli_level, 0, 11))});
            }
            if (coding == CodingZstd) {
                compress::zstd::options zo{compress::zstd::level(std::clamp(o.zstd_level, 1, 22))};
                zo.checksum = false;
                zo.window_log = o.zstd_level > 19 ? 23 : 0;   // RFC 9659 §3: a window of 8 MB at most
                return compress::zstd::compress(data.as_slice(), zo);
            }
            return compress::gzip::compress(data.as_slice(), compress::gzip::options{compress::level(9)});
        }

        AssetFile make_file(string name, vector<byte> data, const assets_options& o) {
            AssetFile f;
            f.name = std::move(name);
            f.type = content_type_of(f.name.as_string_view());
            const auto digest = crypto::sha256::of(data.as_slice());
            f.tag = hex_of(digest.as_span());
            f.fingerprinted = fingerprint_name(f.name.as_string_view(), f.tag.as_string_view().substr(0, AssetFingerprintSize));
            f.integrity = string::concat("sha384-", encoding::base64::standard.encode(crypto::sha384::of(data.as_slice()).as_span()));
            if (o.compress && compressible(f.type.as_string_view()) && data.size() >= 32) {
                for (size_t i = 0; i < 3; ++i) {
                    vector<byte> v = compressed(variant_coding(i), data, o);
                    if (v.size() < data.size()) {
                        f.variants[i] = std::move(v);
                    }
                }
            }
            f.bytes = std::move(data);
            return f;
        }

        void answer_asset(const AssetsState& s, const request& req, response_writer& w) {
            auto& wi = *WriterAccess::impl(w);
            const RequestImpl& ri = *RequestAccess::impl(req);
            const std::string_view m = ri.method.as_string_view();
            if (m != "GET" && m != "HEAD") {
                wi.fields.set("Allow", "GET, HEAD");
                w.error(status::method_not_allowed);
                return;
            }
            const string path = req.url().path();
            if (!path.as_string_view().starts_with(s.prefix.as_string_view())) {
                w.error(status::not_found);
                return;
            }
            const std::string rel = net::detail::url_unescape(path.as_string_view().substr(s.prefix.size()));
            const AssetPath* p = find_path(s, rel);
            if (!p) {
                w.error(status::not_found);
                return;
            }
            const AssetFile& f = s.files[p->file];
            unsigned available = 0;
            for (size_t i = 0; i < 3; ++i) {
                if (!f.variants[i].empty()) {
                    available |= variant_coding(i);
                }
            }
            if (available) {
                add_vary(wi.fields, "Accept-Encoding");
            }
            if (!HeadersAccess::count(wi.fields, "cache-control")) {
                wi.fields.set("Cache-Control", p->fingerprinted ? "public, max-age=31536000, immutable" : "no-cache");
            }
            const unsigned coding = available ? choose_coding(coding_weights(ri.fields), available) : 0;
            const vector<byte>* body = &f.bytes;
            std::string etag = "\"";
            etag += f.tag.as_string_view();
            if (coding) {
                for (size_t i = 0; i < 3; ++i) {
                    if (variant_coding(i) == coding) {
                        body = &f.variants[i];
                    }
                }
                wi.fields.set("Content-Encoding", string(coding_name(coding)));
                etag += '-';
                etag += coding_name(coding);
            }
            etag += '"';
            if (!HeadersAccess::count(wi.fields, "content-type")) {
                wi.fields.set("Content-Type", f.type);
            }
            ServedContent c;
            c.bytes = body->as_slice();
            c.size = body->size();
            answer_content(req, w, f.name.as_string_view(), c, serve_options{.etag = etag_kind::strong}, std::move(etag), nullopt);
        }

        // The JSON of the manifest build() writes
        string manifest_text(const AssetsState& s) {
            encoding::json::builder files;
            for (auto& f : s.files) {
                encoding::json::builder e;
                e.set("name", f.name);
                e.set("file", f.fingerprinted);
                e.set("tag", f.tag);
                e.set("integrity", f.integrity);
                e.set("size", uint64_t(f.bytes.size()));
                encoding::json::builder v;
                for (size_t i = 0; i < 3; ++i) {
                    if (!f.variants[i].empty()) {
                        v.push_back(string(coding_name(variant_coding(i))));
                    }
                }
                e.set("variants", v.size() ? v.build() : encoding::json::array({}));
                encoding::json::builder im;
                for (uint32_t t : f.imports) {
                    im.push_back(s.files[t].name);
                }
                e.set("imports", im.size() ? im.build() : encoding::json::array({}));
                files.push_back(e.build());
            }
            encoding::json::builder root;
            root.set("version", 1);
            root.set("files", files.size() ? files.build() : encoding::json::array({}));
            return root.build().to_string(encoding::json::pretty);
        }

        expected<void, io::error> write_all(const io::fs& out, const string& name, const slice<const byte>& data) {
            const size_t slash = name.as_string_view().rfind('/');
            if (slash != std::string_view::npos) {
                if (auto made = out.mkdir_all(string(name.as_string_view().substr(0, slash))); !made) {
                    return unexpected(made.error());
                }
            }
            return out.write_file(name, data);
        }

        io::error manifest_error(const char* what) {
            return io::error(std::make_error_code(std::errc::invalid_argument), string("assets manifest"), string(what));
        }
    }

    auto assets::load(const io::fs& tree, const assets_options& o) -> expected<assets, io::error> {
        if (!detail::valid_prefix(o.prefix.as_string_view())) {
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), string("assets"), string("a prefix is \"/\" ... \"/\"")));
        }
        auto read = detail::read_tree(tree, o);
        if (!read) {
            return unexpected(read.error());
        }
        assets a;
        a._s = make_tracked<detail::AssetsState>();
        a._s->prefix = o.prefix;
        a._s->files.reserve(read->size());
        for (auto& [name, data] : *read) {
            a._s->files.push_back(detail::make_file(name, std::move(data), o));
        }
        if (o.module_graph) {
            detail::module_graph(*a._s);
        }
        detail::finish(*a._s, o);
        return a;
    }

    auto assets::from_manifest(const io::fs& built, const assets_options& o) -> expected<assets, io::error> {
        if (!detail::valid_prefix(o.prefix.as_string_view())) {
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), string("assets"), string("a prefix is \"/\" ... \"/\"")));
        }
        auto text = built.read_text("manifest.json");
        if (!text) {
            return unexpected(text.error());
        }
        auto j = encoding::json::parse(*text);
        if (!j || !(*j)["files"].is_array() || encoding::detail::number_int((*j)["version"]) != 1) {
            return unexpected(detail::manifest_error("not a manifest of version 1"));
        }
        const auto& list = (*j)["files"];
        if (list.size() > o.max_files) {
            return unexpected(detail::manifest_error("more files than max_files"));
        }
        assets a;
        a._s = make_tracked<detail::AssetsState>();
        a._s->prefix = o.prefix;
        uint64_t bytes = 0;
        vector<vector<string>> imports;
        for (auto& e : list.elements()) {
            detail::AssetFile f;
            f.name = encoding::detail::string_or(e["name"]);
            f.fingerprinted = encoding::detail::string_or(e["file"]);
            f.tag = encoding::detail::string_or(e["tag"]);
            f.integrity = encoding::detail::string_or(e["integrity"]);
            if (!io::detail::valid_fs_name(f.name.as_string_view()) || !io::detail::valid_fs_name(f.fingerprinted.as_string_view()) || f.tag.empty()) {
                return unexpected(detail::manifest_error("an entry without a valid name, file or tag"));
            }
            f.type = detail::content_type_of(f.name.as_string_view());
            const uint64_t size = e["size"].as_uint(0);
            if (size > o.max_bytes - std::min(bytes, o.max_bytes)) {
                return unexpected(detail::manifest_error("more bytes than max_bytes"));
            }
            auto data = built.read_file(f.fingerprinted);
            if (!data) {
                return unexpected(data.error());
            }
            if (data->size() != size) {
                return unexpected(detail::manifest_error("a file whose size is not the manifest's"));
            }
            bytes += size;
            f.bytes = std::move(*data);
            for (auto& v : e["variants"].elements()) {
                const string coding = encoding::detail::string_or(v);
                for (size_t i = 0; i < 3; ++i) {
                    if (coding.as_string_view() == detail::coding_name(detail::variant_coding(i))) {
                        auto vd = built.read_file(string::concat(f.fingerprinted.as_string_view(), detail::coding_suffix(detail::variant_coding(i))));
                        if (!vd) {
                            return unexpected(vd.error());
                        }
                        if (vd->size() > o.max_bytes - std::min(bytes, o.max_bytes)) {
                            return unexpected(detail::manifest_error("more bytes than max_bytes"));
                        }
                        bytes += vd->size();
                        f.variants[i] = std::move(*vd);
                    }
                }
            }
            vector<string> names;
            for (auto& n : e["imports"].elements()) {
                names.push_back(encoding::detail::string_or(n));
            }
            imports.push_back(std::move(names));
            a._s->files.push_back(std::move(f));
        }
        // sorted by name, the imports' names made indices
        std::vector<size_t> order(a._s->files.size());
        for (size_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&](size_t x, size_t y) {
            return a._s->files[x].name.as_string_view() < a._s->files[y].name.as_string_view();
        });
        vector<detail::AssetFile> sorted;
        vector<vector<string>> sorted_imports;
        sorted.reserve(order.size());
        for (size_t i : order) {
            sorted.push_back(std::move(a._s->files[i]));
            sorted_imports.push_back(std::move(imports[i]));
        }
        a._s->files = std::move(sorted);
        for (size_t i = 0; i < a._s->files.size(); ++i) {
            if (i && a._s->files[i - 1].name == a._s->files[i].name) {
                return unexpected(detail::manifest_error("a name twice"));
            }
            for (auto& n : sorted_imports[i]) {
                if (const detail::AssetFile* t = detail::find_file(*a._s, n.as_string_view()); t && t != &a._s->files[i]) {
                    a._s->files[i].imports.push_back(uint32_t(t - a._s->files.data()));
                }
            }
        }
        detail::finish(*a._s, o);
        return a;
    }

    auto assets::build(const io::fs& tree, const io::fs& out, const assets_options& o) -> expected<void, io::error> {
        auto a = load(tree, o);
        if (!a) {
            return unexpected(a.error());
        }
        for (auto& f : a->_s->files) {
            if (auto w = detail::write_all(out, f.fingerprinted, f.bytes.as_slice()); !w) {
                return w;
            }
            for (size_t i = 0; i < 3; ++i) {
                if (!f.variants[i].empty()) {
                    const string name = string::concat(f.fingerprinted.as_string_view(), detail::coding_suffix(detail::variant_coding(i)));
                    if (auto w = detail::write_all(out, name, f.variants[i].as_slice()); !w) {
                        return w;
                    }
                }
            }
        }
        const string manifest = detail::manifest_text(*a->_s);
        return out.write_file("manifest.json", as_bytes(manifest.as_slice()));   // the string its owner (DESIGN 827)
    }

    string assets::url(string_view name) const {
        const auto& f = detail::file_or_throw(_s.get(), name);
        return detail::url_of(_s->prefix.as_string_view(), f.fingerprinted.as_string_view());
    }

    string assets::integrity(string_view name) const {
        return detail::file_or_throw(_s.get(), name).integrity;
    }

    string assets::import_map() const {
        return _s ? _s->import_map : string("{\"imports\":{}}");
    }

    namespace detail {
        // The entry's static imports, transitively, each once, depth first
        // as written: their files
        std::vector<uint32_t> preload_files(const AssetsState* sp, string_view entry) {
            const auto& start = file_or_throw(sp, entry);   // a handle of none: out_of_range
            const AssetsState& s = *sp;
            std::vector<uint32_t> out;
            std::vector<bool> seen(s.files.size());
            seen[size_t(&start - s.files.data())] = true;
            std::vector<std::pair<uint32_t, uint32_t>> stack{{uint32_t(&start - s.files.data()), 0u}};
            while (!stack.empty()) {
                auto& [file, next] = stack.back();
                const auto& imports = s.files[file].imports;
                if (next >= imports.size()) {
                    stack.pop_back();
                    continue;
                }
                const uint32_t t = imports[next++];
                if (seen[t]) {
                    continue;
                }
                seen[t] = true;
                out.push_back(t);
                stack.emplace_back(t, 0u);
            }
            return out;
        }
    }

    vector<string> assets::preload(string_view entry) const {
        vector<string> out;
        for (uint32_t t : detail::preload_files(_s.get(), entry)) {
            out.push_back(detail::url_of(_s->prefix.as_string_view(), _s->files[t].fingerprinted.as_string_view()));
        }
        return out;
    }

    string assets::preload_links(string_view entry) const {
        std::string out;
        for (uint32_t t : detail::preload_files(_s.get(), entry)) {
            const auto& f = _s->files[t];
            // the URL's "&" as the attribute's text writes it (its other
            // bytes are no attribute's: url_path encoded them)
            const string url = detail::url_of(_s->prefix.as_string_view(), f.fingerprinted.as_string_view());
            out += "<link rel=\"modulepreload\" href=\"";
            for (char c : url.as_string_view()) {
                if (c == '&') {
                    out += "&amp;";
                } else {
                    out += c;
                }
            }
            out += "\" integrity=\"";
            out += f.integrity.as_string_view();
            out += "\">";
        }
        return string(std::string_view(out));
    }

    http::headers assets::early_hints(string_view entry) const {
        http::headers h;
        for (auto& u : preload(entry)) {
            h.add("Link", string::concat("<", u.as_string_view(), ">; rel=modulepreload"));
        }
        return h;
    }

    void assets::add_functions(txt::stencil_functions& f) const {
        auto s = _s;
        auto name_of = [](const txt::value& piped, span<const txt::value> args) -> string {
            const txt::value& v = args.size() ? args[0] : piped;
            const string* t = v.text();
            return t ? *t : v.to_string();
        };
        f.add("asset", [s, name_of](const txt::value& piped, span<const txt::value> args) -> txt::value {
            const auto& file = detail::file_or_throw(s.get(), name_of(piped, args));
            return txt::value(detail::url_of(s->prefix.as_string_view(), file.fingerprinted.as_string_view()));
        });
        f.add("integrity", [s, name_of](const txt::value& piped, span<const txt::value> args) -> txt::value {
            return txt::value(detail::file_or_throw(s.get(), name_of(piped, args)).integrity);
        });
        f.add("importmap", [s](const txt::value&, span<const txt::value>) -> txt::value {
            // the map of import_map() as a value: its JSON written by the
            // <script type="importmap"> it stands in
            txt::object imports;
            txt::object integrity;
            if (s) {
                for (auto& file : s->files) {
                    if (detail::importable(file.name.as_string_view())) {
                        const string to = detail::url_of(s->prefix.as_string_view(), file.fingerprinted.as_string_view());
                        imports.set(detail::url_of(s->prefix.as_string_view(), file.name.as_string_view()), txt::value(to));
                        imports.set(file.name, txt::value(to));
                        integrity.set(to, txt::value(file.integrity));
                    }
                }
            }
            txt::object map;
            map.set("imports", imports);
            map.set("integrity", integrity);
            return map;
        });
        f.add("preload", [a = *this, name_of](const txt::value& piped, span<const txt::value> args) -> txt::value {
            return txt::value(a.preload_links(name_of(piped, args)));
        });
    }

    handler assets::serve() const {
        auto s = _s ? _s : make_tracked<detail::AssetsState>();
        return handler([s](request req, response_writer w) {
            detail::answer_asset(*s, req, w);
        });
    }

    size_t assets::size() const noexcept {
        return _s ? _s->files.size() : 0;
    }
}
