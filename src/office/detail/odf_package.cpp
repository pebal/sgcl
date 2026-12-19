//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/compress/zip.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/office/error.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/opc.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    expected<std::string, error> odf_mimetype(const compress::zip::archive& z, const PartLimits& l) {
        PartLimits small = l;
        small.max_part_bytes = std::min<uint64_t>(l.max_part_bytes, 256);
        auto e = z.find(string("mimetype"));
        if (!e) {
            return std::string();
        }
        auto text = read_part(z, small, "mimetype");
        if (!text) {
            if (text.error().why() == error::reason::limit_exceeded) {
                return std::string();   // longer than any mimetype: none the module reads
            }
            return unexpected<error>(text.error());
        }
        return text->value_or(std::string());
    }

    std::string odf_manifest_xml(std::string_view mimetype, const std::vector<std::pair<std::string, std::string>>& parts) {
        std::string out = XmlHead;
        out += "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
               "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"";
        put_xml(out, mimetype, true, false);
        out += "\"/>";
        for (auto& [path, type] : parts) {
            out += "<manifest:file-entry manifest:full-path=\"";
            put_xml(out, path, true, false);
            out += "\" manifest:media-type=\"";
            put_xml(out, type, true, false);
            out += "\"/>";
        }
        out += "</manifest:manifest>";
        return out;
    }

    compress::zip::entry as_in_file(const compress::zip::entry& in, compress::zip::method m) {
        compress::zip::entry e;
        e.name = in.name;
        e.comment = in.comment;
        e.modified = in.modified;
        e.mode = in.mode;
        e.method = m;
        return e;
    }

    namespace {
        constexpr size_t MaxZipText = 65535;   // a zip record's 16-bit length of a name or a comment (APPNOTE 4.3.7, 4.3.12)
    }

    expected<void, error> odf_rewritable(const compress::zip::entry& e) {
        std::string_view name = e.name.as_string_view();
        if (!sgcl::utf8::valid(name) || !sgcl::utf8::valid(e.comment.as_string_view())) {
            return unexpected<error>(make_error(error::reason::corrupt, name, {}, "an entry's name or comment that is not UTF-8 under the zip's UTF-8 flag"));
        }
        if (!e.is_local()) {
            return unexpected<error>(make_error(error::reason::corrupt, name, {}, "an entry's name that leaves the package (absolute, a '..' above its start, a '\\' or a NUL)"));
        }
        // valid data the zip record cannot hold again: a name or comment
        // without the UTF-8 flag, read as code page 437 and given as UTF-8
        // (up to three bytes a byte), past the 65535 bytes of its length field
        if (name.size() > MaxZipText || e.comment.size() > MaxZipText) {
            return unexpected<error>(make_error(error::reason::unsupported, name, {},
                                                "an entry's name or comment longer than 65535 bytes as UTF-8 (code page 437 without the UTF-8 flag), which a zip record cannot hold"));
        }
        return {};
    }
}
