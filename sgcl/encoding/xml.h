//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/task_value.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/text_block.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/detail/xml_scanner.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/collected_array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        // What every node of a tree starts with: which of the four it is
        struct XmlNode {
            uint8_t kind = 0;
            // a text of white space alone that held a CDATA section, which
            // a read keeps where white space between elements is left out:
            // written as a CDATA section again, so that it reads back
            uint8_t cdata = 0;
        };

        template<class Xml> class XmlTreeBuilder;
        class XmlOut;
        class XmlMapper;
        struct XmlIdentity;
        struct XmlNodeText;
        class XmlReaderState;
        struct XmlReaderAccess;
        struct XmlWriterCore;
    }

    // XML 1.0 (fifth edition) with Namespaces in XML 1.0: a reader of
    // tokens that takes a document from memory or from a stream a piece
    // at a time, a writer, and a tree — this class: one node of it, a
    // value that never changes, as json is and the containers of
    // immutable are.
    //
    //     xml catalog = xml::parse(text).value();
    //     for (auto book : catalog.children("book")) {
    //         string id = book.attribute("id").value_or("");
    //         string title = book.child("title").text();
    //     }
    //
    // A node is an element, a text, a comment or a processing
    // instruction; xml() is none of them, what child() gives when there is
    // no such child, so that a chain of child() calls needs no check at
    // each step. A copy is a copy of the handle, a node is shared between
    // threads without a lock, and a change makes a new node (set, erase,
    // push_back), the old one staying as it was; for a node of many
    // children, xml::builder.
    //
    // What is deliberately not here: the DTD. A DOCTYPE declaration is
    // read for its shape and passed on as a token, never interpreted, so
    // there are no entities but the five of XML (&lt; &gt; &amp; &apos;
    // &quot;), nothing is ever loaded from outside, and an entity that
    // expands into more of them cannot exist; &nbsp; is
    // errc::undefined_entity. No default values of attributes either,
    // which only a DTD gives. A name is matched as the document writes
    // it ("svg:rect"), or by its namespace and local name written
    // "{http://www.w3.org/2000/svg}rect".
    class xml
    : public mixin::file_format<xml> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;

        enum class kind : uint8_t {
            none,
            element,
            text,
            comment,
            instruction
        };

        // An attribute as the document writes it: the name with its
        // prefix, the value with its references replaced and its white
        // space normalized (XML 1.0, 3.3.3), and the namespace the prefix
        // stands for ("" for a name without one; xmlns attributes are in
        // http://www.w3.org/2000/xmlns/)
        struct attr {
            string name;
            string value;
            string namespace_uri;

            friend bool operator==(const attr&, const attr&) = default;
        };

        // What a parse or a reader accepts
        struct options {
            uint32_t max_depth = 512;                  // elements nested deeper: errc::depth_limit
            size_t max_token_size = size_t(16) << 20;  // a tag, text or comment of a stream held longer: errc::out_of_range
            bool keep_comments = false;                // in a tree and in reader::read(); next() gives them always
            bool keep_whitespace = false;              // text of white space alone between elements, the same; an
                                                       // element's whole content and a CDATA section are kept always
        };

        // How a node is written: compact, or indented by `indent` spaces a
        // level, with or without the XML declaration in front. An element
        // holding text is written as it is inside, since the white space
        // of its content is its content.
        struct style {
            uint8_t indent = 0;
            bool declaration = false;
        };

        static const style compact;
        static const style pretty;

        class token;
        class reader;
        class writer;
        class builder;

        // --- making ---

        SGCL_API xml() noexcept = default;

        // An empty element; a name that is not a qualified name
        // (Namespaces in XML) is invalid_argument
        SGCL_API explicit xml(const string& name);

        // <name>text</name>
        SGCL_API xml(const string& name, const string& text);

        static xml text_node(const string& text) noexcept;

        // A comment; text holding "--" or ending with '-', which a comment
        // cannot, or a carriage return, which a read makes a line feed (no
        // character reference keeps one there), is invalid_argument
        SGCL_API static xml comment(const string& text);

        // <?target data?>; a target that is not a name, or is "xml", or
        // data holding "?>" or a carriage return (as a comment's) is
        // invalid_argument
        SGCL_API static xml instruction(const string& target, const string& data = {});

        // --- reading ---

        // The root element of a document; the prolog and what follows the
        // root are read and checked, and left out
        SGCL_API static expected<xml, error> parse(string_view text);
        SGCL_API static expected<xml, error> parse(string_view text, const options& o);

        // The same from a stream, read to its end
        SGCL_API static expected<xml, error> parse(const io::reader& in);
        SGCL_API static expected<xml, error> parse(const io::reader& in, const options& o);

        // The same in a task: `co_await xml::async_parse(in)`
        SGCL_API static async::task<expected<xml, error>> async_parse(const io::reader& in) noexcept;
        SGCL_API static async::task<expected<xml, error>> async_parse(io::reader in, options o) noexcept;   // o by value: a task is lazy (json the same)

        // --- a program's own types (describe(field_list&), detail/xml_fields.h) ---

        // The root element as a value of T: a field is a child element of
        // its name, one marked attribute() an attribute, one marked text()
        // the element's text; a sequence is the element repeated
        template<class T>
        static expected<T, error> parse(string_view text);
        template<class T>
        static expected<T, error> parse(string_view text, const options& o);
        template<class T>
        static expected<T, error> parse(const io::reader& in);
        template<class T>
        static expected<T, error> parse(const io::reader& in, const options& o);
        template<class T>
        static async::task<expected<T, error>> async_parse(const io::reader& in) noexcept;
        template<class T>
        static async::task<expected<T, error>> async_parse(io::reader in, options o) noexcept;

        // The root element read through a mapper of T: a T, or a V holding
        // Ts, every T by the mapper
        template<class T>
        static expected<T, error> parse(string_view text, const mapper<T>& m);
        template<class T>
        static expected<T, error> parse(string_view text, const mapper<T>& m, const options& o);
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        static expected<V, error> parse(string_view text, const mapper<T>& m);
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        static expected<V, error> parse(string_view text, const mapper<T>& m, const options& o);
        template<class T>
        static expected<T, error> parse(const io::reader& in, const mapper<T>& m);
        template<class T>
        static async::task<expected<T, error>> async_parse(io::reader in, mapper<T> m) noexcept;

        // This element as a value of T
        template<class T>
        expected<T, error> as() const;

        // This element read through a mapper of T: a T, or a V holding Ts
        template<class T>
        expected<T, error> as(const mapper<T>& m) const;
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        expected<V, error> as(const mapper<T>& m) const;

        // The element `name` made of a value, and written
        template<class T>
        static expected<xml, error> from(string_view name, const T& value);

        template<class T>
        static expected<string, error> stringify(string_view name, const T& value, const style& s = compact);

        // The same through a view of T (the value a T, or one holding Ts)
        template<class V, class T>
        static expected<xml, error> from(string_view name, const V& value, const mapper_view<T>& view);

        template<class V, class T>
        static expected<string, error> stringify(string_view name, const V& value, const mapper_view<T>& view, const style& s = compact);

        // --- files: one line each (DESIGN 285) ---

        // The root element of a file, read as it comes: xml::load("feed.xml")
        // (mixin::file_format's), xml::load<feed>("feed.xml"); a file that
        // does not open is errc::io
        using file_format::load;
        using file_format::async_load;
        template<class T>
        static expected<T, error> load(const string& path);
        template<class T>
        static async::task<expected<T, error>> async_load(string path) noexcept;
        template<class T>
        static expected<T, error> load(const string& path, const mapper<T>& m);
        template<class T>
        static async::task<expected<T, error>> async_load(string path, mapper<T> m) noexcept;

        // The element `name` of a value into a file, made or written over,
        // a new line after it: xml::save("feed.xml", "feed", f); the
        // element's own save(path) (its async_save is mixin::file_format's,
        // over this save). A task's value is moved into its job on the
        // blocking pool, made owned first as json's is (DESIGN 677)
        template<class T>
        static expected<void, error> save(string_view path, string_view name, const T& value);
        template<class T>
        static async::task<expected<void, error>> async_save(string path, string name, T value) noexcept(detail::nothrow_task_value<T>());
        // A char array: copied at the call to its first NUL or its end, as
        // save reads it (by value it would be a pointer, read to a NUL past
        // an array that has none)
        template<size_t N>
        static async::task<expected<void, error>> async_save(string path, string name, const char (&value)[N]) noexcept;
        template<class V, class T>
        static expected<void, error> save(string_view path, string_view name, const V& value, const mapper_view<T>& view);
        template<class V, class T>
        static async::task<expected<void, error>> async_save(string path, string name, V value, mapper_view<T> view) noexcept(detail::nothrow_task_value<V>());
        SGCL_API expected<void, error> save(string_view path) const;
        using file_format::async_save;

        // --- what it is ---

        SGCL_INLINE_HOT kind type() const noexcept {
            return _node ? kind(_node->kind) : kind::none;
        }

        SGCL_INLINE_HOT bool exists() const noexcept {
            return bool(_node);
        }

        SGCL_INLINE_HOT bool is_element() const noexcept {
            return type() == kind::element;
        }

        SGCL_INLINE_HOT bool is_text() const noexcept {
            return type() == kind::text;
        }

        // The name as the document writes it ("svg:rect"); the target of
        // an instruction; empty for the rest. By value — a word — since
        // xml() has no string to refer to.
        string name() const noexcept;

        // The name without its prefix ("rect")
        string local_name() const noexcept;

        // The namespace the name's prefix (or the default namespace)
        // stands for where the element was read, or, for one made, what
        // its own xmlns declaration gives it (set, the builder); "" for none
        string namespace_uri() const noexcept;

        // --- inside an element ---

        // The value of the attribute of this name ("id", "xlink:href",
        // "{http://www.w3.org/1999/xlink}href"); nullopt when there is none
        SGCL_API optional<string> attribute(string_view name) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        optional<string> attribute(std::same_as<std::nullptr_t> auto) const = delete;

        // The same with a value for when there is none: e.attribute("lang", "en")
        // (the fallback itself when there is none)
        SGCL_INLINE_HOT string attribute(string_view name, const string& fallback) const noexcept {
            auto a = attribute(name);
            return a ? *a : fallback;
        }
        string attribute(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // In the order of the document; empty for a node that is not an element
        slice<const attr> attributes() const noexcept;

        // Every node inside, in order: elements, texts, and the comments
        // and instructions a tree keeps
        slice<const xml> children() const noexcept;

        // The first element of this name inside, or xml() when there is none
        SGCL_API xml child(string_view name) const noexcept;
        xml child(std::same_as<std::nullptr_t> auto) const = delete;

        // The elements of this name inside, in order
        generator<xml> children(const string& name) const noexcept;

        // The text: of a text node, a comment and an instruction their
        // own; of an element, every text inside it and its descendants,
        // joined
        SGCL_API string text() const;

        // The tree nodes an XPath 1.0 expression selects from this node as
        // its document (xpath.h: an expression compiled once, attributes,
        // values of the other types); the prefixes of its names bound to
        // namespaces
        SGCL_API expected<vector<xml>, error> select(const string& path) const noexcept;
        SGCL_API expected<vector<xml>, error> select(const string& path, const map<string, string>& namespaces) const noexcept;

        // --- new versions (the node itself never changes) ---

        // This element with the attribute set, replacing one of the same
        // name or added at the end
        SGCL_API xml set(const string& name, const string& value) const;

        // This element without the attribute of that name
        SGCL_API xml erase(string_view name) const;
        xml erase(std::same_as<std::nullptr_t> auto) const = delete;

        // This element with the node added as its last child
        SGCL_API xml push_back(const xml& child) const;

        // --- writing ---

        SGCL_API string to_string(const style& s = compact) const;

        // --- canonical XML ---

        // The canonicalizations of XML: Canonical XML 1.0 (W3C, 2001) and 1.1
        // (2008), Exclusive XML Canonicalization 1.0 (2002)
        enum class canonical_method : uint8_t {
            c14n_1_0,
            c14n_1_1,
            exclusive
        };

        // What a canonicalization takes (below the class: it holds nodes)
        struct canonical_options;

        // The canonical form of this node as the element of a document, or of
        // the subtree the options name: UTF-8, every start and end tag
        // written, attributes and namespace declarations sorted, the
        // superfluous declarations left out, the escapes of the
        // canonicalization. invalid_argument for a subtree or an exclusion
        // that is no node of this tree. A tree read with the default options
        // has no white space between elements: canonicalize reads the text
        // as a canonicalization has to
        string canonical() const;
        SGCL_API string canonical(const canonical_options& o) const;

        // A document's text canonicalized: read with its white space and,
        // for the #WithComments forms, its comments, then canonical(o)
        static expected<string, error> canonicalize(const string& document);
        SGCL_API static expected<string, error> canonicalize(const string& document, const canonical_options& o);

        // The options of an algorithm's URI in XML Signature
        // (http://www.w3.org/2001/10/xml-exc-c14n#WithComments...), nullopt
        // for another
        SGCL_API static optional<canonical_options> canonical_algorithm(string_view uri) noexcept;

        // The same node: kinds, names, namespaces, values, children in
        // order; attributes in any order, as XML has them
        SGCL_INLINE_HOT friend bool operator==(const xml& a, const xml& b) noexcept {
            return _equal(a, b);
        }

    private:
        template<class> friend class detail::XmlTreeBuilder;
        template<class> friend class detail::XmlScanner;
        friend class detail::XmlOut;
        friend class detail::XmlMapper;
        friend class builder;
        friend struct detail::XmlIdentity;
        friend struct detail::XmlNodeText;
        friend class detail::XmlReaderState;   // the reader's state, which a nested class was

        // nodes the reader makes, of text it has checked
        static xml comment_of(const string& text) noexcept;
        static xml text_of(const string& text, bool cdata) noexcept;
        static xml instruction_of(const string& target, const string& data) noexcept;

        // The root of a document a reader's state reads to its end, and
        // in `at` where the root began, for a mapping's error
        SGCL_API static expected<xml, error> _parse_with(detail::XmlReaderState& r, uint64_t& at);

        // The parses of the typed forms: a state on the stack, or in the
        // task's frame, no handle made; `at` where the root began (in the
        // frame of the task that awaits)
        SGCL_API static expected<xml, error> _parse_root(string_view text, const options& o, uint64_t& at);
        SGCL_API static expected<xml, error> _parse_root(const io::reader& in, const options& o, uint64_t& at);
        SGCL_API static async::task<expected<xml, error>> _async_parse_root(io::reader in, options o, uint64_t& at) noexcept;

        template<class T>
        expected<T, error> _as(uint64_t offset, detail::CallView view = {}) const;

        template<class T>
        static expected<T, error> _typed(expected<xml, error>&& tree, uint64_t at, detail::CallView view = {});

        template<class T>
        static expected<T, error> _parse_text(string_view text, const options& o, detail::CallView view);

        template<class T>
        static expected<xml, error> _from(string_view name, const T& value, detail::CallView view);
        SGCL_API static generator<xml> _children(xml self, string wanted) noexcept;

        SGCL_INLINE_HOT explicit xml(const tracked_ptr<const detail::XmlNode>& node) noexcept
        : _node(node) {
        }

        SGCL_API static bool _equal(const xml& a, const xml& b) noexcept;
        static bool _matches(std::string_view qname, std::string_view local, std::string_view uri, std::string_view wanted) noexcept;

        tracked_ptr<const detail::XmlNode> _node;

    };

    // What a canonicalization takes: the method; the comments kept (the
    // #WithComments forms); for the exclusive one, the prefixes of
    // InclusiveNamespaces' PrefixList ("#default" the default namespace); a
    // node of the tree whose subtree alone is canonicalized, with the
    // namespaces and the xml: attributes its ancestors give it (XML
    // Signature's URI="#id"); a node of the tree whose subtree is left out
    // (the enveloped signature). xml() for neither
    struct xml::canonical_options {
        canonical_method method = canonical_method::c14n_1_1;
        bool comments = false;
        vector<string> inclusive_prefixes;
        xml subtree;
        xml exclude;
    };

    inline constexpr xml::style xml::compact {};
    inline constexpr xml::style xml::pretty {2, false};

    namespace detail {
        struct XmlTextNode : XmlNode {
            string text;
        };

        struct XmlInstructionNode : XmlNode {
            string target;
            string data;
        };

        struct XmlElementNode : XmlNode {
            string name;
            string local;
            string uri;
            // made once, the elements dying with their buffers: a slice
            // attributes() or children() gave outlives the element
            // (detail::CollectedArray, DESIGN 1069); a new version shares
            // what it does not change
            sgcl::detail::CollectedArray<xml::attr> attributes;
            sgcl::detail::CollectedArray<xml> children;
        };

        // The text of a text or a comment node, the data of an instruction
        // (n is one of them): by reference, no copy (XPath's string value
        // of a node)
        struct XmlNodeText {
            SGCL_INLINE_HOT static const string& of(const xml& n) noexcept {
                if (n._node->kind == uint8_t(xml::kind::instruction)) {
                    return static_cast<const XmlInstructionNode*>(n._node.get())->data;
                }
                return static_cast<const XmlTextNode*>(n._node.get())->text;
            }
        };

        SGCL_INLINE_HOT const XmlElementNode* xml_element(const tracked_ptr<const XmlNode>& n) noexcept {
            return n && n->kind == uint8_t(xml::kind::element) ? static_cast<const XmlElementNode*>(n.get()) : nullptr;
        }

        // The part of a name after its prefix
        SGCL_INLINE_HOT std::string_view xml_local(std::string_view qname) noexcept {
            auto c = qname.find(':');
            return c == std::string_view::npos ? qname : qname.substr(c + 1);
        }
    }

    // One token of a document, as xml::reader::next() gives it: the start
    // of an element with its name and attributes, its end, a run of text
    // (a CDATA section is text too, and the text of an element may come in
    // more than one token: before and after a CDATA section or a comment),
    // a comment, a processing instruction — the XML declaration is one,
    // named "xml" — or the DOCTYPE declaration, whole and uninterpreted.
    // A value: kept as long as wanted, after the reader has moved on.
    class xml::token {
    public:
        enum class kind : uint8_t {
            start_element,
            end_element,
            text,
            comment,
            instruction,
            doctype
        };

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // The element's name as written ("svg:rect"), the target of an
        // instruction, the root's name a DOCTYPE declaration gives
        SGCL_INLINE_HOT const string& name() const noexcept {
            return _name;
        }

        SGCL_INLINE_HOT const string& local_name() const noexcept {
            return _local;
        }

        SGCL_INLINE_HOT const string& namespace_uri() const noexcept {
            return _uri;
        }

        // Of a start: in the order of the tag
        SGCL_INLINE_HOT slice<const xml::attr> attributes() const noexcept {
            return _attributes.as_slice();   // the buffer's: the attributes live as long as the slice
        }

        // The same with a value for when there is none
        SGCL_INLINE_HOT string attribute(string_view name, const string& fallback) const noexcept {
            auto a = attribute(name);
            return a ? *a : fallback;
        }
        // No key of a null pointer, as in the lookups above
        string attribute(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // By name as written or {namespace}local; nullopt when absent
        SGCL_API optional<string> attribute(string_view name) const noexcept;
        optional<string> attribute(std::same_as<std::nullptr_t> auto) const = delete;

        // The text, the comment, the instruction's data (the declaration's
        // is `version="1.0" encoding="UTF-8"`), or the DOCTYPE declaration
        // after its keyword ("html PUBLIC ...")
        SGCL_INLINE_HOT const string& text() const noexcept {
            return _text;
        }

        SGCL_INLINE_HOT bool is_start(string_view name) const noexcept {
            return _kind == kind::start_element && xml::_matches(_name.as_string_view(), _local.as_string_view(), _uri.as_string_view(), name);
        }
        bool is_start(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_INLINE_HOT bool is_end(string_view name) const noexcept {
            return _kind == kind::end_element && xml::_matches(_name.as_string_view(), _local.as_string_view(), _uri.as_string_view(), name);
        }
        bool is_end(std::same_as<std::nullptr_t> auto) const = delete;

    private:
        friend class detail::XmlScanner<xml>;
        template<class> friend class detail::XmlTreeBuilder;
        friend class detail::XmlReaderState;

        kind _kind = kind::text;
        bool _cdata = false;     // a text from a CDATA section: kept when it is white space alone
        string _name;
        string _local;
        string _uri;
        string _text;
        // made once, the elements dying with their buffer: a slice
        // attributes() gave outlives the token, and the element node made
        // of it shares them (detail::CollectedArray, DESIGN 1069)
        sgcl::detail::CollectedArray<xml::attr> _attributes;
    };

    namespace detail {
        // A tree built out of tokens: elements on a stack as they open,
        // their children on one shared stack, the text of an element
        // gathered across its pieces (text, CDATA, text) into one node
        template<class Xml>
        class XmlTreeBuilder {
        public:
            using token = typename Xml::token;
            using kind = typename token::kind;

            SGCL_INLINE_HOT explicit XmlTreeBuilder(const typename Xml::options& o) noexcept
            : _keep_comments(o.keep_comments), _keep_whitespace(o.keep_whitespace) {
            }

            SGCL_INLINE_HOT bool open() const noexcept {
                return !_frames.empty();
            }

            // The pieces of a text joined in counted plain memory from here
            // on: a builder a task's frame holds across its suspensions
            // (XmlReaderState::co_read; RULES 3.6 e, DESIGN 1418). A builder
            // on the stack of a call that never suspends (xml::reader::read)
            // keeps them on the ordinary allocator (RULES 3.6 d)
            SGCL_INLINE_HOT void make_counted() noexcept {
                _text.make_counted();
            }

            // A token inside an element being built, or the first of one;
            // the element once its end came
            optional<Xml> feed(token&& t) {
                switch (t._kind) {
                    case kind::start_element: {
                        _flush_text(false);
                        Frame f;
                        f.name = std::move(t._name);
                        f.local = std::move(t._local);
                        f.uri = std::move(t._uri);
                        f.attributes = std::move(t._attributes);
                        f.first = _children.size();
                        _frames.push_back(std::move(f));
                        return nullopt;
                    }
                    case kind::end_element: {
                        // a text with nothing beside it is the element's
                        // whole content
                        _flush_text(_children.size() == _frames.back().first);
                        auto& f = _frames.back();
                        auto e = make_tracked<XmlElementNode>();
                        e->kind = uint8_t(Xml::kind::element);
                        e->name = std::move(f.name);
                        e->local = std::move(f.local);
                        e->uri = std::move(f.uri);
                        e->attributes = std::move(f.attributes);
                        size_t first = f.first;
                        if (_children.size() > first) {
                            e->children = sgcl::detail::CollectedArray<Xml>::moved(_children.data() + first, _children.size() - first);
                            _children.resize(first);
                        }
                        _frames.pop_back();
                        Xml node{tracked_ptr<const XmlNode>(std::move(e))};
                        if (_frames.empty()) {
                            return node;
                        }
                        _children.push_back(std::move(node));
                        return nullopt;
                    }
                    case kind::text:
                        _cdata = _cdata || t._cdata;
                        if (_pieces == 0) {
                            _first_piece = std::move(t._text);
                        } else {
                            if (_pieces == 1) {
                                _text.clear();
                                _text.append(_first_piece.data(), _first_piece.size());
                            }
                            _text.append(t._text.data(), t._text.size());
                        }
                        ++_pieces;
                        return nullopt;
                    case kind::comment:
                        if (_keep_comments) {
                            _flush_text(false);
                            _children.push_back(Xml::comment_of(std::move(t._text)));
                        }
                        return nullopt;
                    case kind::instruction:
                        _flush_text(false);
                        _children.push_back(Xml::instruction_of(std::move(t._name), std::move(t._text)));
                        return nullopt;
                    case kind::doctype:
                        return nullopt;
                }
                return nullopt;
            }

            // The text gathered outside any element: a text node, or
            // nullopt when there is none or it is white space the options
            // leave out; `whole`: the text is all the content of the
            // element around it (its start tag before, its end tag after)
            SGCL_INLINE_HOT optional<Xml> take_text(bool whole) {
                if (!_pieces) {
                    return nullopt;
                }
                bool cdata = _cdata;
                string t = _joined();
                bool blank = _blank(t);
                if (blank && !_kept(t, whole, cdata)) {
                    return nullopt;
                }
                return Xml::text_of(t, cdata && blank);
            }

            SGCL_INLINE_HOT bool has_text() const noexcept {
                return _pieces != 0;
            }

        private:
            struct Frame {
                string name;
                string local;
                string uri;
                sgcl::detail::CollectedArray<typename Xml::attr> attributes;
                size_t first = 0;
            };

            SGCL_INLINE_HOT static bool _blank(const string& t) noexcept {
                return std::all_of(t.begin(), t.end(), [](char c) { return xml_space(c); });
            }

            SGCL_INLINE_HOT string _joined() {
                string t = _pieces == 1 ? std::move(_first_piece) : string(std::string_view(_text.data(), _text.size()));
                _pieces = 0;
                _cdata = false;
                _first_piece = string();
                _text.clear();
                return t;
            }

            // Whether a text of white space alone stays: the options keep
            // it, or it is the element's whole content, or a CDATA section
            // is in it (only the white space between elements is left out);
            // an empty one (an empty CDATA section) only when the options
            // keep white space, as before
            SGCL_INLINE_HOT bool _kept(const string& t, bool whole, bool cdata) const noexcept {
                return _keep_whitespace || ((whole || cdata) && !t.empty());
            }

            SGCL_INLINE_HOT void _flush_text(bool whole) {
                if (!_pieces) {
                    return;
                }
                bool cdata = _cdata;
                string t = _joined();
                bool blank = _blank(t);
                if (blank && !_kept(t, whole, cdata)) {
                    return;
                }
                _children.push_back(Xml::text_of(t, cdata && blank));
            }

            bool _keep_comments;
            bool _keep_whitespace;
            bool _cdata = false;      // a piece of the text gathered came from a CDATA section
            vector<Frame> _frames;
            vector<Xml> _children;
            string _first_piece;
            // the pieces of a text past the first, joined: plain, in the
            // builder's mode (make_counted), its room kept from text to text
            // and given back with the builder; at most the element's text
            // (EncodingCountedHolders.AnXmlParseOfAStreamLeavesTheCountWhereItWas)
            ElementBlock<char> _text;
            size_t _pieces = 0;
        };
    }

    namespace detail {
        // What the typed reads of xml::reader (templates, detail/xml_fields.h)
        // ask of its state (src/encoding/xml_state.h), which they cannot
        // see: the node read whole, where it began, and the place for the
        // error of a node that is not the T asked for
        struct XmlReaderAccess {
            // The scanner's working blocks into a report: 2 counted (the
            // scratch and the attribute places) in a handle's state, 0 on a
            // synchronous parse's stack
            SGCL_API static void report(const XmlReaderState& s, BlockReport& r) noexcept;

            SGCL_API static const optional<xml::error>& last_error(const XmlReaderState& s) noexcept;

            SGCL_API static optional<xml> read(XmlReaderState& s);

            SGCL_API static async::task<optional<xml>> async_read(const tracked_ptr<XmlReaderState>& s);

            // Where the node read() gave last began
            SGCL_API static uint64_t node_offset(const XmlReaderState& s) noexcept;

            // A node that was not the T asked for: the reader stops with it
            SGCL_API static void fail(XmlReaderState& s, xml::error e) noexcept;
        };
    }

    // The tokens of a document, one at a time, from a string or from a
    // stream: next() gives the next token, peek() the one next() will
    // give, read() the next node whole — an element with everything inside
    // it — and skip() passes over it. Each reads on the thread that calls
    // it; in a task, async_next(), async_peek(), async_read() and
    // async_skip() give the worker back while the stream waits (a document
    // in memory never waits).
    //
    //     xml::reader r(io::open("feed.xml").value());
    //     while (auto t = r.peek()) {
    //         if (t->is_start("entry")) {
    //             xml entry = r.read().value();   // the whole <entry>
    //             ...
    //         } else {
    //             r.next();
    //         }
    //     }
    //     if (auto& e = r.last_error()) { ... e->message() ... }
    //
    // nullopt at the end of the document, and on an error, which
    // last_error() then keeps: the style of a loop, as with
    // buffered_reader::lines(). read() and skip() stop, giving nullopt and
    // false, at the end tag of the element they are inside (which stays
    // for next()), so that `while (auto child = r.read())` goes over
    // the children of the element whose start was the last token. They
    // leave out what a tree leaves out (options: keep_comments,
    // keep_whitespace), and the XML and DOCTYPE declarations.
    //
    // Nothing of the document is held past the token being read: a tag,
    // a text or a comment at a time, up to options::max_token_size.
    //
    // A handle of one word (DESIGN 866, 870): the scanner, the token peeked
    // and the error are a state in managed memory, and a copy is the same
    // reader (a read through one advances every copy); a reader moved from
    // is the same reader too. A task's form writes the state, never the
    // handle, so `r.async_next().wait()` is right wherever r lies. A reader
    // made by its default constructor is empty: operator bool is false, ==
    // compares, every other operation throws std::logic_error.
    class xml::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;

        reader() noexcept = default;

        SGCL_API explicit reader(const string& text) noexcept;

        SGCL_API reader(const string& text, const options& o) noexcept;

        // std::invalid_argument for an empty in
        SGCL_API explicit reader(const io::reader& in);

        SGCL_API reader(const io::reader& in, const options& o);

        // What went wrong, with its offset, line, column and the path of
        // the elements open ("/catalog/book"); nullopt while nothing has
        SGCL_API const optional<error>& last_error() const;

        // The byte of the input where the next token starts
        SGCL_API uint64_t offset() const;

        // The elements open around the next token
        SGCL_API uint32_t depth() const;

        // The next token; nullopt at the end or on an error
        SGCL_API optional<token> next() const;

        // The same in a task: `co_await r.async_next()`
        SGCL_API async::task<optional<token>> async_next() const;

        // The token next() gives next, left where it is
        SGCL_API optional<token> peek() const;

        SGCL_API async::task<optional<token>> async_peek() const;

        // The next node whole: an element with its subtree, a text (the
        // pieces of one text joined), a comment or an instruction as the
        // options keep them; nullopt at the end tag of the element around
        // it, at the end of the document, on an error
        SGCL_API optional<xml> read() const;

        // The next element as a value of T (detail/xml_fields.h); nullopt
        // at the end tag of the element around it, at the end, and when
        // the element is not a T, which last_error() then says, with the
        // path inside it ("/book/price") and the offset of its start
        template<class T>
        optional<T> read() const;

        template<class T>
        async::task<optional<T>> async_read() const;

        // The next element read through a mapper of T
        template<class T>
        optional<T> read(const mapper<T>& m) const;

        template<class T>
        async::task<optional<T>> async_read(mapper<T> m) const;

        SGCL_API async::task<optional<xml>> async_read() const;

        // Passes over the node read() would give: true, or false where
        // read() gives nullopt
        SGCL_API bool skip() const;

        SGCL_API async::task<bool> async_skip() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::XmlReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::XmlReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XmlReaderState>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty reader
        SGCL_INLINE_HOT const tracked_ptr<detail::XmlReaderState>& _held() const {
            return io::detail::held(_s, "encoding::xml::reader");
        }

        // The node read as a T: its error kept by the reader
        template<class T>
        static optional<T> _typed_node(detail::XmlReaderState& s, optional<xml> node, detail::CallView view = {});

        // The task of a typed read: over the state's word, never the
        // handle, which may be gone before the task ends; m the mapper the
        // task keeps, or nullptr
        template<class T, class M>
        static async::task<optional<T>> _co_read(tracked_ptr<detail::XmlReaderState> s, M m);

        tracked_ptr<detail::XmlReaderState> _s;
    };

    namespace detail {
        // The writing both xml::writer and to_string do: into a
        // TextBlock, the tag of an element left open for its attributes
        // until something comes after them, names checked, text escaped,
        // and the first mistake kept
        class XmlOut {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(XmlOut) == 1080);
                static_assert(alignof(XmlOut) == 8);
                static_assert(offsetof(XmlOut, out) == 0);
                static_assert(offsetof(XmlOut, failure) == 56);
                static_assert(offsetof(XmlOut, _indent) == 144);
                static_assert(offsetof(XmlOut, _tag_open) == 145);
                static_assert(offsetof(XmlOut, _any) == 146);
                static_assert(offsetof(XmlOut, _stopped) == 147);
                static_assert(offsetof(XmlOut, _open) == 152);
                static_assert(offsetof(XmlOut, _names) == 456);
                static_assert(offsetof(XmlOut, _attributes_at) == 568);
                static_assert(offsetof(XmlOut, _attributes) == 576);
                static_assert(offsetof(XmlOut, _attribute_count) == 960);
                static_assert(offsetof(XmlOut, _more_attributes) == 968);
                static_assert(offsetof(XmlOut, _attribute_index) == 1016);
                static_assert(offsetof(XmlOut, limit) == 1064);
                static_assert(offsetof(XmlOut, too_long) == 1072);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
        public:
            SGCL_INLINE_HOT explicit XmlOut(uint8_t indent) noexcept
            : _indent(indent) {
            }

            XmlOut(const XmlOut&) = delete;
            XmlOut& operator=(const XmlOut&) = delete;

            // The addresses the inline attributes keep of names a tree
            // holds, zeroed with volatile stores (RULES 3.5): to_string's
            // dead frame keeps none (the inline levels zero theirs,
            // ElementBlock)
            SGCL_API ~XmlOut();

            // The room past `keep` bytes given back (a writer's flush, as
            // the text gives its room back, DESIGN 561 (2), 879): the open
            // elements and their names kept; a closed tag's attributes and
            // their index, needed no more, let go of
            SGCL_API void shrink_keeping(size_t keep) noexcept;

            // the text written and not flushed: plain blocks lent by the
            // thread (to_string), or a writer's counted ones, a flush giving
            // back the room past an io block (8 KiB), a failed write all of
            // it (EncodingCountedHolders.AnXmlWritersTextIsCounted,
            // AnXmlWriterLetGoOfFlushedKeepsAnIoBlock)
            TextBlock out;
            optional<error> failure;   // the first mistake

            // The text, the open elements, their names and the open tag's
            // attributes in counted plain memory (TextBlock, ElementBlock;
            // DESIGN 1418): an xml::writer's state, which the collector
            // destroys, before anything is written
            SGCL_API void make_counted() noexcept;

            // The writing has stopped: a mistake was made (failure), or
            // stop() was called; nothing more is written
            SGCL_INLINE_HOT bool stopped() const noexcept {
                return _stopped;
            }

            // The writing stops without a mistake (a writer's stream failed
            // for good): failure stays as it is
            SGCL_INLINE_HOT void stop() noexcept {
                _stopped = true;
            }

            // The open elements, their names and the open tag's attributes
            // given back, depth() 0: a stopped writer's work ended (RULES 3.6 e)
            SGCL_API void let_go_levels() noexcept;

            // The five blocks into a report (counted: 5 in a writer's state,
            // 0 in one call's writing)
            SGCL_API void report(BlockReport& r) const noexcept;

            // A mistake found outside the core (a value with no form in
            // XML): kept unless one came first, and the writing stops
            SGCL_API void fail(error e) noexcept;

            SGCL_INLINE_HOT void declaration() noexcept {
                if (_stopped) {
                    return;
                }
                if (_any) {
                    return _fail(errc::syntax, "the XML declaration after something was written");
                }
                out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>";
                _any = true;
            }

            // `held`: the name's characters outlive the element's end (a
            // node of a tree node() walks, whose names the tree holds), so
            // the level keeps a view of them; otherwise (a writer's name,
            // which may be a temporary) a copy in _names. The prefix xmlns
            // (section 3) is weighed for a writer's name alone, and only
            // for a name the check of the name found starting with 'x' (no
            // test of its own on the usual path): a tree's names were
            // weighed once, when the tree was made (xml(name), the builder,
            // the reader)
            SGCL_API void start(std::string_view name, bool held = false) noexcept;

            // A namespace declaration (section 3) is weighed as start
            // weighs the prefix xmlns: a writer's attribute alone, found by
            // the check of the name (set and the builder weighed a tree's)
            SGCL_API void attribute(std::string_view name, std::string_view value, bool held = false) noexcept;

            SGCL_INLINE_HOT void text(std::string_view t) noexcept {
                if (_stopped || t.empty()) {
                    return;
                }
                _close_tag();
                if (!_open.empty()) {
                    _open.back().mixed = true;
                }
                _escape(t, false);
                _any = true;
            }

            // White space alone that a read took from a CDATA section, written
            // as one (cdata) so that a read keeps it again
            SGCL_API void blank_cdata(std::string_view t) noexcept;

            // A CDATA section, "]]>" split across two; a carriage return (a
            // character reference: a read makes one in a CDATA section a
            // line feed) between the sections as &#xD;
            SGCL_API void cdata(std::string_view t) noexcept;

            SGCL_API void comment(std::string_view t) noexcept;

            SGCL_API void instruction(std::string_view target, std::string_view data) noexcept;

            SGCL_API void end() noexcept;

            SGCL_API void node(const xml& n) noexcept;

            SGCL_INLINE_HOT size_t depth() const noexcept {
                return _open.size();
            }

        private:
            // An open element: its name where _names holds it (the names of
            // the open elements one after another, a buffer that grows and
            // shrinks with the nesting, and not a string each: an element
            // is no allocation), and what is inside it so far
            struct Level {
                const char* held;       // the name where its tree holds it, or null: in _names at name_at
                size_t name_at;
                size_t name_size;
                bool content = false;   // an element or a comment inside
                bool mixed = false;     // text inside: written as it is, no lines added
            };

            // An attribute name of the open tag: held by its tree, or in
            // _names at `at`
            struct Span {
                const char* held;
                size_t at;
                size_t size;
            };

            // The attributes of a tag compared pairwise up to here, through
            // an index past it
            static constexpr size_t AttributesInline = 16;

            // The open elements kept in the object itself, before a block is
            // made (256 bytes): a document of a few levels, a writer made per
            // record, makes none
            static constexpr size_t InlineLevels = 8;
            static constexpr size_t InlineNames = 64;   // and the characters of their names

            SGCL_INLINE_HOT std::string_view _name(const Level& l) const noexcept {
                return l.held ? std::string_view(l.held, l.name_size) : std::string_view(_names.data() + l.name_at, l.name_size);
            }

            SGCL_INLINE_HOT std::string_view _attribute(size_t i) const noexcept {
                const Span& a = i < AttributesInline ? _attributes[i] : _more_attributes[i - AttributesInline];
                return a.held ? std::string_view(a.held, a.size) : std::string_view(_names.data() + a.at, a.size);
            }

            // A mistake of the calls, not of an input text: no place
            SGCL_API void _fail(errc code, const std::string& what) noexcept;

            // Whether the open tag, past AttributesInline attributes, has
            // `name` already: its index probed
            SGCL_API bool _indexed(std::string_view name) const noexcept;

            // The index of the open tag's attributes made again at `slots`
            // (a power of two, at least twice the attributes), or the last
            // attribute put in it
            SGCL_API void _index(size_t slots) noexcept;
            SGCL_API void _index_last() noexcept;

            // A name of start or attribute that is no QName; its text made
            // out of their line (no copy of the name's view kept on their
            // stack for it)
            SGCL_COLD void _fail_qname(std::string_view name) noexcept {
                _fail(errc::syntax, "'" + std::string(name) + "' is not a qualified name");
            }

            // A mistake of section 3: an element of the prefix xmlns (no
            // `wrong`) or a declaration it forbids; its text made out of
            // the line of start and attribute
            SGCL_API SGCL_COLD void _fail_xmlns(std::string_view name, std::string_view value, const char* wrong) noexcept;

            // The text passed the limit: let go, and the writing stops
            SGCL_API SGCL_COLD void _stop_too_long() noexcept;

            SGCL_INLINE_HOT void _close_tag() noexcept {
                if (_tag_open) {
                    out += '>';
                    _tag_open = false;
                    _names.truncate(_attributes_at);   // the tag's attribute names, needed no more
                }
            }

            SGCL_INLINE_HOT void _content() noexcept {
                if (!_open.empty()) {
                    _open.back().content = true;
                }
                _any = true;
            }

            // A new line and the indentation of `level`, where one goes: in
            // an element without text of its own, or between the nodes
            // outside every element
            SGCL_API void _break(size_t level) noexcept;

            // Text as character data or as an attribute's value: the five
            // characters XML writes as references where they would be read
            // as markup, the white space an attribute's value would lose to
            // normalization as character references, and a character XML
            // cannot hold at all (a control, an invalid byte of UTF-8) as
            // U+FFFD, as Go writes it
            SGCL_API void _escape(std::string_view t, bool attribute) noexcept;

            // Text written as it is (a comment, an instruction, CDATA), with
            // what XML cannot hold as U+FFFD
            SGCL_API void _clean(std::string_view t) noexcept;

            // One character that is a control or not ASCII: as it is when
            // XML holds it, U+FFFD otherwise; the bytes it took
            SGCL_API size_t _character(const char* p, const char* e) noexcept;

            uint8_t _indent;
            bool _tag_open = false;
            bool _any = false;
            bool _stopped = false;   // in the padding before _open: the layout stays
            // The open elements, their names, and the open tag's attributes
            // past AttributesInline with their index (positions + 1 under
            // the keyed hash: the names may be a document's from outside),
            // held as the text is (ElementBlock): plain where the
            // thread lends the levels and the names with the text to
            // to_string (XmlLent; the attributes past the first, needed by a
            // tag of many attributes alone, are the writing's own), counted
            // in an xml::writer's state. A writer
            // that flushes as it writes keeps its text within one block of
            // 8 KiB while these grow with the depth, the names and the
            // attributes it writes: plain and uncounted, 400 xml::writers of
            // 1 000 elements with names of 4 000 characters, flushed at every
            // element and let go of, peaked at 397.4 MB, and 400 of one tag
            // of 10 000 attributes flushed every 100 at 221.0 MB (24.4 and
            // 8.6 managed, before the handles); counted plain memory, which
            // the collector's trigger sees, 21 to 23 and 16
            // to 17 MB (DESIGN 1418; RULES 3.6 e, pitfall 34; bench_json letgo
            // xmldeep and xmlattrs; EncodingCountedHolders.
            // AnXmlWritersNamesAreCounted and AnXmlWritersAttributesAreCounted)
            ElementBlock<Level, InlineLevels> _open;
            // The names of the open elements a tree does not hold, one after
            // another, and after them, from _attributes_at, the names of the
            // open tag's attributes (cut off when the tag closes; the room stays
            // with the writer for the tags that follow)
            ElementBlock<char, InlineNames> _names;
            size_t _attributes_at = 0;
            Span _attributes[AttributesInline];   // the first attributes of the open tag
            size_t _attribute_count = 0;
            ElementBlock<Span> _more_attributes;  // past them
            ElementBlock<uint32_t> _attribute_index;
            friend class XmlLent;

        public:
            // The longest text the writing may make: a string's, for
            // to_string. An indented text grows with the square of the
            // depth (a tree 100000 deep indented by 255 is 1.3e12
            // characters), so it is measured at every line it begins and the
            // writing stops once it passes, as at a mistake (too_long). Last
            // in the object: the members the writing reads at every element
            // keep their places
            size_t limit = SIZE_MAX;
            bool too_long = false;
        };

        // The text and the buffers of a one-shot writing (xml::to_string),
        // lent by the thread for the call and given back emptied (as
        // JsonLent for JSON): the calls after the first allocate nothing but
        // the string they return. A few of each kept, none past KeepBytes.
        class XmlLent {
        public:
            SGCL_API explicit XmlLent(XmlOut& out) noexcept;

            XmlLent(const XmlLent&) = delete;
            XmlLent& operator=(const XmlLent&) = delete;

            SGCL_API ~XmlLent();

        private:
            static constexpr size_t KeepBytes = size_t(64) << 10;
            static constexpr size_t KeepSlots = 4;

            // A block and its room; a lent one past KeepBytes is let go of
            template<class T>
            struct Block {
                std::unique_ptr<T[]> block;
                size_t capacity = 0;
            };

            struct Kept {
                Block<char> out;
                Block<char> names;
                Block<XmlOut::Level> open;
            };

            struct Pool {
                Kept slots[KeepSlots];
                size_t count = 0;
            };

            SGCL_API static Pool& _pool() noexcept;

            XmlOut& _out;
        };

        // A node and everything inside it, walked with a stack of its own
        // rather than recursion: a tree a program built may be deeper than
        // a thread's stack would take

    }

    namespace detail {
        // What xml::writer's inline writes touch, and only that: the
        // writing into the text. The base of the writer's state, whose rest
        // — the stream, the stage of a task's write, the stream's error —
        // is the library's (src/encoding/xml.cpp); the handle's word holds
        // the state at this base
        struct XmlWriterCore {
            // The text, the open elements, their names and the open tag's
            // attributes in counted plain memory (XmlOut::make_counted,
            // called by the state's constructor in the library), counted by
            // the collector's trigger (RULES 3.6 e, DESIGN 1418); a flush
            // gives the text's room past an io block (8 KiB) back.
            XmlOut out;

            SGCL_INLINE_HOT explicit XmlWriterCore(uint8_t indent) noexcept
            : out(indent) {
            }
        };
    }


    // A writer of XML onto a stream: calls that make the document in
    // order, each returning the writer so that they chain, gathered in
    // memory until flush() writes them out. A mistake — a name that is
    // not a qualified name, an attribute after the content began, end()
    // with no element open, a comment holding "--" — is kept and given by
    // flush() (and last_error()), not thrown; nothing after it is written.
    //
    //     xml::writer w(io::stdout(), xml::pretty);
    //     w.start("catalog").start("book").attribute("id", "7").text("Dune").end().end();
    //     w.flush().value();
    //
    // Text and values are escaped as they need; a character XML cannot
    // hold is written as U+FFFD, as Go writes it. An element without
    // content is written <empty/>. The writer makes no namespace
    // declarations of its own: an xmlns attribute is an attribute.
    //
    // A handle of one word (DESIGN 866, 870): the text, the stream and the
    // error are a state in managed memory, a copy is the same writer (what
    // one writes, every copy flushes), a writer moved from is the same
    // writer, and `w.async_flush().wait()` is right wherever w lies. A
    // writer made by its default constructor is empty: operator bool is
    // false, == compares, every other operation throws std::logic_error.
    class xml::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;

        writer() noexcept = default;

        // std::invalid_argument for an empty out
        SGCL_API explicit writer(const io::writer& out, const style& s = compact);

        // <?xml version="1.0" encoding="UTF-8"?>: only first
        SGCL_INLINE_HOT const writer& declaration() const {
            _core().out.declaration();
            return *this;
        }

        SGCL_INLINE_HOT const writer& start(string_view name) const {
            _core().out.start(name);
            return *this;
        }

        SGCL_INLINE_HOT const writer& attribute(string_view name, string_view value) const {
            _core().out.attribute(name, value);
            return *this;
        }

        SGCL_INLINE_HOT const writer& text(string_view t) const {
            _core().out.text(t);
            return *this;
        }

        // A CDATA section; one holding "]]>" is written as two, a carriage
        // return between two as &#xD;
        SGCL_INLINE_HOT const writer& cdata(string_view t) const {
            _core().out.cdata(t);
            return *this;
        }

        SGCL_INLINE_HOT const writer& comment(string_view t) const {
            _core().out.comment(t);
            return *this;
        }

        SGCL_INLINE_HOT const writer& instruction(string_view target, string_view data = {}) const {
            _core().out.instruction(target, data);
            return *this;
        }

        // The end of the element started last
        SGCL_INLINE_HOT const writer& end() const {
            _core().out.end();
            return *this;
        }

        // A value of a program's type as the element `name`
        // (detail/xml_fields.h); a value with no form in XML is a mistake
        // kept as the others are
        template<class T>
        const writer& value(string_view name, const T& v) const;

        // A value through a view of T (the value a T, or one holding Ts)
        template<class V, class T>
        const writer& value(string_view name, const V& v, const mapper_view<T>& view) const;

        // A node of a tree, whole
        SGCL_INLINE_HOT const writer& node(const xml& n) const {
            _core().out.node(n);
            return *this;
        }

        SGCL_API const optional<error>& last_error() const;

        // The elements open
        SGCL_INLINE_HOT size_t depth() const {
            return _core().out.depth();
        }

        // Writes what was gathered: the error of the stream, or the first
        // mistake made (errc of the encoding category inside the io::error;
        // last_error() has it whole)
        SGCL_API expected<void, io::error> flush() const;

        // The same in a task: `co_await w.async_flush()`
        SGCL_API async::task<expected<void, io::error>> async_flush() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::XmlWriterCore>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::XmlWriterCore>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XmlWriterCore>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty writer: one plain
        // load of the handle's own word and its test, all a write pays for
        // the handle (held() and the dereference were two atomic loads of
        // the word, which the compiler keeps apart; DESIGN 870)
        SGCL_INLINE_HOT detail::XmlWriterCore& _core() const {
            auto* core = sgcl::detail::load_plain(_s);
            if (!core) [[unlikely]] {
                io::detail::used_empty("encoding::xml::writer");
            }
            return *core;
        }

        tracked_ptr<detail::XmlWriterCore> _s;
    };

    // An element made a child and an attribute at a time, without the copy
    // of the whole node each push_back of a value makes: for an element
    // of many children, built in a loop
    //
    //     xml::builder list("list");
    //     for (auto i : range(1000)) {
    //         list.push_back(xml("item", txt::format("{}", i)));
    //     }
    //     xml done = list.build();
    class xml::builder {
    public:
        using families = sgcl::families<encoding::family::builder>;
        explicit builder(const string& name);

        SGCL_API builder& set(const string& name, const string& value);
        SGCL_API builder& push_back(const xml& child);

        // The element; the builder is left empty, with the same name
        SGCL_API xml build() noexcept;

    private:
        string _name;
        vector<xml::attr> _attributes;
        vector<xml> _children;
    };
}

// --- definitions -------------------------------------------------------------

namespace sgcl::inline v1::encoding {
    namespace detail {
        SGCL_INLINE_HOT void xml_check_name(const string& name) {
            if (!xml_qname(name.as_string_view())) {
                throw invalid_argument("sgcl::encoding::xml: '" + std::string(name.as_string_view()) + "' is not a qualified name");
            }
        }

        // An element's name: a qualified name, not of the prefix xmlns
        SGCL_INLINE_HOT void xml_check_element(const string& name) {
            xml_check_name(name);
            if (xml_xmlns_element(name.as_string_view())) {
                throw invalid_argument("sgcl::encoding::xml: '" + std::string(name.as_string_view()) + "': an element with the prefix xmlns");
            }
        }

        // An attribute: a qualified name, and a namespace declaration
        // section 3 of Namespaces in XML lets a document hold
        SGCL_INLINE_HOT void xml_check_attribute(const string& name, const string& value) {
            xml_check_name(name);
            if (const char* wrong = xml_declaration_wrong(name.as_string_view(), value.as_string_view())) {
                throw invalid_argument("sgcl::encoding::xml: " + std::string(name.as_string_view()) + "=\"" + std::string(value.as_string_view()) + "\": " + wrong);
            }
        }

        // The namespace a new attribute's prefix stands for, as far as the
        // element itself tells: its own declarations and its own prefix
        SGCL_API string xml_attribute_namespace(std::string_view name, const XmlElementNode* e) noexcept;

        // A namespace declaration: xmlns, xmlns:p
        SGCL_INLINE_HOT bool xml_declaration(std::string_view name) noexcept {
            return name == "xmlns" || name.starts_with("xmlns:");
        }

        // The namespace the element's own declaration (the attribute
        // `declaration`, or none when it is gone) gives its prefix, put on
        // the element when its name has that prefix (or none, for xmlns)
        // and on its attributes of that prefix: what a parse gives an
        // element that declares it, as far as the element tells
        SGCL_API void xml_bind(XmlElementNode& e, std::string_view declaration) noexcept;

        SGCL_API tracked_ptr<XmlElementNode> xml_element_copy(const XmlElementNode& from) noexcept;
    }

    SGCL_INLINE_HOT xml::xml(const string& name, const string& text)
    : xml(name) {
        if (!text.empty()) {
            auto e = static_pointer_cast<detail::XmlElementNode>(const_pointer_cast<detail::XmlNode>(_node));
            e->children = detail::CollectedArray<xml>::made(1, [&](size_t) { return text_node(text); });
        }
    }

    SGCL_INLINE_HOT xml xml::comment_of(const string& text) noexcept {
        auto n = make_tracked<detail::XmlTextNode>();
        n->kind = uint8_t(kind::comment);
        n->text = text;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    SGCL_INLINE_HOT xml xml::instruction_of(const string& target, const string& data) noexcept {
        auto n = make_tracked<detail::XmlInstructionNode>();
        n->kind = uint8_t(kind::instruction);
        n->target = target;
        n->data = data;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    SGCL_INLINE_HOT xml xml::text_node(const string& text) noexcept {
        auto n = make_tracked<detail::XmlTextNode>();
        n->kind = uint8_t(kind::text);
        n->text = text;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    SGCL_INLINE_HOT xml xml::text_of(const string& text, bool cdata) noexcept {
        auto n = make_tracked<detail::XmlTextNode>();
        n->kind = uint8_t(kind::text);
        n->cdata = uint8_t(cdata);
        n->text = text;
        return xml(tracked_ptr<const detail::XmlNode>(std::move(n)));
    }

    SGCL_INLINE_HOT string xml::name() const noexcept {
        switch (type()) {
            case kind::element:
                return static_cast<const detail::XmlElementNode*>(_node.get())->name;
            case kind::instruction:
                return static_cast<const detail::XmlInstructionNode*>(_node.get())->target;
            default:
                return string();
        }
    }

    SGCL_INLINE_HOT string xml::local_name() const noexcept {
        switch (type()) {
            case kind::element:
                return static_cast<const detail::XmlElementNode*>(_node.get())->local;
            case kind::instruction:
                return static_cast<const detail::XmlInstructionNode*>(_node.get())->target;
            default:
                return string();
        }
    }

    SGCL_INLINE_HOT string xml::namespace_uri() const noexcept {
        auto e = detail::xml_element(_node);
        return e ? e->uri : string();
    }

    SGCL_INLINE_HOT bool xml::_matches(std::string_view qname, std::string_view local, std::string_view uri, std::string_view wanted) noexcept {
        if (!wanted.empty() && wanted[0] == '{') {
            auto close = wanted.find('}');
            return close != std::string_view::npos && uri == wanted.substr(1, close - 1) && local == wanted.substr(close + 1);
        }
        return qname == wanted;
    }

    SGCL_INLINE_HOT slice<const xml::attr> xml::attributes() const noexcept {
        auto e = detail::xml_element(_node);
        return e ? e->attributes.as_slice() : slice<const xml::attr>();
    }

    SGCL_INLINE_HOT slice<const xml> xml::children() const noexcept {
        auto e = detail::xml_element(_node);
        return e ? e->children.as_slice() : slice<const xml>();
    }

    SGCL_INLINE_HOT generator<xml> xml::children(const string& name) const noexcept {
        // the node and the name by value, into the frame: the body runs
        // later, when the caller's temporaries are gone
        return _children(*this, name);
    }

    SGCL_INLINE_HOT xml::builder::builder(const string& name)
    : _name(name) {
        detail::xml_check_element(name);
    }

    SGCL_INLINE_HOT xml::builder& xml::builder::push_back(const xml& child) {
        if (!child.exists()) {
            throw invalid_argument("sgcl::encoding::xml::builder::push_back: xml() is no node");
        }
        _children.push_back(child);
        return *this;
    }

}

#include <sgcl/encoding/detail/xml_fields.h>

// The files of xml: io's open and write_file under parse and stringify
#include <sgcl/encoding/detail/files.h>

namespace sgcl::inline v1::encoding {
    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::load(const string& path) {
        return detail::with_file(path, [](const io::reader& in) { return xml::parse<T>(in); });
    }

    template<class T>
    async::task<expected<T, xml::error>> xml::async_load(string path) noexcept {
        co_return co_await async::spawn_blocking([path] { return xml::load<T>(path); });
    }

    template<class T>
    SGCL_INLINE_HOT expected<void, xml::error> xml::save(string_view path, string_view name, const T& value) {
        auto text = stringify(name, value);
        if (!text) {
            return unexpected(text.error());
        }
        return detail::save_text(path, *text);
    }

    namespace detail {
        // The save on the pool, of a value owned already (task_value.h)
        template<class T>
        async::task<expected<void, xml::error>> xml_save_task(string path, string name, T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            co_return co_await async::spawn_blocking([path = std::move(path), name = std::move(name), value = std::move(value)] { return xml::save(path, name, value); });
        }

        template<class V, class T>
        async::task<expected<void, xml::error>> xml_save_task(string path, string name, V value, mapper_view<T> view) noexcept(std::is_nothrow_move_constructible_v<V>) {
            co_return co_await async::spawn_blocking([path = std::move(path), name = std::move(name), value = std::move(value), view = std::move(view)] { return xml::save(path, name, value, view); });
        }
    }

    // The value made owned before the task starts (DESIGN 677)
    template<class T>
    async::task<expected<void, xml::error>> xml::async_save(string path, string name, T value) noexcept(detail::nothrow_task_value<T>()) {
        return detail::xml_save_task(std::move(path), std::move(name), detail::task_value(value));
    }

    template<size_t N>
    async::task<expected<void, xml::error>> xml::async_save(string path, string name, const char (&value)[N]) noexcept {
        return detail::xml_save_task(std::move(path), std::move(name), string(value));
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, xml::error> xml::load(const string& path, const mapper<T>& m) {
        return detail::with_file(path, [&m](const io::reader& in) { return xml::parse(in, m); });
    }

    template<class T>
    async::task<expected<T, xml::error>> xml::async_load(string path, mapper<T> m) noexcept {
        co_return co_await async::spawn_blocking([path, m] { return xml::load(path, m); });
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<void, xml::error> xml::save(string_view path, string_view name, const V& value, const mapper_view<T>& view) {
        auto text = stringify(name, value, view);
        if (!text) {
            return unexpected(text.error());
        }
        return detail::save_text(path, *text);
    }

    template<class V, class T>
    async::task<expected<void, xml::error>> xml::async_save(string path, string name, V value, mapper_view<T> view) noexcept(detail::nothrow_task_value<V>()) {
        return detail::xml_save_task(std::move(path), std::move(name), detail::task_value(value), std::move(view));
    }
}

// Canonical XML: xml::canonical
#include <sgcl/encoding/detail/xml_c14n.h>

// XPath 1.0: xml::select and xpath
#include <sgcl/encoding/xpath.h>   // IWYU pragma: export (XPath 1.0, xml::select: one API)

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::xml) == 8);
    static_assert(alignof(sgcl::encoding::xml) == 8);
    static_assert(sizeof(sgcl::encoding::xml::builder) == 56);
    static_assert(alignof(sgcl::encoding::xml::builder) == 8);
    static_assert(sizeof(sgcl::encoding::xml::reader) == 8);
    static_assert(alignof(sgcl::encoding::xml::reader) == 8);
    static_assert(sizeof(sgcl::encoding::xml::token) == 56);
    static_assert(alignof(sgcl::encoding::xml::token) == 8);
    static_assert(sizeof(sgcl::encoding::xml::writer) == 8);
    static_assert(alignof(sgcl::encoding::xml::writer) == 8);
    static_assert(sizeof(sgcl::encoding::detail::XmlWriterCore) == 1080);
    static_assert(alignof(sgcl::encoding::detail::XmlWriterCore) == 8);
    static_assert(offsetof(sgcl::encoding::detail::XmlWriterCore, out) == 0);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
