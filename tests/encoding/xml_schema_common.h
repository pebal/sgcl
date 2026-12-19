//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the XML Schema tests share: xmllint (libxml2, /usr/bin/xmllint) run
// as the oracle on a schema and documents written to a directory of the
// test's own, and the library's verdicts on the same documents by all three
// paths (a tree, the text, a stream read in small pieces), which must agree.
#pragma once

#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io.h>
#include <tests/common/temp_dir.h>
#include <tests/types.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace xsd_test {
    namespace fs = std::filesystem;
    using namespace sgcl;
    using namespace sgcl::encoding;

    inline const char* const Xmllint = "/usr/bin/xmllint";

    inline bool have_xmllint() {
        return fs::exists(Xmllint);
    }

#define SKIP_WITHOUT_XMLLINT() \
    if (!xsd_test::have_xmllint()) GTEST_SKIP() << "no /usr/bin/xmllint"

    inline void put(const fs::path& p, const std::string& data) {
        fs::create_directories(p.parent_path());
        std::ofstream out(p, std::ios::binary);
        out << data;
    }

    // xmllint's verdicts: whether the schema compiled, and per document
    // whether it validates ("<file> validates" / "fails to validate")
    struct Oracle {
        bool compiled = false;
        std::vector<bool> valid;
        std::string output;
    };

    inline Oracle xmllint(const std::vector<std::pair<std::string, std::string>>& schema_files, const std::vector<std::string>& docs) {
        Oracle o;
        sgcl_test::TempDir dir("xsd");
        for (auto& [name, text] : schema_files) put(dir.path() / name, text);
        std::string cmd = std::string(Xmllint) + " --noout --schema '" + (dir.path() / schema_files[0].first).string() + "'";
        for (size_t i = 0; i < docs.size(); ++i) {
            std::string name = "doc" + std::to_string(i) + ".xml";
            put(dir.path() / name, docs[i]);
            cmd += " '" + (dir.path() / name).string() + "'";
        }
        if (docs.empty()) {
            put(dir.path() / "empty.xml", "<x/>");
            cmd += " '" + (dir.path() / "empty.xml").string() + "'";
        }
        cmd += " 2>&1";
        if (FILE* f = ::popen(cmd.c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) o.output.append(buf, n);
            ::pclose(f);
        }
        o.compiled = o.output.find("failed to compile") == std::string::npos && o.output.find("WXS schema") == std::string::npos;
        for (size_t i = 0; i < docs.size(); ++i) {
            std::string name = (dir.path() / ("doc" + std::to_string(i) + ".xml")).string();
            o.valid.push_back(o.output.find(name + " validates") != std::string::npos);
        }
        return o;
    }

    // A stream of the text in pieces of 1, 2, 3, ... bytes
    struct Pieces {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t at = 0;
        size_t turn = 0;

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t n = std::min({turn % 7 + 1, out.size(), data.size() - at});
            std::memcpy(out.data(), data.data() + at, n);
            at += n;
            ++turn;
            return n;
        }
    };

    // The library's verdict on a document: by its text; the tree's and the
    // stream's must be the same (the first violation's message too)
    struct Ours {
        bool valid = false;
        std::string first;   // the first violation's message
        bool agree = true;
        std::string disagreement;
    };

    // Whether a document has a processing instruction past its XML
    // declaration: white space beside one is left out of a tree read with
    // the default options, so that such a tree holds less than the text
    inline bool has_instruction(const std::string& doc) {
        return doc.find("<?", 1) != std::string::npos;
    }

    inline Ours ours(const xml_schema& s, const std::string& doc) {
        Ours r;
        auto by_text = s.validate(string(doc));
        r.valid = by_text.has_value();
        if (!r.valid) r.first = std::string(by_text.error()[0].message.as_string_view());
        // a tree that keeps every text has the text's verdict; one read with
        // the default options too, unless an instruction had white space
        // beside it left out
        xml::options keep;
        keep.keep_whitespace = true;
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1 && has_instruction(doc)) break;
            auto tree = pass == 0 ? xml::parse(string(doc), keep) : xml::parse(string(doc));
            if (!tree) continue;
            auto by_tree = s.validate(*tree);
            if (by_tree.has_value() != r.valid) {
                r.agree = false;
                r.disagreement += std::string(pass == 0 ? "tree (white space kept): " : " tree: ") + (by_tree ? "valid" : std::string(by_tree.error()[0].message.as_string_view()));
            }
        }
        sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{doc});
        auto by_stream = s.validate(io::reader(p));
        if (by_stream.has_value() != r.valid || (!r.valid && std::string(by_stream.error()[0].message.as_string_view()) != r.first)) {
            r.agree = false;
            r.disagreement += std::string(" stream: ") + (by_stream ? "valid" : std::string(by_stream.error()[0].message.as_string_view()));
        }
        return r;
    }
}
