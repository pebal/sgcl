//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/encoding/detail/mail_text.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/time/datetime.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A mail message (RFC 5322) with its MIME structure (RFC 2045–2049):
// built, written, parsed. The SMTP of net::smtp sends and receives it.
namespace sgcl::inline v1::encoding {
    class email;

    namespace detail {
        using namespace sgcl::detail;

        struct MailAccess;

        // A field of a head: the value as it came over the wire (raw and
        // wire: the text after the colon, its folds kept as CRLF, written as
        // it came), a value the library made (raw: a Content-Type with its
        // parameters, written folded), or a program's text, encoded when it
        // is written. plain: a wire value of one line, one space after the
        // colon and no blank at either end of the text, kept without that
        // space and written back as "name: value"; without an encoded word
        // it is header()'s text itself, handed out as the same string
        struct MailField {
            string name;
            string value;
            bool raw = false;
            bool wire = false;
            bool plain = false;
        };

        // An entity: a message's head and body, or a part's. A leaf holds
        // its content with the transfer encoding undone; a multipart its
        // parts; a message/rfc822 the message inside it.
        struct MailPart {
            vector<MailField> fields;
            vector<byte> content;
            // a message/rfc822 parsed: its text as it came, a view of the one
            // copy of the input the parse made (content empty then), so that
            // messages nested in messages do not each hold a copy of all that
            // is inside them
            slice<const byte> message_text;
            vector<tracked_ptr<MailPart>> parts;
            tracked_ptr<MailPart> message;
            bool default_rfc822 = false;   // a part of multipart/digest (RFC 2046 §5.1.5)
            bool generated_id = false;     // the root's Message-ID is the constructor's
            bool linked = false;           // ever held by a multipart or as a message: a part may hold it (mail_contains)
        };

        // c after the others of parts, marked as held (DESIGN 555)
        SGCL_API void mail_link(vector<tracked_ptr<MailPart>>& parts, const tracked_ptr<MailPart>& c) noexcept;

        SGCL_API vector<byte> mail_bytes(std::string_view s);

        inline std::string_view mail_view(const vector<byte>& v) noexcept {
            return std::string_view(reinterpret_cast<const char*>(v.data()), v.size());
        }

        // A part's content: its own bytes, or a parsed message/rfc822's text
        SGCL_INLINE_HOT std::string_view mail_content_view(const MailPart& p) noexcept {
            if (p.content.empty() && !p.message_text.empty()) {
                return std::string_view(reinterpret_cast<const char*>(p.message_text.data()), p.message_text.size());
            }
            return mail_view(p.content);
        }

        SGCL_API const MailField* mail_find(const MailPart& p, std::string_view name) noexcept;

        // A field's value as text: a raw one unfolded, trimmed, its encoded
        // words decoded; a program's as it gave it
        SGCL_API std::string mail_field_text(const MailField& f);

        // A raw field's value without its folds, for a structured reading
        SGCL_API std::string mail_field_structured(const MailField& f);

        // A program's field name: ftext (RFC 5322 §3.6.8), at most 900
        // characters, so that a line holds it with an encoded word of 75
        SGCL_API void mail_check_name(const string& name);

        // The value in the place of the first field of the name, the
        // others of the name gone; a field at the end when there was none
        SGCL_API void mail_set(MailPart& p, const string& name, const string& value, bool raw);

        SGCL_API void mail_remove(MailPart& p, std::string_view name);

        // The media type of a part and its parameters
        struct MailType {
            std::string type;   // "text/plain", lower case
            std::vector<MailParam> params;

            SGCL_API const std::string* param(std::string_view name) const noexcept;
        };

        SGCL_API MailType mail_type(const MailPart& p);

        SGCL_API std::string mail_disposition(const MailPart& p, std::vector<MailParam>* params = nullptr);

        SGCL_API std::string mail_filename(const MailPart& p);

        inline bool mail_is_multipart(const MailPart& p) {
            return !p.parts.empty() || mail_type(p).type.starts_with("multipart/");
        }

        // An attachment as a reader of mail takes it: a disposition of
        // "attachment", or a file's name on a part that is not the text
        // of the body, or a part that is not text in a multipart/mixed
        SGCL_API bool mail_is_attachment(const MailPart& p);

        // The content as text in UTF-8: its charset converted (a charset
        // txt does not know: the bytes as they are), its line breaks LF;
        // the string made once, read from the content where it lies
        SGCL_API string mail_text_of(const MailPart& p);

        // Text in UTF-8 as a part's content: its line breaks CRLF
        SGCL_API vector<byte> mail_crlf(std::string_view text);

        SGCL_API string mail_raw(std::string_view value);

        SGCL_API tracked_ptr<MailPart> mail_leaf(std::string_view content_type, vector<byte> content);

        SGCL_API tracked_ptr<MailPart> mail_text_leaf(std::string_view subtype, std::string_view text);

        // The value of a Content-Disposition: the type and the file's name;
        // invalid_argument for a type that is no token (RFC 2183: inline,
        // attachment, an extension's token), as a type a program set with
        // set_header would be when it is written into the line
        SGCL_API string mail_disposition_value(std::string_view type, std::string_view filename);

        SGCL_API std::string mail_domain_of(const MailPart& root);

        SGCL_API string mail_new_id(const MailPart& root);

        // The body's pieces as a program builds them: the text, the HTML,
        // the parts the HTML shows by Content-ID, the attachments
        struct MailPieces {
            tracked_ptr<MailPart> text;
            tracked_ptr<MailPart> html;
            vector<tracked_ptr<MailPart>> related;
            vector<tracked_ptr<MailPart>> attachments;
        };

        // A leaf with only the content fields of p and its content: the
        // root's body taken out of the root, whose head stays the message's
        SGCL_API tracked_ptr<MailPart> mail_content_copy(const MailPart& p);

        // The leaves of a tree of parts in their order, depth first (a part
        // with no parts is a leaf, the root too; a message/rfc822's message
        // is not walked into): f(leaf, parent) for each, parent the
        // multipart the leaf is in, null for the root; f gives false to stop
        // the walk, and then so does mail_leaves. A loop over a stack of the
        // multiparts open, not a call a level: a tree the program builds
        // nests as deep as it likes (DESIGN 545). Nothing may change the
        // tree during the walk (the stack points into its lists of parts)
        template<class F>
        bool mail_leaves(const tracked_ptr<MailPart>& root, F f) {
            struct Open {
                const MailPart* node;
                size_t next;   // the next of its parts to walk
            };
            sgcl::detail::SmallVector<Open, 16> open;
            const tracked_ptr<MailPart>* at = &root;
            const MailPart* parent = nullptr;
            for (;;) {
                if (!(*at)->parts.empty()) {
                    open.push_back({at->get(), 0});
                } else if (!f(*at, parent)) {
                    return false;
                }
                for (;;) {
                    if (open.empty()) {
                        return true;
                    }
                    Open& o = open[open.size() - 1];
                    if (o.next < o.node->parts.size()) {
                        parent = o.node;
                        at = &o.node->parts[o.next++];
                        break;
                    }
                    open.resize(open.size() - 1);
                }
            }
        }

        // Whether target is p or inside it, through parts and the messages
        // parts hold (DESIGN 555: linking p under target would make a cycle,
        // which the walks would follow without end). A loop over a stack,
        // each part looked at once (a part may sit in several places, and a
        // tree that shares parts has many more paths than parts); a part
        // with no parts and no message, or a target no part holds yet,
        // costs a compare
        SGCL_API bool mail_contains(const tracked_ptr<MailPart>& p, const MailPart* target);

        SGCL_API void mail_decompose(const tracked_ptr<MailPart>& root, MailPieces& out);

        SGCL_API tracked_ptr<MailPart> mail_multipart(std::string_view subtype, std::string_view extra = {});

        // The pieces back as the shape every reader of mail knows:
        // multipart/mixed of the body and the attachments, the body
        // multipart/alternative of the text and the HTML, the HTML
        // multipart/related with its inline parts; the head of the root
        // kept, its content fields those of the top entity
        SGCL_API void mail_recompose(MailPart& root, MailPieces& pc);

        template<class F>
        void mail_restructure(const tracked_ptr<MailPart>& root, F change) {
            MailPieces pc;
            mail_decompose(root, pc);
            change(pc);
            mail_recompose(*root, pc);
        }

        // The first text/plain (or text/html) of the body, as a reader of
        // mail shows it: never an attachment, the first alternative of its
        // kind
        SGCL_API const MailPart* mail_find_body(const tracked_ptr<MailPart>& root, std::string_view type);

        SGCL_API void mail_collect_attachments(const tracked_ptr<MailPart>& root, vector<tracked_ptr<MailPart>>& out);

        SGCL_API bool mail_address_field(std::string_view name) noexcept;

        SGCL_API bool mail_verbatim_field(std::string_view name) noexcept;
    }

    // A mail message: its head and its body, the MIME structure of the
    // body, written as RFC 5322 and RFC 2045–2049 have it and parsed from
    // what the mail of the world is. A handle of one word, as http's
    // request is: a copy is the same message.
    //
    //     encoding::email m("alice@example.com", {"bob@example.com"}, "Hi", "Hello, Bob.");
    //     encoding::email n({.from = "alice@example.com", .to = {"bob@example.com"}, .subject = "Hi"});
    //     m.set_html("<p>Hello, <b>Bob</b>.</p>");
    //     m.attach("report.pdf");
    //     string text = m.to_string();
    //
    // The head's fields are set and read by name; the addresses, the
    // subject, the date and the Message-ID have their own calls. Text
    // past ASCII in the head goes out as encoded words (RFC 2047), a
    // file's name as RFC 2231 has it; the body's parts get the transfer
    // encoding their content needs (7bit, quoted-printable, base64, 8bit
    // only where the transport takes it), lines are folded at 78, CRLF
    // everywhere, a boundary drawn at random and checked against the
    // content. The constructors set Date (now) and a Message-ID.
    //
    // Parsing is lenient as the readers of mail are: the obsolete syntax
    // of RFC 5322 §4, UTF-8 in the head (RFC 6532), LF for CRLF, a
    // multipart without its closing delimiter, a malformed encoded word
    // left as it is; only the limits refuse a message.
    class email
    : public mixin::file_format<email> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;

        class address;
        class part;

        // What a parse takes: the bytes of one entity's head, the nesting
        // of multiparts and messages, the parts of the whole message
        struct limits {
            size_t max_header_bytes = 256 * 1024;
            size_t max_depth = 32;
            size_t max_parts = 10000;
            size_t max_size = size_t(64) << 20;   // the bytes parse reads from a reader
        };

        // How a message is written: 8bit content where the transport
        // takes it (8BITMIME), UTF-8 in the head where it takes that
        // (SMTPUTF8, RFC 6532), the Bcc field or not
        struct write_options {
            bool allow_8bit = false;
            bool allow_utf8 = false;
            bool write_bcc = true;
        };

        // A message's common parts, set by name: with designated
        // initializers or field by field. An empty field, or an empty
        // element of a list, is not set. Each element of to, cc and bcc
        // is what add_to takes: one address or a list ("a@x, B <b@y>").
        // The recipients are lists, so braces without names
        // ({"a@x", "b@y", "Hi"}) do not compile.
        struct fields {
            string from;
            vector<string> to;
            vector<string> cc;
            vector<string> bcc;
            string subject;
            string text;
            string html;
        };

        // An empty message: Date now, a Message-ID, a body of empty text
        SGCL_API email();

        // A message of the fields set: set_from, add_to, add_cc, add_bcc,
        // set_subject, set_text and set_html called in this order for each
        // field and each element that is not empty. An address that does
        // not parse is invalid_argument, as from the setters.
        SGCL_API explicit email(const fields& f);

        // A message of a text from one address to others, each element of
        // to what add_to takes: the common case in one line. An address
        // that does not parse is invalid_argument.
        SGCL_API email(string_view from, const vector<string>& to, const string& subject, string_view text);

        // ---- the head

        // The first value of the field, as text: unfolded, its encoded
        // words decoded; "" when there is none
        SGCL_API string header(string_view name) const;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        string header(std::same_as<std::nullptr_t> auto) const = delete;

        // Every value of the field, in their order (Received)
        SGCL_API vector<string> header_all(string_view name) const;
        vector<string> header_all(std::same_as<std::nullptr_t> auto) const = delete;

        bool has_header(string_view name) const noexcept {
            return detail::mail_find(*_root, name) != nullptr;
        }
        bool has_header(std::same_as<std::nullptr_t> auto) const = delete;

        // Every field in its order, names as written, values as header()
        SGCL_API vector<pair<string, string>> headers() const;

        // The value as text, in the place of the first field of the name
        // (the others gone), or at the end; encoded when written. A name
        // that is not one (RFC 5322 §3.6.8) is invalid_argument.
        SGCL_API email& set_header(const string& name, const string& value);

        SGCL_API email& add_header(const string& name, const string& value);

        SGCL_API email& remove_header(string_view name);
        email& remove_header(std::same_as<std::nullptr_t> auto) = delete;

        // ---- the addresses

        SGCL_API optional<address> from() const;
        SGCL_API vector<address> to() const;
        SGCL_API vector<address> cc() const;
        SGCL_API vector<address> bcc() const;
        SGCL_API vector<address> reply_to() const;

        SGCL_API email& set_from(const address& a);
        SGCL_API email& set_from(string_view text);
        email& add_to(const address& a);
        email& add_to(string_view list);
        email& add_cc(const address& a);
        email& add_cc(string_view list);
        email& add_bcc(const address& a);
        email& add_bcc(string_view list);
        email& add_reply_to(const address& a);
        email& add_reply_to(string_view list);

        // ---- the subject, the date, the id

        string subject() const {
            return header("Subject");
        }

        SGCL_API email& set_subject(const string& text);

        // The Date field as RFC 5322 reads it (the obsolete zones too);
        // nullopt when there is none or it is not a date
        SGCL_API optional<time::datetime> date() const;

        SGCL_API email& set_date(const time::datetime& t);

        // The Message-ID as written, with its angle brackets
        SGCL_API string message_id() const;

        // An id given with or without its angle brackets
        SGCL_API email& set_message_id(string_view id);

        // ---- the body

        // The text of the body: its first text/plain that is not an
        // attachment, in UTF-8 with LF line breaks; "" when it has none
        SGCL_API string text() const;

        SGCL_API string html() const;

        // The text of the body, put where a reader of mail looks for it
        // (beside the HTML as multipart/alternative when there is one)
        SGCL_API email& set_text(string_view text);

        SGCL_API email& set_html(string_view html);

        // The file at path as an attachment: its name the path's last
        // element, its type by its extension; the error of a file that
        // cannot be read, the message unchanged
        SGCL_API expected<void, io::error> attach(string_view path);

        // Bytes as an attachment of the name, of the type given or, when
        // it is empty, the type of the name's extension; invalid_argument
        // for a type holding a control character (CR, LF among them)
        SGCL_API email& attach(string_view filename, span<const byte> data, string_view content_type = {});

        // A part the HTML shows by its Content-ID ("cid:..." in an src):
        // the file at path, or bytes of a name; the id it got
        SGCL_API expected<string, io::error> embed(string_view path);

        SGCL_API string embed(string_view filename, span<const byte> data, string_view content_type = {});

        // The attachments, in their order: the parts a reader of mail
        // offers to save (message/rfc822 parts among them)
        SGCL_API vector<part> attachments() const;

        // The body as a part: the root of the MIME tree, whose head is the
        // message's own
        part body() const;

        // A body of a program's own shape (multipart/signed, a calendar's
        // text/calendar): the part's content fields and content become the
        // message's, the message's other fields kept
        SGCL_API email& set_body(const part& p);

        // ---- writing

        // The message as text: CRLF line breaks, the head folded, MIME
        // version 1.0
        SGCL_API string to_string() const;
        SGCL_API string to_string(const write_options& o) const;

        // The same to a writer
        SGCL_API expected<void, io::error> write_to(const io::writer& w) const;

        SGCL_API expected<void, io::error> write_to(const io::writer& w, const write_options& o) const;

        // Into a file (an .eml), made or written over; the same in a task
        // (async_save(path), mixin::file_format's, over save(path))
        SGCL_API expected<void, error> save(string_view path) const;

        SGCL_API expected<void, error> save(string_view path, const write_options& o) const;

        using file_format::async_save;
        SGCL_API async::task<expected<void, error>> async_save(string path, write_options o) const noexcept;

        // ---- parsing

        // A text read where it lies (a string, a text slice, a std::string, a
        // literal, a std::string_view: RULES 4 "Text in"), or bytes; no text
        // converts to a span of bytes, nor bytes to a view, so the forms
        // never tie
        SGCL_API static expected<email, error> parse(string_view text);
        SGCL_API static expected<email, error> parse(string_view text, const limits& l);
        SGCL_API static expected<email, error> parse(span<const byte> data);
        SGCL_API static expected<email, error> parse(span<const byte> data, const limits& l);
        SGCL_API static expected<email, error> parse(const io::reader& in);
        SGCL_API static expected<email, error> parse(const io::reader& in, const limits& l);
        // A file read whole and parsed; async_load(path) is
        // mixin::file_format's, over load(path)
        SGCL_API static expected<email, error> load(string_view path);
        SGCL_API static expected<email, error> load(string_view path, const limits& l);
        using file_format::async_load;
        static async::task<expected<email, error>> async_load(string path, limits l) noexcept;

        // The same message: the same object
        friend bool operator==(const email& a, const email& b) noexcept {
            return a._root == b._root;
        }

    private:
        friend struct detail::MailAccess;

        SGCL_API explicit email(tracked_ptr<detail::MailPart> root) noexcept;

        SGCL_API void _init() noexcept;

        // A From set: a Message-ID the constructor made takes its domain
        SGCL_API void _from_changed();

        SGCL_API static tracked_ptr<detail::MailPart> _leaf_of(string_view filename, span<const byte> data, string_view content_type);

        SGCL_API email& _add_addresses(const char* name, string_view list);
        SGCL_API email& _add_address(const char* name, const address& a);
        SGCL_API vector<address> _addresses(std::string_view name) const;

        tracked_ptr<detail::MailPart> _root;
    };

    // An address of mail (RFC 5322 §3.4): a display name and an
    // addr-spec, "Alice Doe <alice@example.com>". A value; the text form
    // quotes the name as it needs and writes one past ASCII as encoded
    // words, as Go's mail.Address writes it.
    class email::address {
    public:
        address() noexcept = default;

        // An address read from text, "Alice <alice@example.com>" or
        // "alice@example.com"; one that is not an address throws
        // bad_expected_access<encoding::error> with parse's error
        SGCL_API explicit address(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit address(const char (&text)[N])
        : address(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        address(std::nullptr_t) = delete;

        // The name (any text, "" for none) and the addr-spec as given
        address(const string& name, const string& addr) noexcept
        : _name(name), _addr(addr) {
        }

        // The display name, decoded; "" when there is none
        const string& name() const noexcept {
            return _name;
        }

        // "alice@example.com"
        const string& addr() const noexcept {
            return _addr;
        }

        // The addr-spec's part before the last '@', and after it
        SGCL_API string local_part() const;

        SGCL_API string domain() const;

        // The address as a field writes it: "Alice <alice@example.com>",
        // "\"Doe, Alice\" <alice@example.com>", "=?utf-8?q?=C5=81ucja?=
        // <l@example.com>", or the addr-spec alone when there is no name
        SGCL_API string to_string() const;

        // One address; the error says where the text stops being one
        SGCL_API static expected<address, error> parse(string_view text);

        // An address list, groups' members in their place ("Team: a@x,
        // b@y;"), empty groups and elements skipped
        SGCL_API static expected<vector<address>, error> parse_list(string_view text);

        friend bool operator==(const address& a, const address& b) noexcept {
            return a._name == b._name && a._addr == b._addr;
        }

    private:
        string _name;
        string _addr;
    };

    // A part of a message's MIME tree (RFC 2045, RFC 2046): its head, and
    // its content or its parts (a multipart) or the message it holds
    // (message/rfc822). A handle, as email is: a copy is the same part,
    // and a part taken from a message is that message's.
    class email::part {
    public:
        // A part of text, of the type given ("text/plain", "text/calendar;
        // method=REQUEST"; charset=utf-8 added to a text type that has no
        // charset), or of bytes; a type of multipart ("multipart/mixed")
        // makes an empty multipart, its parts added by add().
        //
        // The text is read where it lies (a string, a text slice, a
        // std::string, a literal, a std::string_view: RULES 4 "Text in"),
        // its line ends made CRLF in a text/* part; bytes go as a span. No
        // text converts to a span of bytes, nor bytes to a view, so the two
        // forms never tie
        part(string_view content_type, string_view text)
        : _p(_make(content_type, text, true)) {
        }

        part(string_view content_type, span<const byte> data)
        : _p(_make(content_type, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()), false)) {
        }

        explicit part(string_view content_type)
        : _p(_make(content_type, std::string_view(), false)) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit part(const char (&content_type)[N])
        : part(sgcl::detail::array_text<char, std::char_traits<char>>(content_type)) {
        }

        // A null pointer is no type (a std::string_view would take it and
        // read address 0): refused at compile time, as a literal 0 is
        part(std::nullptr_t) = delete;

        // "text/plain", lower case, without the parameters
        string content_type() const {
            return string(detail::mail_type(*_p).type);
        }

        // A parameter of Content-Type ("charset", "boundary", "name"),
        // decoded; "" when there is none
        SGCL_API string param(string_view name) const;
        // No key of a null pointer, as in the lookups above
        string param(std::same_as<std::nullptr_t> auto) const = delete;

        string charset() const {
            return param("charset");
        }

        // The name of the file: Content-Disposition's filename (RFC 2231
        // decoded), else Content-Type's name; "" when there is none
        string filename() const {
            return string(detail::mail_filename(*_p));
        }

        // "attachment", "inline", or "" when the part has no disposition
        string disposition() const {
            return string(detail::mail_disposition(*_p));
        }

        // The Content-ID without its angle brackets
        SGCL_API string content_id() const;

        bool is_multipart() const {
            return detail::mail_is_multipart(*_p);
        }

        bool is_attachment() const {
            return detail::mail_is_attachment(*_p);
        }

        // The parts of a multipart, in their order
        SGCL_API vector<part> parts() const;

        // A part after the others of a multipart; invalid_argument when p
        // is this part or holds it, at any depth (a cycle)
        SGCL_API part& add(const part& p);

        // The content, its transfer encoding undone (a message/rfc822's
        // is the message's text)
        SGCL_API vector<byte> content() const;

        // The content as text in UTF-8: its charset converted (bytes in a
        // charset nobody here converts come as they are: charset() names
        // it), line breaks LF
        string text() const {
            return detail::mail_text_of(*_p);
        }

        // The message a message/rfc822 part holds
        SGCL_API optional<email> message() const;

        // ---- the head, as email's

        SGCL_API string header(string_view name) const;
        string header(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API vector<string> header_all(string_view name) const;
        vector<string> header_all(std::same_as<std::nullptr_t> auto) const = delete;

        bool has_header(string_view name) const noexcept {
            return detail::mail_find(*_p, name) != nullptr;
        }
        bool has_header(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API vector<pair<string, string>> headers() const;

        SGCL_API part& set_header(const string& name, const string& value);

        SGCL_API part& add_header(const string& name, const string& value);

        SGCL_API part& remove_header(string_view name);
        part& remove_header(std::same_as<std::nullptr_t> auto) = delete;

        // Content-Disposition: attachment with the file's name (RFC 2231
        // when it is not ASCII)
        SGCL_API part& set_filename(string_view name);

        // Content-ID: <id> and Content-Disposition: inline, for a part an
        // HTML shows by "cid:id"
        SGCL_API part& set_content_id(string_view id);

        // The same part: the same object
        friend bool operator==(const part& a, const part& b) noexcept {
            return a._p == b._p;
        }

    private:
        friend class email;
        friend struct detail::MailAccess;

        explicit part(tracked_ptr<detail::MailPart> p) noexcept
        : _p(std::move(p)) {
        }

        SGCL_API static tracked_ptr<detail::MailPart> _make(string_view content_type, std::string_view content, bool text);

        tracked_ptr<detail::MailPart> _p;
    };
}

namespace sgcl::inline v1::encoding::detail {
    struct MailAccess {
        SGCL_INLINE_HOT static const tracked_ptr<MailPart>& root(const email& m) noexcept {
            return m._root;
        }

        SGCL_INLINE_HOT static email make(tracked_ptr<MailPart> root) noexcept {
            return email(std::move(root));
        }

        SGCL_INLINE_HOT static const tracked_ptr<MailPart>& node(const email::part& p) noexcept {
            return p._p;
        }

        SGCL_INLINE_HOT static email::part part(tracked_ptr<MailPart> p) noexcept {
            return email::part(std::move(p));
        }
    };

    // ---- writing

    enum class MailCte : uint8_t { seven, eight, qp, base64 };

    struct MailWriter {
        std::string& out;
        const email::write_options& o;

        SGCL_API void field(const MailField& f);

        // The transfer encoding of a leaf: the one it came in when that
        // is quoted-printable or base64, else the lightest its content and
        // the transport allow
        SGCL_API MailCte choose(const MailPart& p, const MailType& t);

        // Text with its line breaks CRLF, as 7bit and 8bit must have them
        SGCL_API void lines(std::string_view s);

        // Base64 in lines of 76, each ended by CRLF
        SGCL_API void base64_lines(std::string_view s);

        // The head of an entity, without the fields the writer sets
        // itself; whether a Content-Transfer-Encoding field was seen (its
        // place is where the writer's goes)
        SGCL_API void head(const MailPart& p, bool top, bool skip_type, const char* cte);

        // A multipart's boundary: the program's or drawn, its Content-Type
        // made again (rebuild) or as it came; wrong, found in its content
        struct Boundary {
            std::string text;
            bool rebuild = false;
            bool wrong = false;
        };

        // Where a multipart's body lies in out, from its first delimiter to
        // the end of its closing one
        struct Region {
            size_t bound;
            size_t body;
            size_t end;
            size_t parts;
        };

        // The message whose root is root (DESIGN 1211: by an explicit stack,
        // any nesting)
        SGCL_API void write(const MailPart& root);

        SGCL_API void tree(const MailPart& root, std::vector<Boundary>& bounds, std::vector<Region>& regions);

        // The multiparts whose boundaries start a line of their bodies that
        // is none of their delimiters, marked wrong: their count
        SGCL_API size_t collisions(std::vector<Boundary>& bounds, const std::vector<Region>& regions, size_t from) const;

        SGCL_API void leaf(const MailPart& p, const MailType& t, bool top);

        SGCL_API void multipart_head(const MailPart& p, const MailType& t, bool top, Boundary& b);
    };

    // ---- parsing

    struct MailParser {
        const email::limits& l;
        std::string_view input;    // the whole text parsed
        size_t parts = 0;
        optional<error> failed;
        vector<byte> held_copy;    // the copy of the outermost message/rfc822 being read
        size_t held_at = 0;        // its place in the input

        // A message/rfc822's text: a copy of it when it is the outermost
        // on its path, else a view of the copy of the message it is in (read
        // outer first: every message nested in another shares one copy, and
        // the copies together are at most the input; a copy of the whole
        // input kept a mail of 50 MB alive for one small forwarded message)
        SGCL_API slice<const byte> held(std::string_view piece);

        // An entity to read: its part, made and linked into the part it is
        // in before it is read (so that the root keeps every part), and its
        // text, input.substr(begin, size), whose offset errors name
        struct Entity {
            MailPart* p;
            size_t begin;
            size_t size;
            uint64_t offset;
            size_t depth;
        };

        // A multipart whose parts are being read: where its next delimiter
        // is looked for, and whether the last one closed it
        struct Open {
            MailPart* p;
            size_t begin;          // its content, input.substr(begin, size)
            size_t size;
            uint64_t offset;
            std::string needle;   // "--" and the boundary
            size_t line_end;
            size_t depth;
            bool close;
            bool digest;
        };

        // A line of the input that starts with "--", filed once: its key is
        // its text after the "--", to its line feed, without the spaces,
        // tabs and CRs at its end. A delimiter of boundary b (b, then "--"
        // for the close, then white space and a CR LF, a LF, a CR ending
        // the part's text or the text's end) has the key of b without the
        // spaces, tabs and CRs at its end, or, as a close, b and "--"; a
        // boundary holding a LF only the text before it, the line's whole
        // text (size)
        struct DelimiterLine {
            uint64_t at;          // the line's start; the key input.substr(at + 2, key)
            uint32_t key;
            uint32_t size;        // the text to the line feed (UINT32_MAX for one longer)
        };

        // The delimiter lines by key, then place: a multipart's next
        // delimiter is looked up, never searched for across its part, which
        // holds every multipart nested in it (depth times the text). Made at
        // the first part, one key a line
        std::vector<DelimiterLine> lines;
        bool lines_made = false;

        // The lines' keys, sorted
        SGCL_API void index_lines();

        // The first delimiter of o's boundary b in [from, o's end) of its
        // content s (a line start after the content's first byte): its
        // place in s, the end of its line and whether it closes; npos when
        // there is none
        SGCL_API size_t next_delimiter(const Open& o, std::string_view s, std::string_view b, size_t from, size_t& end, bool& close);

        // The whole input's tree: its entities read one after another, a
        // message inside one read next, a multipart's parts from the stack
        // of the multiparts open, not a call a level (they nest as deep as
        // limits::max_depth lets the text)
        SGCL_API tracked_ptr<MailPart> tree();

        // One entity's head and content: true when a message inside it is
        // to be read next (at set to it), false when it is done (a leaf, a
        // multipart pushed onto open, or a failure)
        SGCL_API bool entity(Entity& at, std::vector<Open>& open);

        // The next part of the innermost multipart open (at set to it, true),
        // the multiparts closed popped; false when none is left or a limit
        // is reached (failed)
        SGCL_API bool next_part(std::vector<Open>& open, Entity& at);

        // A delimiter line at s[at]: "--boundary" then "--" for the close,
        // then white space to the line's end; the end of the line, or npos
        SGCL_API static size_t delimiter_end(std::string_view s, size_t at, std::string_view b, bool& close) noexcept;
    };

    SGCL_API expected<email, error> mail_parse(std::string_view data, const email::limits& l);

    inline async::task<expected<void, error>> mail_save_task(string path, email m, email::write_options o) noexcept {
        co_return co_await async::spawn_blocking([path, m, o] { return m.save(path, o); });
    }
}

namespace sgcl::inline v1::encoding {

    inline email& email::add_to(const address& a) {
        return _add_address("To", a);
    }

    inline email& email::add_to(string_view list) {
        return _add_addresses("To", list);
    }

    inline email& email::add_cc(const address& a) {
        return _add_address("Cc", a);
    }

    inline email& email::add_cc(string_view list) {
        return _add_addresses("Cc", list);
    }

    inline email& email::add_bcc(const address& a) {
        return _add_address("Bcc", a);
    }

    inline email& email::add_bcc(string_view list) {
        return _add_addresses("Bcc", list);
    }

    inline email& email::add_reply_to(const address& a) {
        return _add_address("Reply-To", a);
    }

    inline email& email::add_reply_to(string_view list) {
        return _add_addresses("Reply-To", list);
    }

    inline email::part email::body() const {
        return part(_root);
    }

    inline async::task<expected<email, email::error>> email::async_load(string path, limits l) noexcept {
        co_return co_await async::spawn_blocking([path, l] { return email::load(path, l); });
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::email) == 8);
    static_assert(alignof(sgcl::encoding::email) == 8);
    static_assert(sizeof(sgcl::encoding::email::address) == 16);
    static_assert(alignof(sgcl::encoding::email::address) == 8);
    static_assert(sizeof(sgcl::encoding::email::part) == 8);
    static_assert(alignof(sgcl::encoding::email::part) == 8);
}
#endif
// ABI layout end
