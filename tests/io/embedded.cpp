//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::embedded_fs over the header sgcl_embed_files made of tests/io/embed_data
// (tests/CMakeLists.txt): every file of the directory there, byte for byte
// as on the disk, the directories their names imply.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/source_root.h>

#include <test_embedded.h>

#include <string>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
}

TEST(IoEmbedded_Tests, AsOnTheDisk) {
    io::fs embedded = io::embedded_fs(test_embedded);
    io::fs disk = io::dir_fs(io::path::join(string(source_root().string()), "tests/io/embed_data")).value();
    size_t files = 0;
    auto compare = [&](auto&& self, const string& dir) -> void {
        auto a = embedded.read_dir(dir);
        auto b = disk.read_dir(dir);
        ASSERT_TRUE(a && b) << dir.str();
        ASSERT_EQ(a->size(), b->size()) << dir.str();
        for (size_t i = 0; i < a->size(); ++i) {
            EXPECT_EQ((*a)[i].name, (*b)[i].name);
            EXPECT_EQ((*a)[i].type, (*b)[i].type);
            if ((*a)[i].type == io::file_type::directory) {
                self(self, (*a)[i].path);
            } else {
                ++files;
                EXPECT_EQ(embedded.read_file((*a)[i].path).value(), disk.read_file((*b)[i].path).value()) << (*a)[i].path.str();
                EXPECT_EQ(embedded.stat((*a)[i].path).value().size, disk.stat((*b)[i].path).value().size);
            }
        }
    };
    compare(compare, string("."));
    EXPECT_EQ(files, 4u);
    EXPECT_EQ(embedded.read_text("index.html").value(), "<h1>embedded</h1>\n");
    EXPECT_EQ(embedded.read_file("binary.bin").value().size(), 768u);
}

#endif
