//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/xml_names.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/encoding/detail/xml_names.h>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    uint8_t xml_qname_kind(std::string_view s) noexcept {
        if (s.empty()) {
            return XmlNameWrong;
        }
        const char* p = s.data();
        const char* e = p + s.size();
        uint8_t kind = XmlNamePlain;
        if (uint8_t(*p) < 0x80) {
            char32_t c = char32_t(uint8_t(*p));
            if (!xml_name_start(c)) {
                return XmlNameWrong;
            }
            kind = c == 'x' ? XmlNameX : XmlNamePlain;
            ++p;
        } else {
            auto r = xml_rune(p, e);
            if (!r.width || !xml_name_start(r.c)) {
                return XmlNameWrong;
            }
            p += r.width;
        }
        while (p < e) {
            char32_t c;
            uint32_t w;
            if (uint8_t(*p) < 0x80) {
                c = char32_t(uint8_t(*p));
                w = 1;
            } else {
                auto r = xml_rune(p, e);
                if (!r.width) {
                    return XmlNameWrong;
                }
                c = r.c;
                w = r.width;
            }
            if (!xml_name_char(c)) {
                return XmlNameWrong;
            }
            p += w;
        }
        return xml_qname_of_name(s) ? kind : uint8_t(XmlNameWrong);
    }

    const char* xml_declaration_wrong(std::string_view name, std::string_view uri) noexcept {
        bool default_declaration = name == "xmlns";
        if (!default_declaration && !name.starts_with("xmlns:")) {
            return nullptr;
        }
        std::string_view prefix = default_declaration ? std::string_view() : name.substr(6);
        if (prefix == "xmlns") {
            return "the prefix xmlns cannot be declared";
        }
        if (prefix == "xml" && uri != XmlNamespace) {
            return "the prefix xml is bound to its own namespace alone";
        }
        if (prefix != "xml" && uri == XmlNamespace) {
            return "only the prefix xml is bound to the XML namespace";
        }
        if (uri == XmlnsNamespace) {
            return "nothing is bound to the xmlns namespace";
        }
        if (!default_declaration && uri.empty()) {
            return "a prefix cannot be undeclared in XML 1.0 (xmlns:p=\"\")";
        }
        return nullptr;
    }
}
