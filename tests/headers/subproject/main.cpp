//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program of another project that takes the library with add_subdirectory
// (../subproject_check.cmake): managed objects over a collection, a file
// sgcl_embed_files compiled in, and the library's setting of workers, which
// is the default of 0 where the project gives none
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <site_files.h>

struct Node {
    int value = 0;
    sgcl::tracked_ptr<Node> next;
};

int main() {
    sgcl::tracked_ptr<Node> head = sgcl::make_tracked<Node>();
    head->next = sgcl::make_tracked<Node>();
    head->next->value = 2;
    sgcl::collector::force_collect(true);
    sgcl::io::fs site = sgcl::io::embedded_fs(site_files);
    sgcl::print("value {}, workers {}, {}", head->next->value, sgcl::config::workers,
                site.read_text("index.html").value());
}
