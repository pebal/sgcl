//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/markdown.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), and the arena's builder and the
// HTML writer's view of the managed nodes (DESIGN 571 addendum)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/markdown.h>
#include <src/txt/detail/markdown.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        struct MarkdownDocData {
            markdown_node root;
            markdown_options options;
        };


        // The managed nodes seen by the HTML writer
        struct ManagedMarkdownView {
            using node = const MarkdownNodeData*;

            bool valid(node n) const noexcept {
                return n != nullptr;
            }
            md::Kind k(node n) const noexcept {
                return n->kind;
            }
            node parent(node n) const noexcept {
                return n->parent.get();
            }
            SGCL_API node previous(node n) const noexcept;
            node first(node n) const noexcept;
            node next(node n) const noexcept;
            void children(node n, std::vector<node>& out) const;
            std::string_view literal(node n) const noexcept {
                return n->literal.as_string_view();
            }
            std::string_view url(node n) const noexcept {
                return n->extra ? n->extra->url.as_string_view() : std::string_view();
            }
            std::string_view title(node n) const noexcept {
                return n->extra ? n->extra->title.as_string_view() : std::string_view();
            }
            std::string_view info(node n) const noexcept {
                return n->extra ? n->extra->info.as_string_view() : std::string_view();
            }
            int level(node n) const noexcept {
                return n->level;
            }
            bool ordered(node n) const noexcept {
                return n->ordered;
            }
            int start(node n) const noexcept {
                return n->start;
            }
            bool tight(node n) const noexcept {
                return n->tight;
            }
            int checked(node n) const noexcept {
                return n->checked;
            }
            markdown_align align(node n) const noexcept {
                return n->align;
            }
            bool header(node n) const noexcept {
                return n->header;
            }
        };

        // The arena turned into managed nodes, without recursion
        struct MarkdownBuilder {
            const md::Tree& t;

            static string str(const std::string& s) {
                return s.empty() ? string() : string(std::string_view(s));
            }

            SGCL_API tracked_ptr<MarkdownNodeData> one(int i, const tracked_ptr<const MarkdownNodeData>& parent,
                                              uint32_t index) const;

            SGCL_API tracked_ptr<MarkdownNodeData> tree(int root) const;

            // a document of text where it lies (a fuzzer's buffer)
            SGCL_API static markdown_document parse(std::string_view text, const markdown_options& o);

            static const MarkdownNodeData* data(const markdown_node& n) noexcept {
                return n._n.get();
            }
        };

        inline ManagedMarkdownView::node ManagedMarkdownView::first(node n) const noexcept {
            return n->children.size() ? MarkdownBuilder::data(n->children[0]) : nullptr;
        }

        inline ManagedMarkdownView::node ManagedMarkdownView::next(node n) const noexcept {
            const MarkdownNodeData* p = n->parent.get();
            if (p == nullptr || n->index + 1 >= p->children.size()) {
                return nullptr;
            }
            return MarkdownBuilder::data(p->children[n->index + 1]);
        }

        inline void ManagedMarkdownView::children(node n, std::vector<node>& out) const {
            for (size_t k = 0; k < n->children.size(); ++k) {
                out.push_back(MarkdownBuilder::data(n->children[k]));
            }
        }
    }
}
