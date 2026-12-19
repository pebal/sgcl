//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JSON on files: json::load and save, typed and not, and their tasks; YAML's,
// TOML's, dotenv's, INI's, iCalendar's and vCard's load and save, the document as to_string writes
// it. A
// file saved holds what stringify (or to_string) writes, with a new line
// after it, and loads back to the same value; a file that does not open is
// errc::io with io's error inside; a text that does not parse is parse's
// error. The errors of a file of json, xml and csv that does not open,
// read or write have no place; the errors of its text keep theirs. Every
// save over a file the system stops half-way: what is left at the path.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/encoding/document_values.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <span>
#include <sstream>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>

#include <csignal>
#include <functional>
#endif

namespace {
    using namespace sgcl;
    using encoding::json;

    struct server {
        string host = "localhost";
        int64_t port = 8080;
        bool tls = false;

        void describe(field_list& f) {
            f.add("host", host);
            f.add("port", port);
            f.add("tls", tls);
        }

        friend bool operator==(const server&, const server&) = default;
    };

    struct Scratch {
        std::string dir;

        Scratch() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_encoding_files_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            std::filesystem::create_directories(dir);
        }

        ~Scratch() {
            std::filesystem::remove_all(dir);
        }

        string operator/(const std::string& name) const {
            return string(dir + "/" + name);
        }
    };

    std::string text_of(const string& path) {
        std::ifstream in(std::string(path.as_string_view()), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
}

TEST(EncodingFiles_Tests, Json) {
    Scratch s;
    server cfg{"example.com", 443, true};
    ASSERT_TRUE(json::save(s / "cfg.json", cfg));
    EXPECT_EQ(text_of(s / "cfg.json"), std::string(json::stringify(cfg)->as_string_view()) + "\n");
    auto back = json::load<server>(s / "cfg.json");
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, cfg);
    auto tree = json::load(s / "cfg.json");
    ASSERT_TRUE(tree);
    EXPECT_EQ(std::string_view(exact_string((*tree)["host"]).value()), "example.com");
    ASSERT_TRUE(tree->save(s / "tree.json"));
    EXPECT_EQ(text_of(s / "tree.json"), text_of(s / "cfg.json"));

    auto missing = json::load(s / "none.json");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), encoding::errc::io);
    ASSERT_TRUE(missing.error().io_error());
    EXPECT_TRUE(missing.error().io_error()->is_not_found());
    ASSERT_TRUE(io::write_file(s / "bad.json", string("{\"host\": ")));
    auto bad = json::load<server>(s / "bad.json");
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().code(), encoding::errc::io);
}

TEST(EncodingFiles_Tests, JsonTasks) {
    Scratch s;
    auto t = [](string dir) -> async::task<bool> {
        server cfg{"example.com", 443, true};
        bool ok = bool(co_await json::async_save(dir + "/a.json", cfg));
        auto j = co_await json::async_load<server>(dir + "/a.json");
        ok = ok && j && *j == cfg;
        auto tree = co_await json::async_load(dir + "/a.json");
        ok = ok && tree && co_await tree->async_save(dir + "/b.json");
        co_return ok;
    }(string(s.dir));
    EXPECT_TRUE(t.wait());
    EXPECT_EQ(text_of(s / "a.json"), text_of(s / "b.json"));
}

// A task's save keeps what it writes (DESIGN 677, the audit coreaudit-data
// C1): records or a value that view memory without owning it (a std::span,
// a slice without its owner, an adaptor of std::views, a std::string_view,
// rows of std::string_view or const char*) are made owned when async_save is
// called, before the task starts, so the file holds them as they were at the
// call, whatever the caller does to its memory before the job runs on the
// blocking pool. The old forms kept the view in the lazy task and its pool
// job read the caller's memory as it was then (the audit's probe: a span over
// a vector freed and reused before wait() wrote -1,-1 in every row). The
// caller's data is changed here, not freed, so that the old code fails
// without undefined behaviour. The expected texts: CSV as RFC 4180 and the
// writer write them (a header of the fields' names, a record a line, \n);
// JSON and XML as the synchronous save of an owned copy writes them
namespace {
    struct tally {
        int64_t id = 0;
        int64_t n = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("n", n);
        }
    };

    std::string visits_text(size_t count, int64_t id, int64_t n) {
        std::string t = "id,n\n";
        for (size_t i = 0; i < count; ++i) {
            t += std::to_string(id) + "," + std::to_string(n) + "\n";
        }
        return t;
    }
}

TEST(EncodingFiles_Tests, CsvAsyncSaveOwnsItsRecords) {
    using encoding::csv;
    Scratch s;
    std::vector<tally> v(1000, tally{7, 7});
    const std::string sevens = visits_text(1000, 7, 7);

    auto by_span = csv::async_save(s / "span.csv", std::span<const tally>(v));
    auto by_slice = csv::async_save(s / "slice.csv", sgcl::vector<tally>(from_range, v).as_slice());
    auto by_view = csv::async_save(s / "view.csv", v | std::views::take(3));
    auto by_mapped = csv::async_save(s / "mapped.csv", std::span<const tally>(v), mapper_view<tally>({{"n", &tally::n}}));
    std::fill(v.begin(), v.end(), tally{-1, -1});   // the caller's memory changed before the tasks run
    ASSERT_TRUE(by_span.wait());
    ASSERT_TRUE(by_slice.wait());
    ASSERT_TRUE(by_view.wait());
    ASSERT_TRUE(by_mapped.wait());
    EXPECT_EQ(text_of(s / "span.csv"), sevens);
    EXPECT_EQ(text_of(s / "slice.csv"), sevens);
    EXPECT_EQ(text_of(s / "view.csv"), visits_text(3, 7, 7));
    std::string mapped = "n\n";
    for (int i = 0; i < 1000; ++i) {
        mapped += "7\n";
    }
    EXPECT_EQ(text_of(s / "mapped.csv"), mapped);

    // rows of texts that view the caller's characters
    std::string a = "alpha", b = "beta, gamma";
    std::vector<std::array<std::string_view, 2>> views{{std::string_view(a), std::string_view(b)}};
    std::vector<std::array<const char*, 2>> pointers{{a.c_str(), b.c_str()}};
    vector<vector<string_slice>> slices;
    slices.push_back(vector<string_slice>{string(a).as_slice(), string(b).as_slice()});
    auto by_views = csv::async_save(s / "views.csv", views);
    auto by_pointers = csv::async_save(s / "pointers.csv", pointers);
    auto by_slices = csv::async_save(s / "slices.csv", slices);
    a[0] = 'X';
    b[0] = 'Y';
    ASSERT_TRUE(by_views.wait());
    ASSERT_TRUE(by_pointers.wait());
    ASSERT_TRUE(by_slices.wait());
    EXPECT_EQ(text_of(s / "views.csv"), "alpha,\"beta, gamma\"\n");
    EXPECT_EQ(text_of(s / "pointers.csv"), "alpha,\"beta, gamma\"\n");
    EXPECT_EQ(text_of(s / "slices.csv"), "alpha,\"beta, gamma\"\n");

    // the boundaries: an empty span and an empty slice write an empty file;
    // a slice with its owner and owning records are written as they are
    std::vector<tally> none;
    ASSERT_TRUE(csv::async_save(s / "empty.csv", std::span<const tally>(none)).wait());
    ASSERT_TRUE(csv::async_save(s / "empty2.csv", slice<const tally>()).wait());
    EXPECT_EQ(text_of(s / "empty.csv"), "");
    EXPECT_EQ(text_of(s / "empty2.csv"), "");
    vector<tally> owned;
    owned.push_back(tally{1, 2});
    ASSERT_TRUE(csv::async_save(s / "owned.csv", owned.as_slice()).wait());
    ASSERT_TRUE(csv::async_save(s / "owned2.csv", owned).wait());
    EXPECT_EQ(text_of(s / "owned.csv"), visits_text(1, 1, 2));
    EXPECT_EQ(text_of(s / "owned2.csv"), visits_text(1, 1, 2));
    vector<vector<string>> table;
    table.push_back(vector<string>{"x", "y"});
    ASSERT_TRUE(csv::async_save(s / "table.csv", table).wait());
    EXPECT_EQ(text_of(s / "table.csv"), "x,y\n");

    // what the forms keep: owned records as they are, the rest owned
    static_assert(std::is_same_v<decltype(encoding::detail::task_range(std::declval<std::span<const tally>&>())), vector<tally>>);
    static_assert(std::is_same_v<decltype(encoding::detail::task_value(std::declval<std::span<const tally>&>())), std::span<const tally>>);   // json and xml refuse a span themselves
    static_assert(std::is_same_v<decltype(encoding::detail::task_value(std::declval<slice<const tally>&>())), slice<const tally>>);
    static_assert(std::is_same_v<decltype(encoding::detail::task_value(std::declval<std::string_view&>())), string>);
    static_assert(std::is_same_v<decltype(encoding::detail::task_value(std::declval<vector<tally>&>())), vector<tally>>);
    static_assert(noexcept(csv::async_save(string(), std::span<const tally>())));
    static_assert(!noexcept(csv::async_save(string(), v | std::views::transform([](const tally& x) { return x; }))));
}

// The view form takes records of a type without describe, as save's does
// (the review of DESIGN 677, D1: the first version took such a record for a
// row of texts and did not compile): an owning vector moved, a span copied,
// the caller's memory changed before the task runs. Expected: a header of
// the view's one name, then a line a record (the writer's form)
namespace {
    struct bare {
        int64_t a = 0;
        int64_t b = 0;
    };
}

TEST(EncodingFiles_Tests, CsvAsyncSaveTakesRecordsWithoutDescribe) {
    using encoding::csv;
    Scratch s;
    auto view = mapper_view<bare>({{"a", &bare::a}});
    std::vector<bare> v(3, bare{7, 7});
    auto by_vector = csv::async_save(s / "vector.csv", v, view);
    auto by_span = csv::async_save(s / "span.csv", std::span<const bare>(v), view);
    auto by_view = csv::async_save(s / "view.csv", v | std::views::take(2), view);
    std::fill(v.begin(), v.end(), bare{-1, -1});
    ASSERT_TRUE(by_vector.wait());
    ASSERT_TRUE(by_span.wait());
    ASSERT_TRUE(by_view.wait());
    EXPECT_EQ(text_of(s / "vector.csv"), "a\n7\n7\n7\n");
    EXPECT_EQ(text_of(s / "span.csv"), "a\n7\n7\n7\n");
    EXPECT_EQ(text_of(s / "view.csv"), "a\n7\n7\n");
    ASSERT_TRUE(csv::save(s / "sync.csv", std::vector<bare>(3, bare{7, 7}), view));
    EXPECT_EQ(text_of(s / "sync.csv"), text_of(s / "vector.csv"));
    static_assert(noexcept(csv::async_save(string(), std::span<const bare>(), view)));
}

// json and xml write a text that views memory (a std::string_view, a slice
// without its owner) and refuse what else views it as save does (a span at
// compile time, an adaptor of std::views at run time: no default view; XML
// has no element for a list of its own): their task's value is made owned
// for the texts and moved into the job as it is otherwise
TEST(EncodingFiles_Tests, JsonAndXmlAsyncSaveOwnTheirValue) {
    using encoding::xml;
    Scratch s;
    std::string text = "abc";
    auto j_text = json::async_save(s / "text.json", std::string_view(text));
    auto j_slice = json::async_save(s / "slice.json", string(text).as_slice());
    server cfg{"example.com", 443, true};
    auto j_value = json::async_save(s / "value.json", cfg);
    auto x_value = xml::async_save(s / "value.xml", "server", cfg);
    text[0] = 'X';
    cfg.port = 1;
    ASSERT_TRUE(j_text.wait());
    ASSERT_TRUE(j_slice.wait());
    ASSERT_TRUE(j_value.wait());
    ASSERT_TRUE(x_value.wait());
    EXPECT_EQ(text_of(s / "text.json"), "\"abc\"\n");
    EXPECT_EQ(text_of(s / "slice.json"), "\"abc\"\n");
    cfg.port = 443;
    ASSERT_TRUE(json::save(s / "value_ref.json", cfg));
    ASSERT_TRUE(xml::save(s / "value_ref.xml", "server", cfg));
    EXPECT_EQ(text_of(s / "value.json"), text_of(s / "value_ref.json"));
    EXPECT_EQ(text_of(s / "value.xml"), text_of(s / "value_ref.xml"));

    // the boundaries: an empty text, a slice with its owner kept as it is
    auto empty = json::async_save(s / "empty.json", std::string_view());
    string owned("owned");
    auto with_owner = json::async_save(s / "owner.json", owned.as_slice());
    ASSERT_TRUE(empty.wait());
    ASSERT_TRUE(with_owner.wait());
    EXPECT_EQ(text_of(s / "empty.json"), "\"\"\n");
    EXPECT_EQ(text_of(s / "owner.json"), "\"owned\"\n");
    static_assert(noexcept(json::async_save(string(), std::string_view())));
    static_assert(noexcept(xml::async_save(string(), string(), cfg)) == std::is_nothrow_move_constructible_v<server>);
}

// xml's save and async_save take one set of texts as the element's value
// (DESIGN 672, the review's Q1): a string_view (std's view), a text slice
// (with its owner and without), a literal, an array of char, a char pointer
// (a null one the empty text), each written as the string of the
// same characters is (the reference save beside them). async_save copies a
// view, an unowned slice and a pointer in the plain call: the caller's buffer
// overwritten right after the call does not reach the file
TEST(EncodingFiles_Tests, XmlSaveAndAsyncSaveTakeEveryText) {
    using encoding::xml;
    Scratch s;
    ASSERT_TRUE(xml::save(s / "ref.xml", "t", string("abc")));
    ASSERT_TRUE(xml::save(s / "ref_empty.xml", "t", string()));
    const std::string want = text_of(s / "ref.xml");
    const std::string empty = text_of(s / "ref_empty.xml");
    std::string text = "abc";
    char array[4] = {'a', 'b', 'c', '\0'};
    char full[3] = {'a', 'b', 'c'};
    const char* pointer = text.c_str();
    const char* null = nullptr;
    string owned("abc");
    // save
    ASSERT_TRUE(xml::save(s / "s1.xml", "t", std::string_view(text)));
    ASSERT_TRUE(xml::save(s / "s3.xml", "t", "abc"));
    ASSERT_TRUE(xml::save(s / "s4.xml", "t", array));
    ASSERT_TRUE(xml::save(s / "s5.xml", "t", full));                        // to the array's end
    ASSERT_TRUE(xml::save(s / "s6.xml", "t", pointer));
    ASSERT_TRUE(xml::save(s / "s7.xml", "t", owned.as_slice()));
    ASSERT_TRUE(xml::save(s / "s8.xml", "t", string(text).as_slice()));
    ASSERT_TRUE(xml::save(s / "s9.xml", "t", null));
    for (const char* f : {"s1.xml", "s3.xml", "s4.xml", "s5.xml", "s6.xml", "s7.xml", "s8.xml"}) {
        EXPECT_EQ(text_of(s / f), want) << f;
    }
    EXPECT_EQ(text_of(s / "s9.xml"), empty);
    // async_save, the caller's memory changed before the tasks run
    auto a1 = xml::async_save(s / "a1.xml", "t", std::string_view(text));
    auto a3 = xml::async_save(s / "a3.xml", "t", "abc");
    auto a4 = xml::async_save(s / "a4.xml", "t", array);
    auto a6 = xml::async_save(s / "a6.xml", "t", pointer);
    auto a7 = xml::async_save(s / "a7.xml", "t", owned.as_slice());
    auto a8 = xml::async_save(s / "a8.xml", "t", string(text).as_slice());
    auto a9 = xml::async_save(s / "a9.xml", "t", null);
    text[0] = 'X';
    array[0] = 'Y';
    for (auto* t : {&a1, &a3, &a4, &a6, &a7, &a8, &a9}) {
        ASSERT_TRUE(t->wait());
    }
    for (const char* f : {"a1.xml", "a3.xml", "a4.xml", "a6.xml", "a7.xml", "a8.xml"}) {
        EXPECT_EQ(text_of(s / f), want) << f;
    }
    EXPECT_EQ(text_of(s / "a9.xml"), empty);
    static_assert(std::is_same_v<decltype(encoding::detail::task_value(std::declval<const char*&>())), string>);
    static_assert(noexcept(xml::async_save(string(), string(), "abc")));
}

// A char array with no NUL is read to its end and never past it (RULES 4), by
// save and by async_save alike: async_save takes an array by reference and
// copies it in the plain call as save reads it (the first form of Q1 took it
// by value, a pointer, and read on into the bytes after it). Expected: the
// text of the array's three characters, as the save of string("abc") writes it
namespace {
    struct brim {
        char text[3];
        char after[4];
    };
}

TEST(EncodingFiles_Tests, AnArrayWithoutNulIsReadToItsEnd) {
    using encoding::xml;
    Scratch s;
    brim b = {{'a', 'b', 'c'}, {'x', 'y', 'z', '\0'}};
    ASSERT_TRUE(xml::save(s / "ref.xml", "t", string("abc")));
    ASSERT_TRUE(xml::save(s / "save.xml", "t", b.text));
    auto task = xml::async_save(s / "async.xml", "t", b.text);
    b.text[0] = 'X';   // the caller's array changed after the call
    ASSERT_TRUE(task.wait());
    EXPECT_EQ(text_of(s / "save.xml"), text_of(s / "ref.xml"));
    EXPECT_EQ(text_of(s / "async.xml"), text_of(s / "ref.xml"));
    // json writes a C text as a string, the same in both forms
    ASSERT_TRUE(json::save(s / "ref.json", string("abc")));
    b.text[0] = 'a';
    ASSERT_TRUE(json::save(s / "save.json", b.text));
    auto jtask = json::async_save(s / "async.json", b.text);
    b.text[0] = 'X';
    ASSERT_TRUE(jtask.wait());
    EXPECT_EQ(text_of(s / "save.json"), text_of(s / "ref.json"));
    EXPECT_EQ(text_of(s / "async.json"), text_of(s / "ref.json"));
    const char* null = nullptr;
    ASSERT_TRUE(json::save(s / "null.json", null));
    EXPECT_EQ(text_of(s / "null.json"), "\"\"\n");
    ASSERT_TRUE(json::save(s / "lit.json", "abc"));
    EXPECT_EQ(text_of(s / "lit.json"), text_of(s / "ref.json"));
}

// An error that did not come from the text has no place: a file that does
// not open, cannot be read or written says the stream's error alone, not
// "offset 0"; an error of the text keeps its line and column
TEST(EncodingFiles_Tests, ErrorsOutsideTheTextHaveNoPlace) {
    using encoding::csv;
    using encoding::xml;
    Scratch s;
    auto placeless = [](const encoding::error& e) {
        auto m = std::string(e.message().as_string_view());
        EXPECT_EQ(e.code(), encoding::errc::io) << m;
        EXPECT_TRUE(e.io_error()) << m;
        EXPECT_EQ(e.offset(), 0u) << m;
        EXPECT_EQ(e.line(), 0u) << m;
        EXPECT_EQ(e.column(), 0u) << m;
        EXPECT_EQ(m.rfind("input/output error: ", 0), 0u) << m;
    };

    // open
    placeless(json::load(s / "none.json").error());
    placeless(json::load<server>(s / "none.json").error());
    placeless(xml::load(s / "none.xml").error());
    placeless(xml::load<server>(s / "none.xml").error());
    placeless(csv::load<server>(s / "none.csv").error());

    // read: a directory opens and does not read
    std::filesystem::create_directories(s.dir + "/dir");
    auto dir = s / "dir";
    if (io::open(dir)) {
        placeless(json::load(dir).error());
        placeless(json::load<server>(dir).error());
        placeless(xml::load(dir).error());
        placeless(xml::load<server>(dir).error());
        placeless(csv::load<server>(dir).error());
    }

    // write: a file in a directory that is not there
    server cfg;
    placeless(json::save(s / "no/cfg.json", cfg).error());
    placeless(json(1).save(s / "no/cfg.json").error());
    placeless(xml::save(s / "no/cfg.xml", "server", cfg).error());
    placeless(xml::text_node("t").save(s / "no/cfg.xml").error());
    placeless(csv::save(s / "no/cfg.csv", vector<server>{cfg}).error());
    placeless(encoding::yaml::load(s / "none.yaml").error());
    placeless(encoding::toml::load(s / "none.toml").error());
    placeless(encoding::yaml(1).save(s / "no/cfg.yaml").error());
    placeless(encoding::toml().save(s / "no/cfg.toml").error());
    placeless(encoding::dotenv::load(s / "none.env").error());
    placeless(encoding::ini::load(s / "none.ini").error());
    placeless(encoding::dotenv().save(s / "no/.env").error());
    placeless(encoding::ini().save(s / "no/cfg.ini").error());
    placeless(encoding::icalendar::load(s / "none.ics").error());
    placeless(encoding::vcard::load(s / "none.vcf").error());
    placeless(encoding::vcard::load_all(s / "none.vcf").error());
    placeless(encoding::icalendar().save(s / "no/a.ics").error());
    placeless(encoding::vcard().save(s / "no/a.vcf").error());

    // the text's own errors keep their place
    ASSERT_TRUE(io::write_file(s / "bad.json", string("{\"host\": ")));
    EXPECT_EQ(std::string(json::load(s / "bad.json").error().message().as_string_view()), "1:10: unexpected end of input, expected a value");
    ASSERT_TRUE(io::write_file(s / "bad.xml", string("<a>\n<b></a>")));
    auto x = xml::load(s / "bad.xml");
    ASSERT_FALSE(x);
    EXPECT_EQ(x.error().line(), 2u);
    ASSERT_TRUE(io::write_file(s / "bad.csv", string("host,port,tls\nexample.com,x\"y,true\n")));
    auto c = csv::load<server>(s / "bad.csv");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().line(), 2u);
    ASSERT_TRUE(io::write_file(s / "bad.toml", string("a = 1\nb = ")));
    EXPECT_EQ(std::string(encoding::toml::load(s / "bad.toml").error().message().as_string_view()), "2:5: a value expected");
    ASSERT_TRUE(io::write_file(s / "bad.yaml", string("a: 1\nb: [")));
    EXPECT_EQ(encoding::yaml::load(s / "bad.yaml").error().line(), 2u);
}

TEST(EncodingFiles_Tests, YamlAndToml) {
    using encoding::toml;
    using encoding::yaml;
    Scratch s;
    yaml y = yaml::mapping({{"host", "example.com"}, {"ports", yaml::sequence({80, 443})}});
    ASSERT_TRUE(y.save(s / "cfg.yaml"));
    EXPECT_EQ(text_of(s / "cfg.yaml"), std::string(y.to_string().as_string_view()));   // as written, no line added
    auto ly = yaml::load(s / "cfg.yaml");
    ASSERT_TRUE(ly);
    EXPECT_EQ(*ly, y);
    toml t = toml::table({{"host", "example.com"}, {"server", toml::table({{"port", 8080}})}});
    ASSERT_TRUE(t.save(s / "cfg.toml"));
    EXPECT_EQ(text_of(s / "cfg.toml"), std::string(t.to_string().as_string_view()));
    auto lt = toml::load(s / "cfg.toml");
    ASSERT_TRUE(lt);
    EXPECT_EQ(*lt, t);
    EXPECT_THROW((void)toml(1).save(s / "x.toml"), invalid_argument);   // a document is a table
    ASSERT_TRUE(yaml().save(s / "empty.yaml"));
    EXPECT_TRUE(yaml::load(s / "empty.yaml")->is_null());
    ASSERT_TRUE(toml().save(s / "empty.toml"));
    EXPECT_EQ(text_of(s / "empty.toml"), "");
    EXPECT_TRUE(toml::load(s / "empty.toml")->empty());
    auto task = [](string dir) -> async::task<bool> {
        toml t = toml::table({{"a", 1}});
        bool ok = bool(co_await t.async_save(dir + "/a.toml"));
        auto back = co_await toml::async_load(dir + "/a.toml");
        ok = ok && back && *back == t;
        yaml y = yaml::sequence({1, 2});
        ok = ok && co_await y.async_save(dir + "/a.yaml");
        auto yb = co_await yaml::async_load(dir + "/a.yaml");
        co_return ok && yb && *yb == y;
    }(string(s.dir));
    EXPECT_TRUE(task.wait());
}

TEST(EncodingFiles_Tests, DotenvAndIni) {
    using encoding::dotenv;
    using encoding::ini;
    Scratch s;
    dotenv e = dotenv::from({{"HOST", "example.com"}, {"GREETING", "hello world"}});
    ASSERT_TRUE(e.save(s / ".env"));
    EXPECT_EQ(text_of(s / ".env"), std::string(e.to_string().as_string_view()));
    auto le = dotenv::load(s / ".env");
    ASSERT_TRUE(le);
    EXPECT_EQ(*le, e);
    ini c = ini().set("server", "host", "example.com").set("server", "port", "8080");
    ASSERT_TRUE(c.save(s / "cfg.ini"));
    EXPECT_EQ(text_of(s / "cfg.ini"), std::string(c.to_string().as_string_view()));
    auto lc = ini::load(s / "cfg.ini");
    ASSERT_TRUE(lc);
    EXPECT_EQ(*lc, c);
    ASSERT_TRUE(io::write_file(s / "bad.ini", string("[a]\nx = 1\n[a]\n")));
    EXPECT_EQ(ini::load(s / "bad.ini").error().line(), 3u);
    auto task = [](string dir) -> async::task<bool> {
        dotenv e = dotenv::from({{"A", "1"}});
        bool ok = bool(co_await e.async_save(dir + "/a.env"));
        auto back = co_await dotenv::async_load(dir + "/a.env");
        ok = ok && back && *back == e;
        ini c = ini().set("s", "k", "v");
        ok = ok && co_await c.async_save(dir + "/a.ini");
        auto cb = co_await ini::async_load(dir + "/a.ini");
        co_return ok && cb && *cb == c;
    }(string(s.dir));
    EXPECT_TRUE(task.wait());
}

TEST(EncodingFiles_Tests, IcalendarAndVcard) {
    using encoding::content_line;
    using encoding::icalendar;
    using encoding::vcard;
    Scratch s;
    icalendar c = icalendar().add(icalendar("VEVENT").add(content_line("UID", "1")).add(content_line::text("SUMMARY", "Meeting, weekly")));
    ASSERT_TRUE(c.save(s / "a.ics"));
    EXPECT_EQ(text_of(s / "a.ics"), std::string(c.to_string().as_string_view()));
    auto lc = icalendar::load(s / "a.ics");
    ASSERT_TRUE(lc);
    EXPECT_EQ(*lc, c);
    vcard v = vcard().add(content_line::text("FN", "Jan"));
    ASSERT_TRUE(v.save(s / "a.vcf"));
    auto lv = vcard::load(s / "a.vcf");
    ASSERT_TRUE(lv);
    EXPECT_EQ(*lv, v);
    ASSERT_TRUE(io::write_file(s / "book.vcf", string(std::string(v.to_string().as_string_view()) + std::string(v.to_string().as_string_view()))));
    EXPECT_EQ(vcard::load_all(s / "book.vcf")->size(), 2u);
    EXPECT_EQ(vcard::load(s / "book.vcf").error().code(), encoding::errc::syntax);
    auto task = [](string dir) -> async::task<bool> {
        icalendar c;
        bool ok = bool(co_await c.async_save(dir + "/b.ics"));
        auto back = co_await icalendar::async_load(dir + "/b.ics");
        ok = ok && back && *back == c;
        vcard v;
        ok = ok && co_await v.async_save(dir + "/b.vcf");
        auto vb = co_await vcard::async_load(dir + "/b.vcf");
        co_return ok && vb && *vb == v;
    }(string(s.dir));
    EXPECT_TRUE(task.wait());
}

// csv::load<T> takes its path as a view, as every load of the module does:
// only read, the string made beside the open. On 7348e34ea a const string&,
// a std::string_view refused (the module review's D6)
TEST(EncodingFiles_Tests, CsvLoadTakesAView) {
    using encoding::csv;
    static_assert(requires(std::string_view v, const mapper<server>& m) {
        csv::load<server>(v);
        csv::load(v, m);
    });
    Scratch s;
    const vector<server> cfg{server{"a", 1, true}, server{"b", 2, false}};
    ASSERT_TRUE(csv::save(s / "cfg.csv", cfg));
    const std::string path(std::string_view(s / "cfg.csv"));
    auto by_view = csv::load<server>(std::string_view(path));
    ASSERT_TRUE(by_view) << by_view.error().message();
    EXPECT_TRUE(std::ranges::equal(*by_view, cfg));
    auto by_pointer = csv::load<server>(path.c_str());
    ASSERT_TRUE(by_pointer) << by_pointer.error().message();
    EXPECT_TRUE(std::ranges::equal(*by_pointer, cfg));
    auto by_mapper = csv::load(std::string_view(path), mapper<server>());
    ASSERT_TRUE(by_mapper) << by_mapper.error().message();
    EXPECT_TRUE(std::ranges::equal(*by_mapper, cfg));
    EXPECT_EQ(csv::load<server>(std::string_view(s / "none.csv")).error().code(), encoding::errc::io);
}

#if !defined(_WIN32)
namespace {
    // The files of this process stopped at `limit` bytes for the guard's
    // life (RLIMIT_FSIZE, SIGXFSZ ignored): a write past it fails with
    // EFBIG once what fits is written, as a full disk fails a write
    struct FileSizeLimit {
        rlimit old{};
        void (*handler)(int) = nullptr;
        bool set = false;

        explicit FileSizeLimit(size_t limit) {
            if (getrlimit(RLIMIT_FSIZE, &old) != 0) {
                return;
            }
            handler = std::signal(SIGXFSZ, SIG_IGN);
            rlimit small = old;
            small.rlim_cur = rlim_t(limit);
            set = setrlimit(RLIMIT_FSIZE, &small) == 0;
        }

        ~FileSizeLimit() {
            setrlimit(RLIMIT_FSIZE, &old);
            std::signal(SIGXFSZ, handler);
        }
    };

    std::string old_content() {
        std::string s;
        for (int i = 0; i < 400; ++i) {
            s += "the file as it was before the save, line " + std::to_string(i) + "\n";
        }
        return s;
    }

    void put_file(const string& path, const std::string& data) {
        std::ofstream out(std::string(path.as_string_view()), std::ios::binary);
        out << data;
    }

    // the servers as one value of a program's type, for the typed saves
    struct fleet {
        vector<server> servers;

        void describe(field_list& f) {
            f.add("server", servers);
        }
    };

    size_t files_in(const std::string& dir) {
        size_t n = 0;
        for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator(dir)) {
            ++n;
        }
        return n;
    }
}

// Every save over a file the system stops after its first 4096 bytes
// (inventory 1273, the saves of json, xml, plist, email, csv and the
// formats of mixin::file_format; the form of tests/compress/
// archive_writers.cpp: RLIMIT_FSIZE, SIGXFSZ ignored). The pages promise a
// file "made or written over" and the error errc::io with io's error, and
// no more: a save writes in place (io::write_file without write_options::
// atomic), so a failure half-way leaves the first 4096 bytes of the new
// text at the path, the file that stood there before gone. The test holds
// that: the error, EFBIG inside it, and the prefix. csv::save alone
// removes the file it could not finish, as its page says: the old file is
// gone all the same. Where the text is cut at a line's end (a toml, a
// dotenv, an ini file), the module's own load reads the prefix as a whole
// document with less in it, nothing telling it was cut; csv's leaves no
// file. The same write through io::write_file with
// write_options::atomic leaves the old file whole and no temporary beside
// it: the form the report recommends to the coordinator. Runs in about 0.1 s.
TEST(EncodingFiles_Tests, ASaveTheSystemStopsHalfWay) {
    using encoding::csv;
    using encoding::dotenv;
    using encoding::email;
    using encoding::icalendar;
    using encoding::ini;
    using encoding::plist;
    using encoding::toml;
    using encoding::vcard;
    using encoding::xml;
    using encoding::yaml;
    using encoding::content_line;
    constexpr size_t Limit = 4096;
    Scratch s;
    vector<server> servers;
    std::string body;
    std::string json_text = "[";
    sgcl::vector<toml::member> tm;
    sgcl::vector<yaml::member> ym;
    sgcl::vector<plist> pl;
    ini in;
    dotenv env;
    xml list("servers");
    icalendar cal;
    vcard card;
    for (int i = 0; i < 600; ++i) {
        const std::string n = std::to_string(i);
        servers.push_back(server{string("host" + n), i, i % 2 == 0});
        body += "line " + n + " of the body\n";
        json_text += (i ? "," : "") + std::string("{\"k\":\"value ") + n + "\"}";
        tm.push_back(toml::member{string("key" + n), toml(string("value " + n))});
        ym.push_back(yaml::member{yaml(string("key" + n)), yaml(string("value " + n))});
        pl.push_back(plist(string("value " + n)));
        in = in.set("section", string("key" + n), string("value " + n));
        list = list.push_back(xml("server", string("host" + n)).set("port", string(n)));
        if (i < 200) {
            cal = cal.add(icalendar("VEVENT").add(content_line("UID", string(n))).add(content_line::text("SUMMARY", string("Meeting " + n))));
        }
        card = card.add(content_line::text("NOTE", string("note " + n + " of the card")));
    }
    json_text += "]";
    sgcl::vector<dotenv::member> em;
    for (int i = 0; i < 600; ++i) {
        em.push_back(dotenv::member{string("KEY" + std::to_string(i)), string("value " + std::to_string(i))});
    }
    env = dotenv::from(em);
    const json doc = json::parse(string(json_text)).value();
    const email mail("a@x.test", {"b@x.test"}, "Saved", string(body));
    const toml t = toml::table(tm);
    const yaml y = yaml::mapping(ym);
    const plist p = plist::array(pl);
    struct Save {
        const char* name;
        std::function<expected<void, encoding::error>(const string&)> save;
    };
    const Save saves[] = {
        {"json", [&](const string& path) { return doc.save(path); }},
        {"json typed", [&](const string& path) { return json::save(path, fleet{servers}); }},
        {"xml", [&](const string& path) { return list.save(path); }},
        {"xml typed", [&](const string& path) { return xml::save(path, "fleet", fleet{servers}); }},
        {"plist xml", [&](const string& path) { return p.save(path); }},
        {"plist binary", [&](const string& path) { return p.save(path, plist::format::binary); }},
        {"email", [&](const string& path) { return mail.save(path); }},
        {"csv", [&](const string& path) { return csv::save(path, servers); }},
        {"toml", [&](const string& path) { return t.save(path); }},
        {"yaml", [&](const string& path) { return y.save(path); }},
        {"ini", [&](const string& path) { return in.save(path); }},
        {"dotenv", [&](const string& path) { return env.save(path); }},
        {"icalendar", [&](const string& path) { return cal.save(path); }},
        {"vcard", [&](const string& path) { return card.save(path); }},
    };
    const std::string old = old_content();
    for (const Save& v : saves) {
        SCOPED_TRACE(v.name);
        // what the save writes when nothing stops it
        const string whole = s / (std::string(v.name) + ".whole");
        ASSERT_TRUE(v.save(whole));
        const std::string full = text_of(whole);
        ASSERT_GT(full.size(), 2 * Limit);
        const string path = s / v.name;
        put_file(path, old);
        expected<void, encoding::error> r;
        {
            FileSizeLimit limit(Limit);
            ASSERT_TRUE(limit.set);
            r = v.save(path);
        }
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), encoding::errc::io);
        ASSERT_TRUE(r.error().io_error());
        EXPECT_EQ(r.error().io_error()->code(), sgcl::error_code(EFBIG, std::system_category()));
        if (std::string_view(v.name) == "csv") {
            // csv::save removes the file it could not write, as its page says
            EXPECT_FALSE(std::filesystem::exists(std::filesystem::path(path.as_string_view()))) << "csv::save removes what it could not write";
        } else {
            EXPECT_EQ(text_of(path), full.substr(0, Limit)) << "the first bytes of the new text, the old file gone";
        }
    }
    // cut at a line's end, the prefix loads as a whole document with less
    auto at_line = [&](const std::string& full) { return full.rfind('\n', Limit - 1) + 1; };
    {
        const std::string full = std::string(t.to_string().as_string_view());
        FileSizeLimit limit(at_line(full));
        ASSERT_TRUE(limit.set);
        EXPECT_FALSE(t.save(s / "line.toml"));
    }
    auto lt = toml::load(s / "line.toml");
    ASSERT_TRUE(lt) << lt.error().message();
    EXPECT_LT(lt->size(), 600u);
    EXPECT_GT(lt->size(), 10u);
    {
        const std::string full = std::string(env.to_string().as_string_view());
        FileSizeLimit limit(at_line(full));
        ASSERT_TRUE(limit.set);
        EXPECT_FALSE(env.save(s / "line.env"));
    }
    auto le = dotenv::load(s / "line.env");
    ASSERT_TRUE(le) << le.error().message();
    EXPECT_LT(le->size(), 600u);
    EXPECT_GT(le->size(), 10u);
    {
        const std::string full = std::string(in.to_string().as_string_view());
        FileSizeLimit limit(at_line(full));
        ASSERT_TRUE(limit.set);
        EXPECT_FALSE(in.save(s / "line.ini"));
    }
    auto li = ini::load(s / "line.ini");
    ASSERT_TRUE(li) << li.error().message();
    EXPECT_LT(li->sections()[0].members.size(), 600u);
    {
        ASSERT_TRUE(csv::save(s / "whole.csv", servers));
        const std::string full = text_of(s / "whole.csv");
        FileSizeLimit limit(at_line(full));
        ASSERT_TRUE(limit.set);
        EXPECT_FALSE(csv::save(s / "line.csv", servers));
    }
    // csv's save alone removes the file it could not finish: nothing
    // left for a load to take as whole
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path((s / "line.csv").as_string_view())));
    // the same failure through write_options::atomic: the old file whole
    {
        Scratch a;
        const string path = a / "cfg.toml";
        put_file(path, old);
        const std::string full = std::string(t.to_string().as_string_view());
        expected<void, io::error> w;
        {
            FileSizeLimit limit(Limit);
            ASSERT_TRUE(limit.set);
            w = io::write_file(path, string_view(full), io::write_options{.atomic = true});
        }
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().code(), sgcl::error_code(EFBIG, std::system_category()));
        EXPECT_EQ(text_of(path), old);
        EXPECT_EQ(files_in(a.dir), 1u) << "no temporary left beside it";
    }
}
#endif
