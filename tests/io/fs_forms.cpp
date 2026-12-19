//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of io::fs and of family::file_system after the string_view
// migration (DESIGN 962, 976): a name the call only reads (looked up, joined
// under a root, copied into a key) is a string_view in the contract, in the
// value, in its table and in every member; the texts a member keeps as they
// are given (sub's directory, symlink's target, open_file's name, which the
// fs_file keeps for its errors) stay const string&. Checked at compile time in
// both directions (RULES 7 "Compile-time properties"), and at run time: every
// kind of text reads the same, a view is read to its end and never past it,
// a kept text is the same object, a member's optional methods in the view
// form are the ones the value calls, and one in the form before is refused.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/common/temp_dir.h>

#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/virtual_fs.h>

#include <cstddef>
#include <string>
#include <string_view>

using namespace sgcl;

namespace {
    namespace F = io::family;

    // A text built on each call (a document node's shape): no view of its own
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    // --- the contract: the three methods on a const object and a view
    struct ViewFs {
        using families = sgcl::families<F::file_system>;
        expected<io::file_info, io::error> stat(std::string_view name) const;
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const;
        expected<vector<byte>, io::error> read_file(std::string_view name) const;
    };

    // The form before DESIGN 976: the line and the methods on a const
    // string& — no member now, a view does not make a string by itself
    struct StringFs {
        using families = sgcl::families<F::file_system>;
        expected<io::file_info, io::error> stat(const string& name) const;
        expected<vector<io::directory_entry>, io::error> read_dir(const string& name) const;
        expected<vector<byte>, io::error> read_file(const string& name) const;
    };

    // The methods without the line: membership is nominal (MIXINS §2)
    struct LookAlike {
        expected<io::file_info, io::error> stat(std::string_view name) const;
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const;
        expected<vector<byte>, io::error> read_file(std::string_view name) const;
    };

    static_assert(req::declares<ViewFs, F::file_system>);
    static_assert(!req::declares<StringFs, F::file_system>, "a contract method taking const string& is refused");
    static_assert(!req::declares<LookAlike, F::file_system>);
    static_assert(std::is_constructible_v<io::fs, tracked_ptr<ViewFs>> && std::is_constructible_v<io::fs, ViewFs&&>);
    static_assert(!std::is_constructible_v<io::fs, tracked_ptr<StringFs>> && !std::is_constructible_v<io::fs, StringFs&&>);

    // --- an optional method in the form before: refused by io::fs's
    // constructors (it would never be called: the table passes a view),
    // never silently left out of the table. One class a method
#define SGCL_OLD_FORM(Name, ...)                                                                           \
    struct Name : ViewFs {                                                                               \
        __VA_ARGS__                                                                                      \
    };                                                                                                   \
    static_assert(!std::is_constructible_v<io::fs, tracked_ptr<Name>> && !std::is_constructible_v<io::fs, Name&&>, #Name);

    SGCL_OLD_FORM(OldOpen, expected<io::reader, io::error> open(const string&) const;)
    SGCL_OLD_FORM(OldWriteFile, expected<void, io::error> write_file(const string&, const slice<const byte>&) const;)
    SGCL_OLD_FORM(OldMkdir, expected<void, io::error> mkdir(const string&) const;)
    SGCL_OLD_FORM(OldMkdirMode, expected<void, io::error> mkdir(const string&, io::permissions) const;)
    SGCL_OLD_FORM(OldMkdirAll, expected<void, io::error> mkdir_all(const string&) const;)
    SGCL_OLD_FORM(OldRemove, expected<void, io::error> remove(const string&) const;)
    SGCL_OLD_FORM(OldRename, expected<void, io::error> rename(const string&, const string&) const;)
    SGCL_OLD_FORM(OldRenameReplace, expected<void, io::error> rename(const string&, const string&, bool) const;)
    SGCL_OLD_FORM(OldResolve, expected<string, io::error> resolve(const string&, bool) const;)
    SGCL_OLD_FORM(OldLstat, expected<io::file_info, io::error> lstat(const string&) const;)
    SGCL_OLD_FORM(OldReadLink, expected<string, io::error> read_link(const string&) const;)
    SGCL_OLD_FORM(OldSymlink, expected<void, io::error> symlink(const string&, const string&) const;)
    SGCL_OLD_FORM(OldLink, expected<void, io::error> link(const string&, const string&) const;)
    SGCL_OLD_FORM(OldSetInfo, expected<void, io::error> set_info(const string&, const io::info_change&, bool) const;)
    SGCL_OLD_FORM(OldSpace, expected<io::disk_space, io::error> space(const string&) const;)
    // a close() of another shape (DESIGN 1034): the table calls only
    // `expected<void, error> close() const`, so the tree would never be
    // closed and fs::close() would answer success; refused instead
    SGCL_OLD_FORM(VoidClose, void close() const;)
    SGCL_OLD_FORM(MutableClose, expected<void, io::error> close();)
    SGCL_OLD_FORM(BoolClose, bool close() const;)
    SGCL_OLD_FORM(VoidMutableClose, void close();)
#undef SGCL_OLD_FORM

    static_assert(io::detail::FsOtherClose<VoidClose> && io::detail::FsOtherClose<MutableClose> && !io::detail::FsCurrentForms<BoolClose>);
    // the form the table calls, and none: both bind
    struct ConstClose : ViewFs {
        expected<void, io::error> close() const;
    };
    static_assert(!io::detail::FsOtherClose<ConstClose> && !io::detail::FsOtherClose<ViewFs>);
    static_assert(std::is_constructible_v<io::fs, tracked_ptr<ConstClose>> && std::is_constructible_v<io::fs, ConstClose&&>);

    static_assert(io::detail::FsOldWriteFile<OldWriteFile> && !io::detail::FsCurrentForms<OldWriteFile>);
    static_assert(io::detail::FsCurrentForms<ViewFs> && io::detail::FsCurrentForms<io::fs>);

    // Every optional method in the current form: the names views, the
    // kept texts (symlink's target, open_file's name) strings
    struct NewForms : ViewFs {
        expected<io::reader, io::error> open(std::string_view) const;
        expected<void, io::error> write_file(std::string_view, const slice<const byte>&) const;
        expected<void, io::error> mkdir(std::string_view) const;
        expected<void, io::error> mkdir(std::string_view, io::permissions) const;
        expected<void, io::error> mkdir_all(std::string_view) const;
        expected<void, io::error> remove(std::string_view) const;
        expected<void, io::error> rename(std::string_view, std::string_view) const;
        expected<void, io::error> rename(std::string_view, std::string_view, bool) const;
        expected<string, io::error> resolve(std::string_view, bool) const;
        expected<io::file_info, io::error> lstat(std::string_view) const;
        expected<string, io::error> read_link(std::string_view) const;
        expected<void, io::error> symlink(const string&, std::string_view) const;
        expected<void, io::error> link(std::string_view, std::string_view) const;
        expected<io::fs_file, io::error> open_file(const string&, const io::open_mode&) const;
        expected<void, io::error> set_info(std::string_view, const io::info_change&, bool) const;
        expected<io::disk_space, io::error> space(std::string_view) const;
    };

    static_assert(io::detail::FsCurrentForms<NewForms>);
    static_assert(std::is_constructible_v<io::fs, tracked_ptr<NewForms>> && std::is_constructible_v<io::fs, NewForms&&>);

    // --- the value: a name read only takes every text that has a view
    template<class T>
    concept ReadTakes = requires(const io::fs& f, const T& t) {
        f.stat(t);
        f.exists(t);
        f.read_dir(t);
        f.read_file(t);
        f.read_text(t);
        f.open(t);
        f.mkdir(t);
        f.mkdir_all(t);
        f.remove(t);
        f.rename(t, t);
        f.rename(t, t, false);
        f.resolve(t);
        f.lstat(t);
        f.read_link(t);
        f.link(t, t);
        f.set_info(t, io::info_change{});
        f.space(t);
        f.symlink(string("target"), t);
        f.write_file(t, "text");
        f.write_file(t, slice<const byte>());
    };

    static_assert(ReadTakes<string> && ReadTakes<string_slice> && ReadTakes<const char*> && ReadTakes<char[4]>);
    static_assert(ReadTakes<std::string> && ReadTakes<std::string_view>);
    static_assert(!ReadTakes<Built>, "a text built per call has no view: the call writes .as_string()");
    static_assert(!ReadTakes<int> && !ReadTakes<vector<byte>>);
    static_assert(requires(const io::fs& f, const Built& b) { f.stat(b.as_string()); });

    // --- kept: const string&, a string made at the call from any text but
    // a view, whose copy the call spells (DESIGN 985)
    template<class T>
    concept SubTakes = requires(const io::fs& f, const T& t) { f.sub(t); };
    template<class T>
    concept TargetTakes = requires(const io::fs& f, const T& t) { f.symlink(t, "name"); };
    template<class T>
    concept OpenFileTakes = requires(const io::fs& f, const T& t) { f.open_file(t); };
    template<class T>
    concept KeptTakes = SubTakes<T> && TargetTakes<T> && OpenFileTakes<T>;
    template<class T>
    concept KeptRefuses = !SubTakes<T> && !TargetTakes<T> && !OpenFileTakes<T>;

    static_assert(KeptTakes<string> && KeptTakes<string_slice> && KeptTakes<const char*> && KeptTakes<std::string>);
    static_assert(KeptTakes<Built>, "a text of the family: string's constructor from it");
    static_assert(KeptRefuses<std::string_view>, "a std::string_view is copied into a string only where the call spells it");
    static_assert(requires(const io::fs& f, std::string_view v) {
        f.sub(string(v));
        f.symlink(string(v), v);
        f.open_file(string(v));
    });
    static_assert(KeptRefuses<int> && KeptRefuses<std::nullptr_t> && KeptRefuses<vector<byte>>);

    // --- the text of write_file beside its name: a string or its slice
    // kept as bytes, any other text copied (DESIGN 963: the form stands)
    template<class T>
    concept WriteTextTakes = requires(const io::fs& f, const T& t) { f.write_file("name", t); };

    static_assert(WriteTextTakes<string> && WriteTextTakes<string_slice> && WriteTextTakes<char[3]> && WriteTextTakes<const char*>);
    static_assert(WriteTextTakes<std::string> && WriteTextTakes<std::string_view> && WriteTextTakes<slice<const byte>>);
    static_assert(!WriteTextTakes<int>);

    // A file system of the program's with every optional method its own:
    // the value calls them (a write is the class's, never EROFS), each
    // given the name's view
    struct Recording {
        using families = sgcl::families<F::file_system>;

        tracked_ptr<vector<string>> seen = make_tracked<vector<string>>();

        void note(const char* op, std::string_view name) const {
            seen->push_back(string(std::string(op) + " " + std::string(name)));
        }
        expected<io::file_info, io::error> stat(std::string_view name) const {
            note("stat", name);
            io::file_info i;
            i.name = string(name);
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            return i;
        }
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const {
            note("read_dir", name);
            return vector<io::directory_entry>();
        }
        expected<vector<byte>, io::error> read_file(std::string_view name) const {
            note("read_file", name);
            return vector<byte>();
        }
        expected<void, io::error> write_file(std::string_view name, const slice<const byte>&) const {
            note("write_file", name);
            return {};
        }
        expected<void, io::error> mkdir(std::string_view name) const {
            note("mkdir", name);
            return {};
        }
        expected<void, io::error> remove(std::string_view name) const {
            note("remove", name);
            return {};
        }
        expected<void, io::error> rename(std::string_view from, std::string_view to) const {
            note("rename", from);
            note("to", to);
            return {};
        }
        expected<void, io::error> symlink(const string& target, std::string_view name) const {
            note("symlink", target.as_string_view());
            note("at", name);
            return {};
        }
    };
}

// Every kind of text names the same file, through the value and its table
TEST(IoFsForms_Tests, EveryKindOfTextReadsTheSame) {
    io::fs f = io::memory_fs();
    ASSERT_TRUE(f.mkdir_all("a/b"));
    ASSERT_TRUE(f.write_file("a/b/c.txt", "text"));
    const string kept("a/b/c.txt");
    const std::string std_text("a/b/c.txt");
    const std::string_view view(std_text);
    const string_slice piece = string("xa/b/c.txty").as_slice().subslice(1, 9);
    const char array[] = "a/b/c.txt";
    for (auto r : {f.read_text("a/b/c.txt"), f.read_text(kept), f.read_text(std_text), f.read_text(view), f.read_text(piece), f.read_text(array)}) {
        ASSERT_TRUE(r);
        EXPECT_EQ(*r, "text");
    }
    EXPECT_TRUE(f.exists(view) && f.exists(piece) && !f.exists(view.substr(0, 8)));
    EXPECT_EQ(value_of(f.stat(piece)).name, "c.txt");
    EXPECT_EQ(value_of(f.read_dir(view.substr(0, 3))).size(), 1u);
}

// A view is read to its end and never past it: a name that is the start
// of a longer buffer names the start alone, on every tree (dir_fs gives the
// system a copy with its NUL, memory_fs and embedded_fs look the view up as
// it is, sub joins it, overlay and mapped_fs pass it on)
TEST(IoFsForms_Tests, AViewIsReadToItsEndNeverPast) {
    sgcl_test::TempDir dir("sgcl-fs-forms");
    io::fs disk = value_of(io::dir_fs(dir.str()));
    io::fs mem = io::memory_fs();
    ASSERT_TRUE(disk.write_file("hello.txt", "hi"));
    ASSERT_TRUE(mem.write_file("hello.txt", "hi"));
    ASSERT_TRUE(mem.mkdir("d"));
    ASSERT_TRUE(mem.write_file("d/hello.txt", "hi"));
    static const unsigned char hi[] = {'h', 'i'};
    static const io::embedded_file files[] = {{"hello.txt", hi, 2}};
    const io::fs trees[] = {disk,
                            mem,
                            io::embedded_fs(files),
                            mem.sub("d"),
                            io::overlay(io::memory_fs(), mem),
                            io::mapped_fs(mem, [](io::fs_op, const string&) { return decision<string>::allow(); })};
    const std::string buffer = "hello.txt/more";
    const std::string_view name(buffer.data(), 9);   // no NUL after it
    for (const io::fs& f : trees) {
        ASSERT_TRUE(f.stat(name)) << f.stat(name).error().message();
        EXPECT_EQ(value_of(f.stat(name)).name, "hello.txt");
        EXPECT_EQ(value_of(f.read_text(name)), "hi");
        EXPECT_EQ(value_of(io::read_all_text(value_of(f.open(name)))), "hi");
        EXPECT_TRUE(f.lstat(name));
        EXPECT_EQ(value_of(f.resolve(name)), "hello.txt");
        EXPECT_FALSE(f.exists(name.substr(0, 8)));   // "hello.tx"
        // an empty view, and a view of "." alone
        EXPECT_EQ(error_of(f.stat(std::string_view())).code(), io::errc::invalid_path);
        EXPECT_TRUE(value_of(f.stat(std::string_view(buffer.data() + 5, 1))).is_directory());
    }
}

// The texts kept are the same object: symlink's target is the node's own
// string, sub's directory the sub's
TEST(IoFsForms_Tests, AKeptTextIsTheSameObject) {
    io::fs f = io::memory_fs();
    const string target("somewhere/else");
    ASSERT_TRUE(f.symlink(target, "link"));
    const string back = value_of(f.read_link("link"));
    EXPECT_EQ(back, target);
    EXPECT_EQ(back.data(), target.data());
    ASSERT_TRUE(f.mkdir("dir"));
    const string dir("dir");
    io::fs part = f.sub(dir);
    ASSERT_TRUE(part.write_file("x", "y"));
    EXPECT_EQ(value_of(f.read_text("dir/x")), "y");
    auto missing = f.open_file(string("nothing"));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().path(), "nothing");
}

// A class's own optional methods in the view form are the ones the value
// calls, each given the name it was given
TEST(IoFsForms_Tests, TheMembersOwnMethodsAreCalled) {
    Recording r;
    tracked_ptr<vector<string>> seen = r.seen;
    io::fs f(std::move(r));
    ASSERT_TRUE(f.write_file(std::string_view("w.txt"), "data"));
    ASSERT_TRUE(f.mkdir(string("d")));
    ASSERT_TRUE(f.remove(std::string("w.txt")));
    ASSERT_TRUE(f.rename("d", "e"));
    ASSERT_TRUE(f.symlink(string("t"), "l"));
    ASSERT_TRUE(f.stat("e"));
    const std::vector<std::string> expected_calls = {"write_file w.txt", "mkdir d", "remove w.txt", "rename d", "to e", "symlink t", "at l", "stat e"};
    ASSERT_EQ(seen->size(), expected_calls.size());
    for (size_t i = 0; i < expected_calls.size(); ++i) {
        EXPECT_EQ((*seen)[i], expected_calls[i]);
    }
}

// The failure of a name given as a view: the error carries the name's text
TEST(IoFsForms_Tests, TheErrorOfAViewNamesIt) {
    io::fs f = io::memory_fs();
    const std::string buffer = "no/such/fileXYZ";
    const std::string_view name(buffer.data(), 12);
    auto s = f.stat(name);
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().path(), "no/such/file");
    auto bad = f.read_file(std::string_view("../up"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), io::errc::invalid_path);
    EXPECT_EQ(bad.error().path(), "../up");
}
