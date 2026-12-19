//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The encoding module: formats as types named after them, in
// sgcl::encoding (asn1, base64, base32, cbor, hex, ascii85, pem, big_endian,
// little_endian, varint, quoted_printable, json, csv, xml, email, uuid,
// msgpack, yaml, mime, data_url, json_path, xpath, protobuf, plist,
// settings), one
// error type for all of
// them, and one description of a program's types for all of them
// (core/field_list.h).
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/binary.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/dotenv.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/icalendar.h>
#include <sgcl/encoding/ini.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/json_path.h>
#include <sgcl/encoding/json_schema.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/msgpack.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/recurrence.h>
#include <sgcl/encoding/settings.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/encoding/vcard.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/encoding/xpath.h>
#include <sgcl/encoding/yaml.h>
// IWYU pragma: end_exports
