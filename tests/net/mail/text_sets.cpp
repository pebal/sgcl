//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text form of tls_rpt::report::parse (DESIGN 662): a literal, a char
// array, a char pointer, a std::string, a string, a piece of a string and a
// slice without an owner are each read as the JSON, as the string's form
// reads it; a body as it came (the JSON or its gzip) goes as a
// slice<const byte>, unchanged. Before, a text slice was ambiguous between
// the two, and a std::string did not compile.
#include <tests/types.h>
#include <tests/common/text_kinds.h>
#include <sgcl/net/tls_rpt.h>

#include <string>

using namespace sgcl;
namespace tls_rpt = sgcl::net::tls_rpt;
using sgcl_test::each_text;
using sgcl_test::same_as_string;

namespace {
    // RFC 8460 §4.4's example, its policy's details left out
    const char report_json[] = R"({"organization-name":"Company-X",)"
                               R"("date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-01T23:59:59Z"},)"
                               R"("contact-info":"sts-reporting@company-x.example","report-id":"5065427c-23d3-47ca-b6e0-946ea0e8c4be",)"
                               R"("policies":[{"policy":{"policy-type":"sts","policy-domain":"company-y.example"},)"
                               R"("summary":{"total-successful-session-count":5326,"total-failure-session-count":303}}]})";
}

TEST(MailTextSets_Tests, TlsRptReportParse) {
    auto answers = each_text(report_json, [](const auto& t) {
        auto r = tls_rpt::report::parse(t);
        return r ? std::string(r->organization.as_string_view()) + "/" + std::string(r->id.as_string_view()) : std::string("refused");
    });
    same_as_string(answers);
    EXPECT_EQ(answers[sgcl_test::StringKind], "Company-X/5065427c-23d3-47ca-b6e0-946ea0e8c4be");
    // a text is JSON, as a string is; its gzip is read only as bytes
    auto r = tls_rpt::report::parse(report_json);
    ASSERT_TRUE(r);
    auto gz = r->to_gzip();
    std::string gz_text(reinterpret_cast<const char*>(gz.data()), gz.size());
    EXPECT_FALSE(tls_rpt::report::parse(string(gz_text)));
    EXPECT_FALSE(tls_rpt::report::parse(gz_text));
    EXPECT_EQ(tls_rpt::report::parse(slice<const byte>(gz)).value(), *r);
}
