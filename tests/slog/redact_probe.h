//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The values the redaction looks into when a handler reads them (module
// review D4, DESIGN 1005), for the tests of each handler kind: a key on the
// default list inside a map, inside a described type in a container, inside
// a document (a described type's field and an attribute's own value). Each
// secret is a text found nowhere else in the record, so that a test reads
// every value a handler can read and looks for the four of them
#pragma once

#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/slog/logger.h>

#include <string>

namespace slog_test {
    struct Cred {
        sgcl::string user;
        sgcl::string password;

        void describe(sgcl::field_list& f) {
            f.add("user", user);
            f.add("password", password);
        }
    };

    struct Probe {
        sgcl::sorted_map<sgcl::string, sgcl::string> headers;
        sgcl::vector<Cred> creds;
        sgcl::encoding::json body;

        void describe(sgcl::field_list& f) {
            f.add("headers", headers);
            f.add("creds", creds);
            f.add("body", body);
        }
    };

    // headers' Authorization, a Cred's password, body's Token, the
    // attribute document's cookie
    inline constexpr const char* ProbeSecrets[] = {"h3ad3r", "cr3d", "b0dy", "d0c"};

    inline Probe probe() {
        Probe p;
        p.headers[sgcl::string("Authorization")] = sgcl::string("Bearer h3ad3r");
        p.headers[sgcl::string("Accept")] = sgcl::string("*/*");
        p.creds.push_back(Cred{sgcl::string("ann"), sgcl::string("cr3d")});
        p.body = sgcl::encoding::json::parse(R"({"list":[{"Token":"b0dy"}],"n":1})").value();
        return p;
    }

    // The document given as an attribute's own value; its text with the
    // member on the list holding the mark: the value replaced, the rest
    // as compact JSON writes it (RFC 8259, no spaces)
    inline sgcl::encoding::json probe_document() {
        return sgcl::encoding::json::parse(R"({"user":"ann","cookie":"d0c"})").value();
    }

    inline constexpr const char* ProbeDocumentRedacted = R"({"user":"ann","cookie":"[REDACTED]"})";

    // Everything a handler reads of an attribute: its value's text() and
    // json(), a string's as_string(), a group's own text() and json() and
    // each of its attributes the same way
    inline void read_all(const sgcl::slog::attr& a, std::string& out) {
        sgcl::slog::value v = a.value();
        out += std::string(a.key().data(), a.key().size());
        out += '=';
        out += v.text().str();
        out += ' ';
        out += v.json().str();
        out += '\n';
        if (v.type() == sgcl::slog::value::kind::string) {
            out += v.as_string().str();
            out += '\n';
        }
        if (v.type() == sgcl::slog::value::kind::group) {
            for (sgcl::slog::attr c : v.as_group()) {
                read_all(c, out);
            }
        }
    }

    inline std::string read_all(const sgcl::slog::record& r) {
        std::string out;
        for (sgcl::slog::attr a : r) {
            read_all(a, out);
        }
        return out;
    }

    // The secrets of ProbeSecrets found in s
    inline std::string probe_leaks(const std::string& s) {
        std::string found;
        for (const char* secret : ProbeSecrets) {
            if (s.find(secret) != std::string::npos) {
                found += std::string(found.empty() ? "" : " ") + secret;
            }
        }
        return found;
    }
}
