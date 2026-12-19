//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/xml.h>   // included at the end of xml.h, after what it builds on (a header of its own compiles too)

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Included by xml.h after the class: the canonicalizations of XML.
//
// Canonical XML 1.0 (W3C Recommendation, 15 March 2001), Canonical XML 1.1
// (2 May 2008) and Exclusive XML Canonicalization 1.0 (18 July 2002), of a
// whole tree or of the subtree of one of its nodes, with or without a subtree
// left out: what XML Signature signs (the document, URI="" with the enveloped
// signature transform; an element by its id, URI="#id"). The subsets an XPath
// transform would describe are not offered: XML Signature's best practices
// advise against them, and SAML, WS-Security and the e-invoicing schemes use
// the two above.
//
// The walk goes down from the root of the tree with a stack of its own,
// keeping the namespaces in scope and, above the subtree, the xml: attributes
// the subtree inherits; inside the subtree it writes each node, an element's
// namespace declarations by the rules of the method against the ones its
// nearest written ancestor rendered. The declarations in scope and the
// rendered ones are stacks with a table of each prefix's newest binding, so
// that a lookup costs the same with twenty thousand declarations in scope
// as with two; the inclusive methods look at every namespace in scope only
// at the apex, below it at the element's own declarations, since everything
// an element inherits its written parent has already rendered with the same
// value (the audit's enc-text 1: every element compared every prefix in
// scope with every other, O(S²) an element).
namespace sgcl::inline v1::encoding {
    namespace detail {
        inline constexpr std::string_view XmlnsUri = "http://www.w3.org/2000/xmlns/";
        inline constexpr std::string_view XmlUri = "http://www.w3.org/XML/1998/namespace";

        struct XmlIdentity {
            SGCL_INLINE_HOT static const void* of(const xml& x) noexcept {
                return x._node.get();
            }
        };

        // Canonical XML 1.1 §2.4's remove_dot_segments: RFC 3986 §5.2.4
        // changed so that two relative xml:base values join into a relative
        // one: the leading ".." segments of a relative path are kept, a run
        // of '/' is one '/', a trailing ".." has a '/' after it (the table of
        // the specification's appendix). Onto `out`, a path without dot
        // segments in its directory form ("" the start of a relative path,
        // "/" of an absolute one, else ending in '/'), the segments of `in`;
        // a last segment that is a name has no '/' after it. Each segment is
        // added or taken back once, never the path walked again from its
        // front (the audit's enc-text 8: an erase a segment, quadratic in a
        // long xml:base): linear in the input
        SGCL_API void c14n_remove_dots_onto(std::string& out, std::string_view in);

        SGCL_API std::string c14n_remove_dots(std::string_view in);

        // A base's path with a trailing ".." made "../" (Canonical XML 1.1
        // §2.4, before the merge), so that the merge keeps it
        SGCL_API void c14n_base_dots(std::string& path);

        // A reference resolved against a base: Canonical XML 1.1 §2.4's
        // join-URI-References, RFC 3986 §5.2 changed: the base may have no
        // scheme, a base with no '/' is replaced, a base's trailing ".." is
        // "../" (c14n_base_dots), the dot segments removed as
        // c14n_remove_dots does, the reference's fragment left out
        struct C14nUri {
            std::string scheme, authority, path, query, fragment;
            bool has_scheme = false, has_authority = false, has_query = false, has_fragment = false;
        };

        SGCL_API C14nUri c14n_split(std::string_view u);

        SGCL_API std::string c14n_join(const std::string& base, const std::string& ref);

        // The xml:base of an apex's omitted ancestors joined one after
        // another (Canonical XML 1.1 §2.4), each join as c14n_join's, the
        // reference so far kept taken apart between the joins rather than
        // written and split again; a relative path's dot segments removed
        // onto the path so far, which has none (c14n_remove_dots_onto), so
        // that k bases of n bytes cost O(n), not the path so far copied and
        // walked again at each one, O(k·n) (511 ancestors of 2 KB relative
        // bases were seconds)
        class C14nBaseJoin {
        public:
            SGCL_API void join(std::string_view ref);

            SGCL_API std::string str() const;

        private:
            // what c14n_join takes for no base: the empty text
            bool _empty() const noexcept {
                return !_t.has_scheme && !_t.has_authority && _t.path.empty() && !_t.has_query && !_t.has_fragment;
            }

            C14nUri _t;
            bool _clean = false;   // the path has no dot segments: a walk of it leaves it as it is
        };

        class XmlCanonical {
        public:
            SGCL_API XmlCanonical(const xml::canonical_options& o) noexcept;

            // A comment or an instruction outside the root element, as the
            // canonical form writes it (the line break beside it is the
            // caller's)
            void document_node(const xml& n, std::string& out) const {
                _leaf(n, out);
            }

            // A comment and an instruction as the canonical form writes
            // them, in the tree (_leaf) and around the root
            // (xml_canonical_document, from a reader's tokens)
            SGCL_API static void write_comment(std::string& out, std::string_view text);

            SGCL_API static void write_instruction(std::string& out, std::string_view target, std::string_view data);

            // The canonical form; false when the subtree or the exclusion
            // named is no node of the tree
            SGCL_API bool run(const xml& root, std::string& out);

            // The canonical form of the subtree of apex (o.subtree not
            // taken), its ancestors given outermost first (the root
            // first, the apex's parent last): their declarations and xml:
            // attributes seeded as the walk from the root gathers them,
            // then the subtree alone walked, so that the cost is the
            // ancestors' attributes and the subtree's nodes, not the
            // document's (the walk from the root costs the document for
            // each subtree: XAdES's archive input over many unsigned
            // properties was quadratic, the review of c1-g13's C1). The
            // ancestors must be the apex's, as the caller navigated them;
            // nothing is written when one of them is o.exclude
            SGCL_API void run_under(const xml* ancestors, size_t count, const xml& apex, std::string& out);

        private:
            SGCL_API void _walk(const xml& root, const void* apex, bool& found_apex, bool& found_excluded, std::string& out);

            SGCL_API static void _escape_text(std::string& out, std::string_view s);

            SGCL_API static void _escape_attribute(std::string& out, std::string_view s);

            SGCL_API void _leaf(const xml& n, std::string& out) const;

            // A namespace binding of a stack: the prefix ("" the default),
            // the URI, and the index of the binding of the same prefix it
            // hides (NoBinding for none), which comes back when it is popped
            static constexpr size_t NoBinding = size_t(-1);

            struct Binding {
                std::string prefix;
                std::string uri;
                size_t hidden = NoBinding;
            };

            // Each prefix's newest binding in a stack
            using Newest = std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>>;

            SGCL_API static void _push(std::vector<Binding>& stack, Newest& newest, std::string_view prefix, std::string_view uri);

            SGCL_API static void _pop_to(std::vector<Binding>& stack, Newest& newest, size_t size) noexcept;

            // The binding of a prefix in a stack, null for none
            SGCL_API static const Binding* _newest(const std::vector<Binding>& stack, const Newest& newest, std::string_view prefix) noexcept;

            // The prefix an xmlns attribute declares ("" for xmlns itself)
            SGCL_API static std::string_view _declared_prefix(const xml::attr& a) noexcept;

            // The URI a prefix stands for where the walk is ("" for none)
            SGCL_API std::string_view _in_scope(std::string_view prefix) const noexcept;

            SGCL_API static std::string_view _prefix_of(std::string_view qname) noexcept;

            SGCL_API void _start(const xml& e, bool apex, std::string& out);

            const xml::canonical_options& _o;
            bool _exclusive = false;
            std::vector<std::string> _inclusive;
            const void* _excluded = nullptr;
            std::vector<Binding> _scope;      // the declarations in scope, outermost first
            Newest _scope_top;
            std::vector<Binding> _rendered;   // the ones the written ancestors rendered
            Newest _rendered_top;
            std::vector<pair<std::string, std::string>> _xml_attrs;  // the xml: attributes above the subtree
        };
    }

    inline string xml::canonical() const {
        return canonical(canonical_options{});
    }

    inline expected<string, xml::error> xml::canonicalize(const string& document) {
        return canonicalize(document, canonical_options{});
    }

    // The document's nodes in their order (Canonical XML 1.0 §2.3, 1.1 and
    // the exclusive one the same): the comments and the instructions
    // before the root element, each with a line break after it, the root,
    // and the ones after it, each with a line break before it; the XML
    // declaration, the DOCTYPE and the white space outside the root are
    // no part of the canonical form (the audit's enc-text 11: the tree
    // holds the root alone, and the nodes around it were lost)

    namespace detail {
        // The canonical form of a whole document, the node-set of XML
        // Signature's URI="": the instructions (with o.comments the
        // comments too) before its root element, each with a line break
        // after it, root.canonical(o), and the ones after it, each with a
        // line break before it, as canonicalize writes them. `root` is the
        // tree read from `document`, so that o.exclude may name a node of it
        // (an enveloped Signature); the text's root element is passed over
        // (skip), not read into a tree again. o.subtree is not taken
        // The canonical form of node's subtree as xml::canonical gives it
        // with o.subtree = node (o.subtree not taken), node's ancestors
        // given outermost first (XmlCanonical::run_under): the cost of the
        // ancestors' attributes and of the subtree, not of the document
        SGCL_API string xml_canonical_under(const xml* ancestors, size_t count, const xml& node, const xml::canonical_options& o);

        SGCL_API expected<string, xml::error> xml_canonical_document(const string& document, const xml& root, const xml::canonical_options& o);
    }

}
