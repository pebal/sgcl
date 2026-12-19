# The encoding module's tables for tools/move_bodies.py (DESIGN 570/571)
# Moved although code that stays in a header calls them: every function the
# fixpoint keeps whose callers are all in its own header (they move to the
# same source and inline there) or inline in the public headers (one call
# per operation of the API: a parse, a write, a lookup of a document).
# Kept (called per token or per node from another header's code, which the
# library compiles in another source): the scanners and writers of
# detail/ (json_number, json_out, json_relaxed, json_text, xml_names,
# xml_fields, yaml_scanner, mail_text, asn1_core, utf8_check, text_buffer,
# graph), and what stays inline above them. Worked out by a call-graph pass
# over the module's headers (names, the include closure; a detail
# function called from moved code of any other header stays), cm-c
# 2026-10-12. Also moved: the function-local statics of short functions (the
# error category, the thread's scratch of a parse, the writers' pools): one
# per process, in the library.
FORCE_MOVE = {
    "sgcl/encoding/detail/json_out.h": ("_pool", "fail", "_grow"),
    "sgcl/encoding/error.h": ("encoding_category", "quoted_byte"),
    "sgcl/encoding/ascii85.h": ("_emit", "encode_final", "feed", "finish"),
    "sgcl/encoding/asn1.h": ("as_big_integer", "as_bits", "as_bool", "as_bytes", "as_int", "as_oid", "as_string", "as_time", "asn1_arc_text", "asn1_bmp", "asn1_check_content", "asn1_header_needs", "asn1_hex", "asn1_line", "asn1_quoted", "asn1_stream_step", "asn1_type_name", "asn1_ucs4", "integer", "oid_of", "parse", "run", "size", "to_string", "write", "operator==", "format_value", "starts_with", "_check_number", "boolean", "octet_string", "operator<=>"),
    "sgcl/encoding/binary.h": ("_block_read", "_co_read", "_put", "_step", "read", "write"),
    "sgcl/encoding/cbor.h": ("_argument", "_close", "_equals", "_find", "array_of", "as_big_integer", "as_bool", "as_bytes", "as_double", "as_int", "as_string", "as_time", "as_uint", "cbor", "cbor_from_half", "cbor_half", "cbor_number", "cbor_text", "content", "erase", "floating", "hash_of", "integer", "map_from", "map_of", "members", "of_string", "parse", "push_back", "run", "set", "simple", "tagged", "to_bytes", "to_json", "to_string", "write", "undefined", "extension_of", "put", "operator\\[\\]"),
    "sgcl/encoding/content_line.h": ("as_bool", "as_int", "cl_fold", "param", "parse", "to_string", "with_group", "cl_at", "content_line"),
    "sgcl/encoding/csv.h": ("code_points", "parse", "rows", "async_read_header", "_fail", "next", "async_next", "write", "_take_header", "_result", "_counted", "flush", "_needs_quotes", "_received", "async_flush", "_room", "_field", "_at_end", "_step"),
    "sgcl/encoding/detail/cbor_graph.h": ("_array", "_bytes", "_head", "_map", "_record", "_record_of", "_shared", "_skip", "_value", "_variant", "read", "write", "_record_in_place"),
    "sgcl/encoding/detail/constraints.h": ("constraint_pattern", "constraint_number"),
    "sgcl/encoding/detail/graph.h": ("walk",),
    "sgcl/encoding/detail/item_stream.h": ("_data", "_head", "_length"),
    "sgcl/encoding/detail/json_relaxed.h": ("_escape_point", "_identifier_key", "_identifier_point", "_json5_space", "_jsonc", "_point", "_string5", "_sync", "to_text", "_fail", "json_relax", "json_relaxed_error"),
    "sgcl/encoding/detail/mail_text.h": ("atom", "literal", "mail_addr_spec", "mail_address_list_in", "mail_angle_addr", "mail_encode_words", "mail_mailbox", "mail_phrase", "mail_q_decode", "mail_word_at", "mail_word_needs_encoding", "mail_write_addr", "mail_write_phrase", "quoted", "skip_cfws"),
    "sgcl/encoding/detail/position.h": ("position_of",),
    "sgcl/encoding/detail/protobuf_json.h": ("_integer", "pb_json_name", "_message_in_place"),
    "sgcl/encoding/detail/xml_c14n.h": ("_escape_attribute", "_escape_text", "_in_scope", "_leaf", "_pop_to", "_start", "c14n_remove_dots", "c14n_remove_dots_onto", "c14n_split", "join", "str", "write_instruction"),
    "sgcl/encoding/detail/xml_fields.h": ("_element_of", "_expanded", "xml_scalar", "_element_in_place", "_from_in_place", "xml_map_error"),
    "sgcl/encoding/detail/yaml_scanner.h": ("_fetch", "_fetch_anchor", "_fetch_block_entry", "_fetch_block_scalar", "_fetch_directive", "_fetch_flow_end", "_fetch_flow_start", "_fetch_key", "_fetch_plain", "_fetch_quoted", "_fetch_tag", "_fetch_value", "_hex_escape", "_more", "_push", "_remove_simple_key", "_roll_indent", "_save_simple_key", "_scan_to_next_token", "_skip_break", "_stale_simple_keys", "_unroll_indent", "_uri"),
    "sgcl/encoding/dotenv.h": ("_document", "_expand", "_find", "_lookup", "_of", "_put", "_rest_of_line", "_room", "_value", "dotenv_valid_key", "erase", "members", "parse", "run", "set", "to_string", "get", "get_int", "get_double", "get_bool", "_fail", "_blanks", "DotenvParser"),
    "sgcl/encoding/email.h": ("base64_lines", "choose", "content", "delimiter_end", "delimiters", "entity", "field", "head", "held", "lines", "mail_address_field", "mail_bytes", "mail_disposition", "mail_field_structured", "mail_filename", "mail_find", "mail_find_body", "mail_parse", "mail_text_of", "mail_type", "mail_verbatim_field", "multipart", "param", "parse", "split", "text", "to_string", "email", "remove_header", "set_subject", "set_date", "set_text", "set_html", "local_part", "domain", "mail_link", "mail_check_name", "mail_raw", "add_header", "_from_changed", "set_header", "set_filename", "message", "header", "address", "parts", "add", "headers", "header_all", "content_id", "parse_list", "set_content_id", "_make"),
    "sgcl/encoding/graph.h": ("_begin", "_fail", "_frame", "_gather", "_gathered", "_mix", "_push", "_step", "_unwrap", "_walk", "_wrap", "_write", "erase", "graph_quote", "hash", "text", "_change"),
    "sgcl/encoding/hex.h": ("_fill", "async_close", "async_write", "close", "dump", "dump_line", "write"),
    "sgcl/encoding/icalendar.h": ("at", "build", "erase", "find", "make", "parse", "set", "to_string", "offset_at", "text", "add", "icalendar"),
    "sgcl/encoding/ini.h": ("_document", "_find", "_members", "_of", "_section", "erase", "parse", "run", "set", "to_string", "get", "get_int", "get_double", "get_bool", "_fail", "IniParser"),
    "sgcl/encoding/json.h": ("_child", "_equals", "_fields", "_fields_of", "_fixed", "_frame", "_key", "_map", "_notes", "_number", "_place", "_rebuild", "_received", "_record", "_record_of", "_room", "_sequence", "_serve", "_shared_key", "_translate", "_value", "_variant", "array_of", "as_double", "as_int", "as_uint", "async_read", "at", "at_path", "distinct", "erase", "fail", "fail_range", "fail_string", "found_kind", "hash", "insert", "key", "normal_decimal", "number_token", "object_of", "parse", "pointer_index", "pointer_tokens", "read", "set", "set_path", "skip_value", "string_token", "text", "to_string", "type", "value", "write_json", "write_scalar", "json_scratch_slot", "JsonPatchDoc", "build", "_step", "_expected", "_close", "_resume", "_fail_string", "_fail", "_whole_error", "_set_error", "_result", "_to_value", "_extent", "_parse_extent", "next", "async_next", "more", "async_more", "skip", "async_skip", "_more_step", "_relax", "flush", "async_flush", "_stop", "_fields_in_place", "_mismatch", "_unknown_field", "_record_in_place"),
    "sgcl/encoding/json_path.h": ("_atom", "_branches", "_class", "_class_char", "_comparable", "_comparison", "_emit", "_escape", "_function", "_function_begin", "_function_done", "_group", "_group_begin", "_group_done", "_hex4", "_int", "_land", "_literal", "_literal_char", "_number", "_operand", "_pop", "_quantifier", "_query", "_query_done", "_reserve", "_run", "_selector", "_shorthand", "_string", "_test", "_utf8", "iregexp_compile", "parse", "singular", "translate", "_fail", "_space", "set_at", "_name", "jp_path_index", "_call_code", "_select_plain", "_current", "_push_value", "json_path", "_too_many"),
    "sgcl/encoding/json_schema.h": ("_additional_properties", "_all_of", "_any_of", "_arrays", "_close_ref", "_contains", "_cycle", "_dependent_schemas", "_drop", "_dynamic_ref", "_enter_scope", "_follow", "_followed", "_if", "_items", "_leave", "_leave_scope", "_merge", "_not", "_objects", "_one_of", "_open_ref", "_own", "_pattern_properties", "_place", "_prefix_items", "_properties", "_property_names", "_ref", "_report", "_start", "_step", "_sub_ref", "_text", "_unevaluated", "_unevaluated_items", "_unevaluated_properties", "_walk", "merge", "parse", "pointer_token", "run", "schema_lookup", "uri_join", "uri_remove_dots", "uri_resolve", "uri_split", "uri_unpercent", "_node", "_matched", "_evaluated", "uri_without_fragment", "_fail", "make", "_keep", "operator\\(\\)", "_empty"),
    "sgcl/encoding/mime.h": ("data_url_read", "essence", "mime_extended", "mime_iequal", "mime_is_token", "mime_lowered", "mime_named_twice", "mime_percent_decode", "mime_read", "mime_read_pieces", "mime_write_param", "param", "parse", "to_string", "url_trim", "fail", "type_by_extension"),
    "sgcl/encoding/msgpack.h": ("_extension", "_string", "_take", "encode", "integer", "msgpack_timestamp", "parse", "run", "write", "put", "timestamp"),
    "sgcl/encoding/pem.h": ("_boundary", "_check", "_find_line", "_headers_end_empty", "_parse", "pem_label", "pem_trim", "to_string"),
    "sgcl/encoding/plist.h": ("_be", "_between", "_chars", "_child", "_content", "_doctype", "_end_tag", "_fail", "_flatten", "_has_key", "_identity", "_int", "_integer", "_length", "_marker", "_misc", "_object", "_raw", "_real", "_reference", "_skip_past", "_start_tag", "_string", "_utf8", "_write", "as_double", "as_uint", "contains", "data", "document", "elements", "erase", "members", "parse", "plist_date_micros", "plist_date_of", "plist_days_from_civil", "plist_scalar_equal", "read", "value", "write", "adopt", "plist_month_days", "to_binary"),
    "sgcl/encoding/protobuf.h": ("_bytes", "_fail", "_one", "_read_varint", "_scalar", "_skip_group", "_value", "_wire_is", "pb_number_of", "pb_wire_of", "_message_in_place", "_sorted_fields_in_place"),
    "sgcl/encoding/quoted_printable.h": ("_bad_escape", "_give", "_received", "async_read", "feed", "finish", "qp_decode", "qp_encode", "read", "QpReader"),
    "sgcl/encoding/recurrence.h": ("parse", "rec_int", "rec_moment", "rec_weekday_of", "to_string", "rec_week1", "rec_budget", "_period_floor"),
    "sgcl/encoding/settings.h": ("_value", "settings_iequal", "settings_error"),
    "sgcl/encoding/toml.h": ("_add", "_array", "_comment", "_depth", "_digits", "_document", "_equals", "_fail", "_find", "_freeze", "_header", "_inline_table", "_key", "_key_value", "_line_end", "_new", "_scalar_kind", "_skip_blank_lines", "_string", "_value", "as_bool", "as_double", "as_int", "as_string", "as_time", "bare", "collection", "elements", "erase", "hash", "inline_value", "key", "members", "name", "only_tables", "parse", "path", "push_back", "quoted", "run", "set", "table", "table_array", "text", "to_json", "to_string", "toml_float", "toml_integer", "toml_key", "toml_moment", "toml_date_text", "toml", "operator\\[\\]", "toml_wall_seconds", "TomlParser", "_spaces", "~Key"),
    "sgcl/encoding/uuid.h": ("parse", "uuid", "to_string", "format_value"),
    "sgcl/encoding/vcard.h": ("erase", "make", "parse", "set", "to_string", "text", "version", "add", "vcard"),
    "sgcl/encoding/xml.h": ("_break", "_character", "_clean", "_equal", "_escape", "cdata", "comment", "erase", "instruction", "start", "xml_attribute_namespace", "xml_bind", "xml_element_copy", "_pool", "_stop_too_long", "_fail", "pop_back", "async_next", "async_peek", "last_error", "_async_fill", "push_back", "attribute", "read", "skip", "async_read", "async_skip", "flush", "_ignorable", "to_string", "async_flush", "next", "end", "_front", "_async_front", "_skip_turn", "text", "_read_turn", "node"),
    "sgcl/encoding/xpath.h": ("_after", "_argument", "_begin", "_binary", "_emit", "_expect", "_expression", "_finish", "_function", "_lex", "_ncname", "_new_step", "_operand", "_operator_position", "_path", "_pop", "_reduce", "_skip_space", "_step", "_step_starts", "_string_value", "_uri", "string_value", "type", "xp_number_text", "xp_string_number", "_settle", "_sort_unique", "string_of", "number_of", "boolean_of", "_fail", "_next", "set_at", "XPathRun", "_first_indexed", "_too_many", "_lexed", "_name", "parse", "to_string"),
    "sgcl/encoding/yaml.h": ("_equals", "_fail", "_find", "_hash", "_payload", "_shorthand", "_tag", "_uri_char", "as_bool", "as_double", "as_int", "as_string", "as_uint", "document", "elements", "erase", "flow", "members", "parse", "push_back", "scalar", "set", "tag", "text", "to_json", "to_string", "with_tag", "yaml_decimal_text", "yaml_digits", "yaml_double_quoted", "yaml_float", "yaml_integer", "yaml_json_key", "yaml_literal", "yaml_plain_safe", "yaml_resolve", "yaml_unprintable", "yaml_wide_integer", "yaml_wide_text", "operator\\[\\]", "_failure", "_ends_node"),
    "sgcl/encoding/detail/files.h": ("file_error",),
    "sgcl/encoding/detail/xml_names.h": ("xml_declaration_wrong",),
}
KEEP = {
    # the JSON scanners, per token from src/encoding/json.cpp (another source
    # than theirs): out of line they cost json tokens/skip/parse 4-12 %
    # (regression-analysis 2026-10-14 row 4; DESIGN 572 addendum)
    "sgcl/core/detail/json_number.h": ("skip_digits", "scan_number", "integer_of"),
    "sgcl/encoding/detail/json_text.h": ("scan_word", "skip_space"),
    # a name lookup per object node of a query or an access (json.path
    # +20 % out of line, row 5); _null() reads a zeroed object in the library
    "sgcl/encoding/json.h": ("_find_index", "_null"),
    # the one-byte tag and short length of a DER/BER header, per element
    # (ldap.filter +3 % out of line); the rest is asn1_header_full
    "sgcl/encoding/detail/asn1_core.h": ("asn1_header",),
}
EXTRA_INCLUDES = {}
# the detail headers their public header includes at its end, which
# compile only after it
PARENT = {
    "sgcl/encoding/detail/cbor_graph.h": "sgcl/encoding/cbor.h",
    "sgcl/encoding/detail/json_schema_of.h": "sgcl/encoding/json_schema.h",
    "sgcl/encoding/detail/protobuf_json.h": "sgcl/encoding/protobuf.h",
    "sgcl/encoding/detail/xml_c14n.h": "sgcl/encoding/xml.h",
    "sgcl/encoding/detail/xml_fields.h": "sgcl/encoding/xml.h",
}
# hidden states (DESIGN 571 point 2): a media type and a data: URL (their
# parts: read once per call), a compiled JSON Schema (validation per
# document; the validator's short readers of it moved with it: _node,
# _matched, _evaluated), a property list (its tree)
HIDDEN = {
    "sgcl/encoding/mime.h": (("MimeData", "_data"), ("DataUrlData", "_data")),
    "sgcl/encoding/json_schema.h": (("JsonSchemaData", "_data"),),
    "sgcl/encoding/plist.h": (("PlistData", "_data"),),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl[, "fields": its fields' offsets too]),
# the types whose layout the programs see (package C's EXC and value types)
LAYOUT_HANDLES = [
    ("sgcl/encoding/ascii85.h", "encoding::ascii85::decoder"),
    ("sgcl/encoding/ascii85.h", "encoding::ascii85::encoder"),
    ("sgcl/encoding/asn1.h", "encoding::asn1"),
    ("sgcl/encoding/asn1.h", "encoding::asn1::iterator"),
    ("sgcl/encoding/asn1.h", "encoding::asn1::oid"),
    ("sgcl/encoding/base32.h", "encoding::base32"),
    ("sgcl/encoding/base32.h", "encoding::base32::decoder"),
    ("sgcl/encoding/base32.h", "encoding::base32::encoder"),
    ("sgcl/encoding/base64.h", "encoding::base64"),
    ("sgcl/encoding/base64.h", "encoding::base64::decoder"),
    ("sgcl/encoding/base64.h", "encoding::base64::encoder"),
    ("sgcl/encoding/cbor.h", "encoding::cbor"),
    ("sgcl/encoding/content_line.h", "encoding::content_line"),
    ("sgcl/encoding/csv.h", "encoding::csv::reader"),
    ("sgcl/encoding/csv.h", "encoding::csv::row"),
    ("sgcl/encoding/csv.h", "encoding::csv::writer"),
    ("sgcl/encoding/dotenv.h", "encoding::dotenv"),
    ("sgcl/encoding/email.h", "encoding::email"),
    ("sgcl/encoding/email.h", "encoding::email::address"),
    ("sgcl/encoding/email.h", "encoding::email::part"),
    ("sgcl/encoding/error.h", "encoding::error"),
    ("sgcl/encoding/graph.h", "encoding::field_change"),
    ("sgcl/encoding/hex.h", "encoding::hex::decoder"),
    ("sgcl/encoding/hex.h", "encoding::hex::dumper"),
    ("sgcl/encoding/hex.h", "encoding::hex::encoder"),
    ("sgcl/encoding/icalendar.h", "encoding::icalendar"),
    ("sgcl/encoding/compound_file.h", "encoding::compound_file"),
    ("sgcl/encoding/compound_file.h", "encoding::compound_file_writer"),
    ("sgcl/encoding/ini.h", "encoding::ini"),
    ("sgcl/encoding/json.h", "encoding::json"),
    ("sgcl/encoding/json.h", "encoding::json::builder"),
    ("sgcl/encoding/json.h", "encoding::json::reader"),
    ("sgcl/encoding/json.h", "encoding::json::token"),
    ("sgcl/encoding/json.h", "encoding::json::writer"),
    ("sgcl/encoding/json_path.h", "encoding::json_path"),
    ("sgcl/encoding/json_schema.h", "encoding::json_schema"),
    ("sgcl/encoding/mime.h", "encoding::mime"),
    ("sgcl/encoding/mime.h", "encoding::data_url"),
    ("sgcl/encoding/pem.h", "encoding::pem"),
    ("sgcl/encoding/plist.h", "encoding::plist"),
    ("sgcl/encoding/quoted_printable.h", "encoding::quoted_printable"),
    ("sgcl/encoding/quoted_printable.h", "encoding::quoted_printable::decoder"),
    ("sgcl/encoding/quoted_printable.h", "encoding::quoted_printable::encoder"),
    ("sgcl/encoding/recurrence.h", "encoding::recurrence"),
    ("sgcl/encoding/toml.h", "encoding::toml"),
    ("sgcl/encoding/uuid.h", "encoding::uuid"),
    ("sgcl/encoding/vcard.h", "encoding::vcard"),
    ("sgcl/encoding/xml.h", "encoding::xml"),
    ("sgcl/encoding/xml.h", "encoding::xml::builder"),
    ("sgcl/encoding/xml.h", "encoding::xml::reader"),
    ("sgcl/encoding/xml.h", "encoding::xml::token"),
    ("sgcl/encoding/xml.h", "encoding::xml::writer"),
    ("sgcl/encoding/xpath.h", "encoding::xpath"),
    ("sgcl/encoding/yaml.h", "encoding::yaml"),
]
# The cores of the token writers and the writings and texts in them, which
# the writers' inline appends read and the library builds (review 870 F7,
# DESIGN 879): their layout crosses the ABI. LAYOUT_STRUCTS, the offsets at
# the header's end: the cores, whose fields are public; LAYOUT_STATES (header,
# the type as the layout dump names it, its name in the header), the asserts
# inside the class: the writings and texts, whose fields are private. The
# json writing and its core are left out: JsonOut keeps the detail of its
# first mistake in a std::string, 24 bytes in libc++ and 32 in libstdc++, so
# their layout is the standard library's (GCC's check, tools/gcc_check.py)
LAYOUT_STRUCTS = [
    ("sgcl/encoding/csv.h", "encoding::detail::CsvWriterCore"),
    ("sgcl/encoding/xml.h", "encoding::detail::XmlWriterCore"),
]
LAYOUT_STATES = [
    ("sgcl/encoding/detail/text_block.h", "sgcl::encoding::detail::TextBlock", "TextBlock"),
    ("sgcl/encoding/detail/text_buffer.h", "sgcl::encoding::detail::CharBuffer", "CharBuffer"),
    ("sgcl/encoding/xml.h", "sgcl::encoding::detail::XmlOut", "XmlOut"),
]
