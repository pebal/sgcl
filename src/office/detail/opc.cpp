//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/compress/zip.h>
#include <sgcl/core/expected.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/office/error.h>
#include <src/office/detail/opc.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    bool Relationship::type_ends_with(std::string_view s) const noexcept {
        std::string_view t = type;
        if (t.size() < s.size() + 1) {
            return false;
        }
        return t.substr(t.size() - s.size()) == s && t[t.size() - s.size() - 1] == '/';
    }

    std::string rels_part_of(std::string_view part) {
        size_t slash = part.rfind('/');
        std::string dir = slash == std::string_view::npos ? std::string() : std::string(part.substr(0, slash + 1));
        std::string name(slash == std::string_view::npos ? part : part.substr(slash + 1));
        return dir + "_rels/" + name + ".rels";
    }

    std::string directory_of(std::string_view part) {
        size_t slash = part.rfind('/');
        return slash == std::string_view::npos ? std::string() : std::string(part.substr(0, slash + 1));
    }

    std::string resolve_target(std::string_view directory, std::string_view target) {
        std::string path;
        if (!target.empty() && target[0] == '/') {
            path = std::string(target.substr(1));
        } else {
            path = std::string(directory) + std::string(target);
        }
        // the dot segments resolved
        std::vector<std::string> parts;
        size_t i = 0;
        while (i <= path.size()) {
            size_t e = path.find('/', i);
            if (e == std::string::npos) {
                e = path.size();
            }
            std::string seg = path.substr(i, e - i);
            if (seg == "..") {
                if (!parts.empty()) {
                    parts.pop_back();
                }
            } else if (!seg.empty() && seg != ".") {
                parts.push_back(seg);
            }
            i = e + 1;
        }
        std::string out;
        for (size_t k = 0; k < parts.size(); ++k) {
            if (k) {
                out += '/';
            }
            out += parts[k];
        }
        return out;
    }

    expected<std::vector<Relationship>, error> read_relationships(const compress::zip::archive& z, const PartLimits& l, std::string_view rels_part,
                                                                  std::string_view source_dir) {
        std::vector<Relationship> out;
        auto s = open_part(z, l, rels_part);
        if (!s) {
            return unexpected<error>(s.error());
        }
        if (!*s) {
            return out;
        }
        encoding::xml::reader r((*s)->in, part_xml_options());
        while (auto t = r.next()) {
            if (t->type() != encoding::xml::token::kind::start_element || t->local_name().as_string_view() != "Relationship") {
                continue;
            }
            Relationship rel;
            for (const auto& a : t->attributes()) {
                auto n = a.name.as_string_view();
                if (n == "Id") {
                    rel.id = std::string(a.value.as_string_view());
                } else if (n == "Type") {
                    rel.type = std::string(a.value.as_string_view());
                } else if (n == "Target") {
                    rel.target = std::string(a.value.as_string_view());
                } else if (n == "TargetMode") {
                    rel.external = a.value.as_string_view() == "External";
                }
            }
            if (!rel.external) {
                rel.target = resolve_target(source_dir, rel.target);
            }
            if (out.size() >= 65536) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, rels_part, {}, "more than 65 536 relationships"));
            }
            out.push_back(std::move(rel));
        }
        if (r.last_error()) {
            return unexpected<error>(part_error(rels_part, r, (*s)->guard.get()));
        }
        return out;
    }

    std::string relationships_xml(const std::vector<Relationship>& rels) {
        std::string out = XmlHead;
        out += "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
        for (auto& r : rels) {
            out += "<Relationship Id=\"";
            put_xml(out, r.id, true, false);
            out += "\" Type=\"";
            put_xml(out, r.type, true, false);
            out += "\" Target=\"";
            put_xml(out, r.target, true, false);
            out += '"';
            if (r.external) {
                out += " TargetMode=\"External\"";
            }
            out += "/>";
        }
        out += "</Relationships>";
        return out;
    }

    std::string content_types_xml(const std::vector<std::pair<std::string, std::string>>& overrides) {
        std::string out = XmlHead;
        out += "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
               "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
               "<Default Extension=\"xml\" ContentType=\"application/xml\"/>";
        for (auto& [part, type] : overrides) {
            out += "<Override PartName=\"/";
            put_xml(out, part, true, false);
            out += "\" ContentType=\"";
            put_xml(out, type, true, false);
            out += "\"/>";
        }
        out += "</Types>";
        return out;
    }
}
