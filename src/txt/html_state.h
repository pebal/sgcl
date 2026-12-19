//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/html.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN), and the parser's and the
// serializer's private parts: the arena's builder, the serialization
// algorithm, the sanitizer (DESIGN 571 addendum)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/html.h>
#include <src/txt/detail/html_tree.h>
#include <src/txt/detail/text_out.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        struct HtmlDocData {
            html_node root;
            sgcl::detail::CollectedArray<html_parse_error> errors;   // made once: a slice of them outlives the document (DESIGN 1069)
            bool quirks = false;
            bool limited_quirks = false;
            bool fragment = false;
            bool scripting = true;
        };

        // The arena of the tree construction turned into managed nodes
        struct HtmlBuilder {
            const html::Tree& t;
            // the managed copy of each element name and error code, made
            // once a document (close-txt T3, T4): by the name's id, and by the
            // code's address (the parser's codes are constants)
            vector<string> names;
            std::vector<std::pair<const char*, size_t>> code_index;   // code -> its place in codes
            vector<string> codes;
            uint32_t made = 0;   // the nodes made: the next one's order

            SGCL_API string name(const html::Name& n);
            SGCL_API string code(const char* c);

            static string str(const std::string& s) {
                return s.empty() ? string() : string(std::string_view(s));
            }

            SGCL_API tracked_ptr<HtmlNodeData> one(int i, const tracked_ptr<const HtmlNodeData>& parent, uint32_t index);

            // The tree from a node, without recursion: a document nests as deep
            // as its text says, deeper than a thread's stack
            SGCL_API tracked_ptr<HtmlNodeData> node(int root);

            SGCL_API static html_document document(const html::Tree& t, bool fragment, bool scripting);

            // a document of text where it lies (a fuzzer's buffer)
            SGCL_API static html_document parse(std::string_view text, const html_options& o);

            SGCL_API static html_document parse_fragment(std::string_view text, std::string_view context,
                                                const html_options& o);

            static const HtmlNodeData* data(const html_node& n) noexcept {
                return n._n.get();
            }
        };

        //----------------------------------------------------------------
        // The serialization algorithm (13.3)
        //----------------------------------------------------------------
        inline bool html_void(std::string_view name) noexcept {
            return html::one_of(name, {"area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr", "img",
                                       "input", "keygen", "link", "meta", "param", "source", "track", "wbr"});
        }

        SGCL_API void html_escape(TextOut& out, std::string_view s, bool attribute);

        // the start of a node, and whether its children follow
        SGCL_API bool html_open(TextOut& out, const HtmlNodeData& n, bool scripting);

        // The serialization algorithm (13.3) of a node's children (and of the
        // node itself), without recursion
        SGCL_API void html_serialize_walk(TextOut& out, const HtmlNodeData& start, bool self, bool scripting);

        inline void html_serialize_children(TextOut& out, const HtmlNodeData& n, bool scripting) {
            html_serialize_walk(out, n, false, scripting);
        }

        inline void html_serialize(TextOut& out, const HtmlNodeData& n, bool scripting) {
            html_serialize_walk(out, n, true, scripting);
        }

        inline void html_text(TextOut& out, const HtmlNodeData& n) {
            std::vector<const HtmlNodeData*> stack{&n};
            while (!stack.empty()) {
                const HtmlNodeData* d = stack.back();
                stack.pop_back();
                if (d->kind == html::KText) {
                    out.append(d->data.as_string_view());
                    continue;
                }
                if (d->kind == html::KComment || d->kind == html::KDoctype) {
                    continue;
                }
                for (size_t k = d->children.size(); k-- > 0;) {
                    stack.push_back(HtmlBuilder::data(d->children[k]));
                }
            }
        }

        //----------------------------------------------------------------
        // The sanitizer
        //----------------------------------------------------------------
        struct HtmlSanitizer {
            const html_sanitizer_options& o;
            std::vector<std::string> elements, attributes, schemes;
            TextOut out;

            SGCL_API explicit HtmlSanitizer(const html_sanitizer_options& opts);

            SGCL_API bool allowed_element(std::string_view n) const;

            SGCL_API bool allowed_attribute(std::string_view element, std::string_view name) const;

            static bool url_attribute(std::string_view name) noexcept {
                return html::one_of(name, {"href", "src", "cite", "action", "formaction", "poster", "background",
                                           "longdesc", "usemap", "codebase", "data", "srcset", "xlink:href"});
            }

            // a URL of an allowed scheme, or a relative one when those are allowed
            SGCL_API bool allowed_url(std::string_view v) const;

            SGCL_API static bool dropped_with_content(std::string_view n) noexcept;

            // a node's start: true when its children are to be walked; close
            // set when an end tag follows them
            SGCL_API bool open(const HtmlNodeData& n, bool& close);

            // the children of a node, without recursion
            SGCL_API void children(const HtmlNodeData& root);

            // the html of text where it lies
            SGCL_API static string run(std::string_view html, const html_sanitizer_options& o);
        };
    }
}
