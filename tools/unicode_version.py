# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The version of Unicode the tree's tables are of: one place for every tool.

The tools that write the tables of Unicode and of CLDR (unicode_tables.py,
cldr_tables.py, cldr_transforms.py, tz_tables.py, dictionary_tables.py,
translit_vectors.py) read their files from .ucd/<VERSION>/, and those that
take data from Python's unicodedata module as well (unicode_tables.py,
cldr_tables.py, translit_vectors.py) call require() first. require() refuses an
interpreter whose unicodedata is of another version and names the two
versions: such a run would write the tables of another Unicode, or read
.ucd/ files that do not match what unicodedata answers. tools/generators_check.py
reads VERSION from this file's text and runs those entries with an interpreter
whose unicodedata is of this version.

Moving the tree to another version of Unicode is one change here, the UCD and
CLDR files of that version in .ucd/<VERSION>/ (tools/unicode_tables.py lists
their addresses), every table written again by an interpreter of that version,
and the tests' expectations that change with it.
"""

import os
import sys
import unicodedata

VERSION = "16.0.0"
UCD = os.path.join(".ucd", VERSION)


def mismatch(tool, have, interpreter):
    """The refusal's text when the interpreter's unicodedata is of version have, or None."""
    if have == VERSION:
        return None
    return ("%s: the tree's tables are of Unicode %s and this interpreter's unicodedata is of Unicode %s "
            "(%s): run it with a Python whose unicodedata.unidata_version is %s "
            "(tools/unicode_version.py names the version; tools/generators_check.py finds such a Python on the PATH)"
            % (tool, VERSION, have, interpreter, VERSION))


def require(tool):
    """Exits with the refusal unless this interpreter's unicodedata is of VERSION."""
    why = mismatch(tool, unicodedata.unidata_version,
                   "%s, Python %s" % (sys.executable, sys.version.split()[0]))
    if why:
        sys.exit(why)
