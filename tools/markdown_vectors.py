#!/usr/bin/env python3
# The vectors of tests/txt/markdown.cpp: documents — a hand-written corpus over
# every section of CommonMark 0.31 and GitHub's extensions, and random ones
# built of block and inline pieces — written by md4c (tools/markdown_oracle.c,
# or md4c's own md2html, one run a document) and by the library
# (tools/markdown_driver.cpp). Both HTMLs are compared in one form, form()
# below, which markdown.cpp applies alike; a row's form is fixed by md4c's
# HTML and the row's own text, never by the library's output. A document
# whose two HTMLs agree in it is a vector, holding md4c's HTML; one whose
# HTMLs differ is a difference, holding md4c's HTML and the reasons of
# REASONS below, each judged against the specifications' examples (CommonMark
# 0.31.2, GFM 0.29; the texts are not in the tree). Every difference gets its
# reasons from the detectors below, or, where only the document's structure
# tells them apart, from STRUCTURE, a verdict per document; a difference
# neither explains stops the run. An extended www or URL autolink the library
# reads from the text as written may take markup in (a link, emphasis, an
# escape, a hard break's backslash), which no detector over the two HTMLs
# undoes: such a document of GitHub's dialect is written again by both with
# GitHub's extensions but the extended autolinks (the dialect "n": md2html's
# --ftables --fstrikethrough --ftasklists, the driver's mode n), and where
# that pair agrees in the form, or the detectors explain it, the difference
# is the autolinks' (autolink-extent, with the reasons of the pair). In the
# same way a document where a table's header line follows a paragraph's
# line, which md4c keeps in the paragraph, is written again by both with the
# paragraph ended before the header line (a line of its block quote marks
# alone): where that pair agrees or is explained, the difference is
# table-after-paragraph, with the pair's reasons.
#
# A second reference decides each difference: GitHub's own implementation,
# cmark-gfm (0.29.0.gfm.14, `cmark-gfm --unsafe`, with `-e autolink -e table
# -e strikethrough -e tasklist` for GitHub's dialect; one run a document). A
# difference also holds cmark-gfm's HTML and the reasons of APART for which
# the library writes it otherwise (none: the library writes it byte for
# byte, and markdown.cpp pins the library's HTML to it); every such
# difference is explained, as the md4c's are, by the detectors of APART, by
# the same pair written without the extended autolinks (the autolinks'
# reasons the two HTMLs show), or by a verdict per document in APART_ROWS,
# judged on the document reduced to what still parts them; else the run
# stops. A reason of
# REASONS whose verdict a run of cmark-gfm contradicts stops the run too:
# one the library is said to depart under, on a document the library writes
# as cmark-gfm does, or one md4c is said to depart under, on a document whose
# only reason it is and which cmark-gfm writes as md4c does, unless cmark-gfm
# departs there too from a text the library keeps (a reason of APART whose
# verdict is the section's or the specification's: x/a@b.cd1, which md4c
# does not link after the '/' and cmark-gfm does not link for its digit).
#
# And the examples of GFM 0.29's section 6.9, "Autolinks (extension)" (622 to
# 635: www., URL, e-mail and the protocols mailto: and xmpp:), with the
# specification's own HTML, read from its text on disk (GFM_SPEC, by default
# ~/Programming/oracles/specs/gfm/spec-0.29-gfm.html).
#
# Prints a summary on stderr and the header on stdout, which it reads back
# and asserts to hold exactly its rows:
#
#   tools/markdown_vectors.py <markdown_driver> <markdown_oracle | md2html> <cmark-gfm> > tests/txt/markdown_vectors.h
#
# and checks that every row of a header holds what md4c and cmark-gfm write
# today and every example what the specification says (a reference or the
# specification absent: its rows counted as not checked, and said so):
#
#   tools/markdown_vectors.py --check tests/txt/markdown_vectors.h <markdown_oracle | md2html> [<cmark-gfm>]
import hashlib
import html
import os
import random
import re
import subprocess
import sys
import urllib.parse

R = random.Random(int(os.environ.get("SEED", "20261006")))
if sys.argv[1] == "--check":
    # tools/markdown_vectors.py --check tests/txt/markdown_vectors.h <markdown_oracle | md2html> [<cmark-gfm>]
    CHECK, DRIVER, ORACLE = sys.argv[2], None, sys.argv[3]
    GFM = sys.argv[4] if len(sys.argv) > 4 else None
else:
    CHECK, DRIVER, ORACLE = None, sys.argv[1], sys.argv[2]
    GFM = sys.argv[3] if len(sys.argv) > 3 else None
GFM_SPEC = os.environ.get("GFM_SPEC", os.path.expanduser("~/Programming/oracles/specs/gfm/spec-0.29-gfm.html"))
CAP = 60   # seconds a query of a reference may take; past it the run stops, the query named


def present(path):
    return bool(path) and os.path.isfile(path) and os.access(path, os.X_OK)


N = int(os.environ.get("N", "1200"))
SHOW = int(os.environ.get("SHOW", "12"))

CORPUS = [
    # tabs
    "\tfoo\tbaz\t\tbim\n", "  \tfoo\tbaz\t\tbim\n", "    a\ta\n    ὐ\ta\n", "  - foo\n\n\tbar\n", "- foo\n\n\t\tbar\n",
    ">\t\tfoo\n", "-\t\tfoo\n", "    foo\n\tbar\n", " - foo\n   - bar\n\t - baz\n", "#\tFoo\n", "*\t*\t*\t\n",
    # precedence, thematic breaks
    "- `one\n- two`\n", "***\n---\n___\n", "+++\n", "===\n", "--\n**\n__\n", " ***\n  ***\n   ***\n", "    ***\n",
    "Foo\n    ***\n", "_____________________________________\n", " - - -\n", " **  * ** * ** * **\n", "-     -      -      -\n",
    "- - - -    \n", "_ _ _ _ a\n\na------\n\n---a---\n", " *-*\n", "- foo\n***\n- bar\n", "Foo\n***\nbar\n",
    "Foo\n---\nbar\n", "* Foo\n* * *\n* Bar\n", "- Foo\n- * * *\n",
    # ATX headings
    "# foo\n## foo\n### foo\n#### foo\n##### foo\n###### foo\n", "####### foo\n", "#5 bolt\n\n#hashtag\n",
    "\\## foo\n", "# foo *bar* \\*baz\\*\n", "#                  foo                     \n", " ### foo\n  ## foo\n   # foo\n",
    "    # foo\n", "foo\n    # bar\n", "## foo ##\n  ###   bar    ###\n", "# foo ##################################\n##### foo ##\n",
    "### foo ###     \n", "### foo ### b\n", "# foo#\n", "### foo \\###\n## foo #\\##\n# foo \\#\n", "****\n## foo\n****\n",
    "Foo bar\n# baz\nBar foo\n", "## \n#\n### ###\n",
    # setext headings
    "Foo *bar*\n=========\n\nFoo *bar*\n---------\n", "Foo *bar\nbaz*\n====\n", "  Foo *bar\nbaz*\t\n====\n",
    "Foo\n-------------------------\n\nFoo\n=\n", "   Foo\n---\n\n  Foo\n-----\n\n  Foo\n  ===\n", "    Foo\n    ---\n\n    Foo\n---\n",
    "Foo\n   ----      \n", "Foo\n    ---\n", "Foo\n= =\n\nFoo\n--- -\n", "Foo  \n-----\n", "Foo\\\n----\n",
    "`Foo\n----\n`\n\n<a title=\"a lot\n---\nof dashes\"/>\n", "> Foo\n---\n", "> foo\nbar\n===\n", "- Foo\n---\n",
    "Foo\nBar\n---\n", "---\nFoo\n---\nBar\n---\nBaz\n", "\n====\n", "---\n---\n", "- foo\n-----\n", "    foo\n---\n",
    "> foo\n-----\n", "\\> foo\n------\n", "Foo\n\nbar\n---\nbaz\n", "Foo\nbar\n\n---\n\nbaz\n", "Foo\nbar\n* * *\nbaz\n",
    "Foo\nbar\n\\---\nbaz\n",
    # indented code
    "    a simple\n      indented code block\n", "  - foo\n\n    bar\n", "1.  foo\n\n    - bar\n", "    <a/>\n    *hi*\n\n    - one\n",
    "    chunk1\n\n    chunk2\n  \n \n \n    chunk3\n", "    chunk1\n      \n      chunk2\n", "Foo\n    bar\n", "    foo\nbar\n",
    "# Heading\n    foo\nHeading\n------\n    foo\n----\n", "        foo\n    bar\n", "\n    \n    foo\n    \n\n", "    foo  \n",
    # fenced code
    "```\n<\n >\n```\n", "~~~\n<\n >\n~~~\n", "``\nfoo\n``\n", "```\naaa\n~~~\n```\n", "~~~\naaa\n```\n~~~\n",
    "````\naaa\n```\n``````\n", "~~~~\naaa\n~~~\n~~~~\n", "```\n", "`````\n\n```\naaa\n", "> ```\n> aaa\n\nbbb\n",
    "```\n\n  \n```\n", "```\n```\n", " ```\n aaa\naaa\n```\n", "  ```\naaa\n  aaa\naaa\n  ```\n",
    "   ```\n   aaa\n    aaa\n  aaa\n   ```\n", "    ```\n    aaa\n    ```\n", "```\naaa\n  ```\n", "   ```\naaa\n  ```\n",
    "```\naaa\n    ```\n", "``` ```\naaa\n", "~~~~~~\naaa\n~~~ ~~\n", "foo\n```\nbar\n```\nbaz\n", "foo\n---\n~~~\nbar\n~~~\n# baz\n",
    "```ruby\ndef foo(x)\n  return 3\nend\n```\n", "~~~~    ruby startline=3 $%@#$\ndef foo(x)\n~~~~~~~\n", "````;\n````\n",
    "``` aa ```\nfoo\n", "~~~ aa ``` ~~~\nfoo\n~~~\n", "```\n``` aaa\n```\n", "```foo\\+bar&amp;\nx\n```\n",
    # HTML blocks
    "<table><tr><td>\n<pre>\n**Hello**,\n\n_world_.\n</pre>\n</td></tr></table>\n", "<table>\n  <tr>\n    <td>\n           hi\n    </td>\n  </tr>\n</table>\n\nokay.\n",
    " <div>\n  *hello*\n         <foo><a>\n", "</div>\n*foo*\n", "<DIV CLASS=\"foo\">\n\n*Markdown*\n\n</DIV>\n",
    "<div id=\"foo\"\n  class=\"bar\">\n</div>\n", "<div id=\"foo\" class=\"bar\n  baz\">\n</div>\n", "<div>\n*foo*\n\n*bar*\n",
    "<div id=\"foo\"\n*hi*\n", "<div class\nfoo\n", "<div *???-&&&-<---\n*foo*\n", "<div><a href=\"bar\">*foo*</a></div>\n",
    "<table><tr><td>\nfoo\n</td></tr></table>\n", "<div></div>\n``` c\nint x = 33;\n```\n", "<a href=\"foo\">\n*bar*\n</a>\n",
    "<Warning>\n*bar*\n</Warning>\n", "<i class=\"foo\">\n*bar*\n</i>\n", "</ins>\n*bar*\n", "<del>\n*foo*\n</del>\n",
    "<del>\n\n*foo*\n\n</del>\n", "<del>*foo*</del>\n", "<pre language=\"haskell\"><code>\nimport Text.HTML.TagSoup\n\nmain :: IO ()\n</code></pre>\nokay\n",
    "<script type=\"text/javascript\">\n// JavaScript example\n\ndocument.getElementById(\"demo\").innerHTML = \"Hello JavaScript!\";\n</script>\nokay\n",
    "<textarea>\n\n*foo*\n\n_bar_\n\n</textarea>\n", "<style\n  type=\"text/css\">\nh1 {color:red;}\n\np {color:blue;}\n</style>\nokay\n",
    "<style\n  type=\"text/css\">\n\nfoo\n", "> <div>\n> foo\n\nbar\n", "- <div>\n- foo\n", "<style>p{color:red;}</style>\n*foo*\n",
    "<!-- foo -->*bar*\n*baz*\n", "<script>\nfoo\n</script>1. *bar*\n", "<!-- Foo\n\nbar\n   baz -->\nokay\n",
    "<?php\n\n  echo '>';\n\n?>\nokay\n", "<!DOCTYPE html>\n", "<![CDATA[\nfunction matchwo(a,b)\n{\n  if (a < b && a < 0) then {\n    return 1;\n\n  } else {\n\n    return 0;\n  }\n}\n]]>\nokay\n",
    "  <!-- foo -->\n\n    <!-- foo -->\n", "  <div>\n\n    <div>\n", "Foo\n<div>\nbar\n</div>\n", "<div>\nbar\n</div>\n*foo*\n",
    "Foo\n<a href=\"bar\">\nbaz\n", "<div>\n\n*Emphasized* text.\n\n</div>\n", "<div>\n*Emphasized* text.\n</div>\n",
    "<table>\n\n<tr>\n\n<td>\nHi\n</td>\n\n</tr>\n\n</table>\n", "<table>\n\n  <tr>\n\n    <td>\n      Hi\n    </td>\n\n  </tr>\n\n</table>\n",
    "<search>\n*x*\n</search>\n", "<!-->\nfoo\n", "<!--->\nfoo\n",
    # link reference definitions
    "[foo]: /url \"title\"\n\n[foo]\n", "   [foo]: \n      /url  \n           'the title'  \n\n[foo]\n",
    "[Foo*bar\\]]:my_(url) 'title (with parens)'\n\n[Foo*bar\\]]\n", "[Foo bar]:\n<my url>\n'title'\n\n[Foo bar]\n",
    "[foo]: /url '\ntitle\nline1\nline2\n'\n\n[foo]\n", "[foo]: /url 'title\n\nwith blank line'\n\n[foo]\n", "[foo]:\n/url\n\n[foo]\n",
    "[foo]:\n\n[foo]\n", "[foo]: <>\n\n[foo]\n", "[foo]: <bar>(baz)\n\n[foo]\n", "[foo]: /url\\bar\\*baz \"foo\\\"bar\\baz\"\n\n[foo]\n",
    "[foo]\n\n[foo]: url\n", "[foo]\n\n[foo]: first\n[foo]: second\n", "[FOO]: /url\n\n[Foo]\n", "[ΑΓΩ]: /φου\n\n[αγω]\n",
    "[foo]: /url\n", "[\nfoo\n]: /url\nbar\n", "[foo]: /url \"title\" ok\n", "[foo]: /url\n\"title\" ok\n", "    [foo]: /url \"title\"\n\n[foo]\n",
    "```\n[foo]: /url\n```\n\n[foo]\n", "Foo\n[bar]: /baz\n\n[bar]\n", "# [Foo]\n[foo]: /url\n> bar\n", "[foo]: /url\nbar\n===\n[foo]\n",
    "[foo]: /url\n===\n[foo]\n", "[foo]: /foo-url \"foo\"\n[bar]: /bar-url\n  \"bar\"\n[baz]: /baz-url\n\n[foo],\n[bar],\n[baz]\n",
    "[foo]\n\n> [foo]: /url\n", "[ẞ]\n\n[SS]: /url\n",
    # paragraphs, blank lines
    "aaa\n\nbbb\n", "aaa\nbbb\n\nccc\nddd\n", "aaa\n\n\nbbb\n", "  aaa\n bbb\n", "aaa\n             bbb\n                                       ccc\n",
    "   aaa\nbbb\n", "    aaa\nbbb\n", "aaa     \nbbb     \n", "  \n\naaa\n  \n\n# aaa\n\n  \n",
    # block quotes
    "> # Foo\n> bar\n> baz\n", "># Foo\n>bar\n> baz\n", "   > # Foo\n   > bar\n > baz\n", "    > # Foo\n    > bar\n    > baz\n",
    "> # Foo\n> bar\nbaz\n", "> bar\nbaz\n> foo\n", "> foo\n---\n", "> - foo\n- bar\n", ">     foo\n    bar\n", "> ```\nfoo\n```\n",
    "> foo\n    - bar\n", ">\n", ">\n>  \n> \n", ">\n> foo\n>  \n", "> foo\n\n> bar\n", "> foo\n> bar\n", "> foo\n>\n> bar\n",
    "foo\n> bar\n", "> aaa\n***\n> bbb\n", "> bar\nbaz\n", "> bar\n\nbaz\n", "> bar\n>\nbaz\n", "> > > foo\nbar\n",
    ">>> foo\n> bar\n>>baz\n", ">     code\n\n>    not code\n",
    # list items
    "A paragraph\nwith two lines.\n\n    indented code\n\n> A block quote.\n", "1.  A paragraph\n    with two lines.\n\n        indented code\n\n    > A block quote.\n",
    "- one\n\n two\n", "- one\n\n  two\n", " -    one\n\n     two\n", " -    one\n\n      two\n", "   > > 1.  one\n>>\n>>     two\n",
    ">>- one\n>>\n  >  > two\n", "-one\n\n2.two\n", "- foo\n\n\n  bar\n", "1.  foo\n\n    ```\n    bar\n    ```\n\n    baz\n\n    > bam\n",
    "- Foo\n\n      bar\n\n\n      baz\n", "123456789. ok\n", "1234567890. not ok\n", "0. ok\n", "003. ok\n", "-1. not ok\n",
    "- foo\n\n      bar\n", "  10.  foo\n\n           bar\n", "    indented code\n\nparagraph\n\n    more code\n",
    "1.     indented code\n\n   paragraph\n\n       more code\n", "1.      indented code\n\n   paragraph\n\n       more code\n",
    "   foo\n\nbar\n", "-    foo\n\n  bar\n", "-  foo\n\n   bar\n", "-\n  foo\n-\n  ```\n  bar\n  ```\n-\n      baz\n", "-   \n  foo\n",
    "-\n\n  foo\n", "- foo\n-\n- bar\n", "- foo\n-   \n- bar\n", "1. foo\n2.\n3. bar\n", "*\n", "foo\n*\n\nfoo\n1.\n",
    " 1.  A paragraph\n     with two lines.\n", "    1.  A paragraph\n        with two lines.\n", "  1.  A paragraph\nwith two lines.\n",
    "> 1. > Blockquote\ncontinued here.\n", "- foo\n  - bar\n    - baz\n      - boo\n", "- foo\n - bar\n  - baz\n   - boo\n",
    "10) foo\n    - bar\n", "10) foo\n   - bar\n", "- - foo\n", "1. - 2. foo\n", "- # Foo\n- Bar\n  ---\n  baz\n",
    # lists
    "- foo\n- bar\n+ baz\n", "1. foo\n2. bar\n3) baz\n", "Foo\n- bar\n- baz\n", "The number of windows in my house is\n14.  The number of doors is 6.\n",
    "The number of windows in my house is\n1.  The number of doors is 6.\n", "- foo\n\n- bar\n\n\n- baz\n", "- foo\n  - bar\n    - baz\n\n\n      bim\n",
    "- foo\n- bar\n\n<!-- -->\n\n- baz\n- bim\n", "-   foo\n\n    notcode\n\n-   foo\n\n<!-- -->\n\n    code\n",
    "- a\n - b\n  - c\n   - d\n  - e\n - f\n- g\n", "1. a\n\n  2. b\n\n   3. c\n", "- a\n - b\n  - c\n   - d\n    - e\n",
    "1. a\n\n  2. b\n\n    3. c\n", "- a\n- b\n\n- c\n", "* a\n*\n\n* c\n", "- a\n- b\n\n  c\n- d\n", "- a\n- b\n\n  [ref]: /url\n- d\n",
    "- a\n- ```\n  b\n\n\n  ```\n- c\n", "- a\n  - b\n\n    c\n- d\n", "* a\n  > b\n  >\n* c\n", "- a\n  > b\n  ```\n  c\n  ```\n- d\n",
    "- a\n", "- a\n  - b\n", "1. ```\n   foo\n   ```\n\n   bar\n", "* foo\n  * bar\n\n  baz\n", "- a\n  - b\n  - c\n\n- d\n  - e\n  - f\n",
    # inlines: backslash escapes, entities
    "\\!\\\"\\#\\$\\%\\&\\'\\(\\)\\*\\+\\,\\-\\.\\/\\:\\;\\<\\=\\>\\?\\@\\[\\\\\\]\\^\\_\\`\\{\\|\\}\\~\n", "\\\t\\A\\a\\ \\3\\φ\\«\n",
    "\\*not emphasized*\n\\<br/> not a tag\n\\[not a link](/foo)\n\\`not code`\n1\\. not a list\n\\* not a list\n\\# not a heading\n\\[foo]: /url \"not a reference\"\n\\&ouml; not a character entity\n",
    "\\\\*emphasis*\n", "foo\\\nbar\n", "`` \\[\\` ``\n", "    \\[\\]\n", "~~~\n\\[\\]\n~~~\n", "<https://example.com?find=\\*>\n",
    "<a href=\"/bar\\/)\">\n", "[foo](/bar\\* \"ti\\*tle\")\n", "[foo]\n\n[foo]: /bar\\* \"ti\\*tle\"\n", "``` foo\\+bar\nfoo\n```\n",
    "&nbsp; &amp; &copy; &AElig; &Dcaron;\n&frac34; &HilbertSpace; &DifferentialD;\n&ClockwiseContourIntegral; &ngE;\n",
    "&#35; &#1234; &#992; &#0;\n", "&#X22; &#XD06; &#xcab;\n", "&nbsp &x; &#; &#x;\n&#87654321;\n&#abcdef0;\n&ThisIsNotDefined; &hi?;\n",
    "&copy\n", "&MadeUpEntity;\n", "<a href=\"&ouml;&ouml;.html\">\n", "[foo](/f&ouml;&ouml; \"f&ouml;&ouml;\")\n",
    "``` f&ouml;&ouml;\nfoo\n```\n", "`f&ouml;&ouml;`\n", "    f&ouml;f&ouml;\n", "&#42;foo&#42;\n*foo*\n", "&#42; foo\n\n* foo\n",
    "foo&#10;&#10;bar\n", "&#9;foo\n", "[a](url &quot;tit&quot;)\n",
    # code spans
    "`foo`\n", "`` foo ` bar ``\n", "` `` `\n", "`  ``  `\n", "` a`\n", "` b `\n", "` `\n`  `\n", "``\nfoo\nbar  \nbaz\n``\n",
    "``\nfoo \n``\n", "`foo   bar \nbaz`\n", "`foo\\`bar`\n", "``foo`bar``\n", "` foo `` bar `\n", "*foo`*`\n", "[not a `link](/foo`)\n",
    "`<a href=\"`\">`\n", "<a href=\"`\">`\n", "`<https://foo.bar.`baz>`\n", "<https://foo.bar.`baz>`\n", "```foo``\n", "`foo\n", "`foo``bar``\n",
    # emphasis
    "*foo bar*\n", "a * foo bar*\n", "a*\"foo\"*\n", "* a *\n", "*$*alpha.\n\n*£*bravo.\n\n*€*charlie.\n", "foo*bar*\n", "5*6*78\n",
    "_foo bar_\n", "_ foo bar_\n", "a_\"foo\"_\n", "foo_bar_\n", "5_6_78\n", "пристаням_стремятся_\n", "aa_\"bb\"_cc\n", "foo-_(bar)_\n",
    "_foo*\n", "*foo bar *\n", "*foo bar\n*\n", "*(*foo)\n", "*(*foo*)*\n", "*foo*bar\n", "_foo bar _\n", "_(_foo)\n", "_(_foo_)_\n",
    "_foo_bar\n", "_пристаням_стремятся\n", "_foo_bar_baz_\n", "_(bar)_.\n", "**foo bar**\n", "** foo bar**\n", "a**\"foo\"**\n",
    "foo**bar**\n", "__foo bar__\n", "__ foo bar__\n", "__\nfoo bar__\n", "a__\"foo\"__\n", "foo__bar__\n", "5__6__78\n",
    "пристаням__стремятся__\n", "__foo, __bar__, baz__\n", "foo-__(bar)__\n", "**foo bar **\n", "**(**foo)\n", "*(**foo**)*\n",
    "**Gomphocarpus (*Gomphocarpus physocarpus*, syn.\n*Asclepias physocarpa*)**\n", "**foo \"*bar*\" foo**\n", "**foo**bar\n",
    "__foo bar __\n", "__(__foo)\n", "_(__foo__)_\n", "__foo__bar\n", "__пристаням__стремятся\n", "__foo__bar__baz__\n", "__(bar)__.\n",
    "*foo [bar](/url)*\n", "*foo\nbar*\n", "_foo __bar__ baz_\n", "_foo _bar_ baz_\n", "__foo_ bar_\n", "*foo *bar**\n", "*foo **bar** baz*\n",
    "*foo**bar**baz*\n", "*foo**bar*\n", "***foo** bar*\n", "*foo **bar***\n", "*foo**bar***\n", "foo***bar***baz\n",
    "foo******bar*********baz\n", "*foo **bar *baz* bim** bop*\n", "*foo [*bar*](/url)*\n", "** is not an empty emphasis\n",
    "**** is not an empty strong emphasis\n", "**foo [bar](/url)**\n", "**foo\nbar**\n", "__foo _bar_ baz__\n", "__foo __bar__ baz__\n",
    "____foo__ bar__\n", "**foo **bar****\n", "**foo *bar* baz**\n", "**foo*bar*baz**\n", "***foo* bar**\n", "**foo *bar***\n",
    "**foo *bar **baz**\nbim* bop**\n", "**foo [*bar*](/url)**\n", "__ is not an empty emphasis\n", "____ is not an empty strong emphasis\n",
    "foo ***\n", "foo *\\**\n", "foo *_*\n", "foo *****\n", "foo **\\***\n", "foo **_**\n", "**foo*\n", "*foo**\n", "***foo**\n",
    "****foo*\n", "**foo***\n", "*foo****\n", "foo ___\n", "foo _\\__\n", "foo _*_\n", "foo _____\n", "foo __\\___\n", "foo __*__\n",
    "__foo_\n", "_foo__\n", "___foo__\n", "____foo_\n", "__foo___\n", "_foo____\n", "**foo**\n", "*_foo_*\n", "__foo__\n", "_*foo*_\n",
    "****foo****\n", "____foo____\n", "******foo******\n", "***foo***\n", "_____foo_____\n", "*foo _bar* baz_\n", "*foo __bar *baz bim__ bam*\n",
    "**foo **bar baz**\n", "*foo *bar baz*\n", "*[bar*](/url)\n", "_foo [bar_](/url)\n", "*<img src=\"foo\" title=\"*\"/>\n", "**<a href=\"**\">\n",
    "__<a href=\"__\">\n", "*a `*`*\n", "_a `_`_\n", "**a<https://foo.bar/?q=**>\n", "__a<https://foo.bar/?q=__>\n",
    # links
    "[link](/uri \"title\")\n", "[link](/uri)\n", "[](./target.md)\n", "[link]()\n", "[link](<>)\n", "[]()\n", "[link](/my uri)\n",
    "[link](</my uri>)\n", "[link](foo\nbar)\n", "[link](<foo\nbar>)\n", "[a](<b)c>)\n", "[link](<foo\\>)\n", "[a](<b)c\n[a](<b)c>\n[a](<b>c)\n",
    "[link](\\(foo\\))\n", "[link](foo(and(bar)))\n", "[link](foo(and(bar))\n", "[link](foo\\(and\\(bar\\))\n", "[link](<foo(and(bar)>)\n",
    "[link](foo\\)\\:)\n", "[link](#fragment)\n\n[link](https://example.com#fragment)\n\n[link](https://example.com?foo=3#frag)\n",
    "[link](foo\\bar)\n", "[link](foo%20b&auml;)\n", "[link](\"title\")\n", "[link](/url \"title\")\n[link](/url 'title')\n[link](/url (title))\n",
    "[link](/url \"title \\\"&quot;\")\n", "[link](/url\u00a0\"title\")\n", "[link](/url \"title \"and\" title\")\n", "[link](/url 'title \"and\" title')\n",
    "[link](   /uri\n  \"title\"  )\n", "[link] (/uri)\n", "[link [foo [bar]]](/uri)\n", "[link] bar](/uri)\n", "[link [bar](/uri)\n",
    "[link \\[bar](/uri)\n", "[link *foo **bar** `#`*](/uri)\n", "[![moon](moon.jpg)](/uri)\n", "[foo [bar](/uri)](/uri)\n",
    "[foo *[bar [baz](/uri)](/uri)*](/uri)\n", "![[[foo](uri1)](uri2)](uri3)\n", "*[foo*](/uri)\n", "[foo *bar](baz*)\n", "*foo [bar* baz]\n",
    "[foo <bar attr=\"](baz)\">\n", "[foo`](/uri)`\n", "[foo<https://example.com/?search=](uri)>\n", "[foo][bar]\n\n[bar]: /url \"title\"\n",
    "[link [foo [bar]]][ref]\n\n[ref]: /uri\n", "[link \\[bar][ref]\n\n[ref]: /uri\n", "[link *foo **bar** `#`*][ref]\n\n[ref]: /uri\n",
    "[![moon](moon.jpg)][ref]\n\n[ref]: /uri\n", "[foo [bar](/uri)][ref]\n\n[ref]: /uri\n", "[foo *bar [baz][ref]*][ref]\n\n[ref]: /uri\n",
    "*[foo*][ref]\n\n[ref]: /uri\n", "[foo *bar][ref]*\n\n[ref]: /uri\n", "[foo <bar attr=\"][ref]\">\n\n[ref]: /uri\n",
    "[foo`][ref]`\n\n[ref]: /uri\n", "[foo<https://example.com/?search=][ref]>\n\n[ref]: /uri\n", "[foo][BaR]\n\n[bar]: /url \"title\"\n",
    "[ẞ]\n\n[SS]: /url\n", "[Foo\n  bar]: /url\n\n[Baz][Foo bar]\n", "[foo] [bar]\n\n[bar]: /url \"title\"\n", "[foo]\n[bar]\n\n[bar]: /url \"title\"\n",
    "[foo]: /url1\n\n[foo]: /url2\n\n[bar][foo]\n", "[bar][foo\\!]\n\n[foo!]: /url\n", "[foo][ref[]\n\n[ref[]: /uri\n",
    "[foo][ref[bar]]\n\n[ref[bar]]: /uri\n", "[[[foo]]]\n\n[[[foo]]]: /url\n", "[foo][ref\\[]\n\n[ref\\[]: /uri\n", "[bar\\\\]: /uri\n\n[bar\\\\]\n",
    "[]\n\n[]: /uri\n", "[\n ]\n\n[\n ]: /uri\n", "[foo][]\n\n[foo]: /url \"title\"\n", "[*foo* bar][]\n\n[*foo* bar]: /url \"title\"\n",
    "[Foo][]\n\n[foo]: /url \"title\"\n", "[foo] \n[]\n\n[foo]: /url \"title\"\n", "[foo]\n\n[foo]: /url \"title\"\n",
    "[*foo* bar]\n\n[*foo* bar]: /url \"title\"\n", "[[*foo* bar]]\n\n[*foo* bar]: /url \"title\"\n", "[[bar [foo]\n\n[foo]: /url\n",
    "[Foo]\n\n[foo]: /url \"title\"\n", "[foo] bar\n\n[foo]: /url\n", "\\[foo]\n\n[foo]: /url \"title\"\n", "[foo*]: /url\n\n*[foo*]\n",
    "[foo][bar]\n\n[foo]: /url1\n[bar]: /url2\n", "[foo][]\n\n[foo]: /url1\n", "[foo]()\n\n[foo]: /url1\n", "[foo](not a link)\n\n[foo]: /url1\n",
    "[foo][bar][baz]\n\n[baz]: /url\n", "[foo][bar][baz]\n\n[baz]: /url1\n[bar]: /url2\n", "[foo][bar][baz]\n\n[baz]: /url1\n[foo]: /url2\n",
    # images
    "![foo](/url \"title\")\n", "![foo *bar*]\n\n[foo *bar*]: train.jpg \"train & tracks\"\n", "![foo ![bar](/url)](/url2)\n",
    "![foo [bar](/url)](/url2)\n", "![foo *bar*][]\n\n[foo *bar*]: train.jpg \"train & tracks\"\n", "![foo *bar*][foobar]\n\n[FOOBAR]: train.jpg \"train & tracks\"\n",
    "![foo](train.jpg)\n", "My ![foo bar](/path/to/train.jpg  \"title\"   )\n", "![foo](<url>)\n", "![](/url)\n", "![foo][bar]\n\n[bar]: /url\n",
    "![foo][bar]\n\n[BAR]: /url\n", "![foo][]\n\n[foo]: /url \"title\"\n", "![*foo* bar][]\n\n[*foo* bar]: /url \"title\"\n", "![Foo][]\n\n[foo]: /url \"title\"\n",
    "![foo] \n[]\n\n[foo]: /url \"title\"\n", "![foo]\n\n[foo]: /url \"title\"\n", "![*foo* bar]\n\n[*foo* bar]: /url \"title\"\n",
    "![[foo]]\n\n[[foo]]: /url \"title\"\n", "![Foo]\n\n[foo]: /url \"title\"\n", "!\\[foo]\n\n[foo]: /url \"title\"\n", "\\![foo]\n\n[foo]: /url \"title\"\n",
    "![a\nb `c` *d*](/u)\n",
    # autolinks, raw HTML
    "<http://foo.bar.baz>\n", "<https://foo.bar.baz/test?q=hello&id=22&boolean>\n", "<irc://foo.bar:2233/baz>\n", "<MAILTO:FOO@BAR.BAZ>\n",
    "<a+b+c:d>\n", "<made-up-scheme://foo,bar>\n", "<https://../>\n", "<localhost:5001/foo>\n", "<https://foo.bar/baz bim>\n",
    "<https://example.com/\\[\\>\n", "<foo@bar.example.com>\n", "<foo+special@Bar.baz-bar0.com>\n", "<foo\\+@bar.example.com>\n", "<>\n",
    "< https://foo.bar >\n", "<m:abc>\n", "<foo.bar.baz>\n", "https://example.com\n", "foo@bar.example.com\n", "<a><bab><c2c>\n", "<a/><b2/>\n",
    "<a  /><b2\ndata=\"foo\" >\n", "<a foo=\"bar\" bam = 'baz <em>\"</em>'\n_boolean zoop:33=zoop:33 />\n", "Foo <responsive-image src=\"foo.jpg\" />\n",
    "<33> <__>\n", "<a h*#ref=\"hi\">\n", "<a href=\"hi'> <a href=hi'>\n", "< a><\nfoo><bar/ >\n<foo bar=baz\nbim!bop />\n", "<a href='bar'title=title>\n",
    "</a></foo >\n", "</a href=\"foo\">\n", "foo <!-- this is a --\ncomment - with hyphens -->\n", "foo <!--> foo -->\n\nfoo <!---> foo -->\n",
    "foo <?php echo $a; ?>\n", "foo <!ELEMENT br EMPTY>\n", "foo <![CDATA[>&<]]>\n", "foo <a href=\"&ouml;\">\n", "foo <a href=\"\\*\">\n",
    "<a href=\"\\\"\">\n",
    # breaks, text
    "foo  \nbaz\n", "foo\\\nbaz\n", "foo       \nbaz\n", "foo  \n     bar\n", "foo\\\n     bar\n", "*foo  \nbar*\n", "*foo\\\nbar*\n",
    "`code  \nspan`\n", "`code\\\nspan`\n", "<a href=\"foo  \nbar\">\n", "<a href=\"foo\\\nbar\">\n", "foo\\\n", "foo  \n", "### foo\\\n",
    "### foo  \n", "foo\nbaz\n", "foo \n baz\n", "hello $.;'there\n", "Foo χρῆν\n", "Multiple     spaces\n",
    # GFM
    "| foo | bar |\n| --- | --- |\n| baz | bim |\n", "| abc | defghi |\n:-: | -----------:\nbar | baz\n", "| f\\|oo  |\n| ------ |\n| b `\\|` az |\n| b **\\|** im |\n",
    "| abc | def |\n| --- | --- |\n| bar | baz |\n> bar\n", "| abc | def |\n| --- | --- |\n| bar | baz |\nbar\n\nbar\n", "| abc | def |\n| --- |\n| bar |\n",
    "| abc | def |\n| --- | --- |\n| bar |\n| bar | baz | boo |\n", "| abc | def |\n| --- | --- |\n", "- [ ] foo\n- [x] bar\n",
    "- [x] foo\n  - [ ] bar\n  - [x] baz\n- [ ] bim\n", "~~Hi~~ Hello, ~there~ world!\n", "This ~~has a\n\nnew paragraph~~.\n",
    "This will ~~~not~~~ strike.\n", "www.commonmark.org\n", "Visit www.commonmark.org/help for more information.\n",
    "Visit www.commonmark.org.\n\nVisit www.commonmark.org/a.b.\n", "www.google.com/search?q=Markup+(business)\n\nwww.google.com/search?q=Markup+(business)))\n\n(www.google.com/search?q=Markup+(business))\n\n(www.google.com/search?q=Markup+(business)\n",
    "www.google.com/search?q=(business))+ok\n", "www.google.com/search?q=commonmark&hl=en\n\nwww.google.com/search?q=commonmark&hl;\n",
    "www.commonmark.org/he<lp\n", "http://commonmark.org\n\n(Visit https://encrypted.google.com/search?q=Markup+(business))\n",
    "foo@bar.baz\n", "hello@mail+xyz.example isn't valid, but hello+xyz@mail.example is.\n", "a.b-c_d@a.b\n\na.b-c_d@a.b.\n\na.b-c_d@a.b-\n\na.b-c_d@a.b_\n",
    "<strong> <title> <style> <em>\n\n<blockquote>\n  <xmp> is disallowed.  <XMP> is also disallowed.\n</blockquote>\n",
    "|a|\n|-|\n|b|\n- c\n", "a|b\n-|-\nc\n\nd\n", "| a |\n| :-: |\n| `x|y` |\n", "- [ ] \n- [x]\n", "- [ ]a\n", "1. [x] done\n",
    "> - [ ] quoted task\n", "* [X] upper\n",
    # an e-mail domain ending in a digit; an escaped '_' at a domain; a task
    # marker alone or without white space; a table after a paragraph's lines
    "a@b.cd1\n", "x/a@b.cd1\n", ";a@b.cd1\n", "[a@b.cd1\n", "x mailto:a@b.cd1\n", "xmpp:a@b.cd1/r\n",
    "www.x.org\\_a http://x.org\\_a www.x\\_y.org www.x\\_y.z.org\n", "www.x.org\\_\n", "- [ ]\n", "-\n\n- [x] \n",
    "- a\n\n- [x] \n", "foo\na|b\n-|-\n", "foo\nbar\n| a | b |\n| - | :-: |\n| c |\n", "> foo\n> a|b\n> -|-\n",
    "- foo\n  a|b\n  -|-\n", "foo\na|b\n-|-|-\n", "[x]: /u\na|b\n-|-\n[x]\n",
    # a list item's marker on a line that reads as a delimiter row too; a
    # paragraph where a delimiter row met a header of another count; a list
    # item holding a paragraph and a table without body rows
    "foo\na|b\n- |-\n", "a|b\n- | -\n", "- x\n  a|b\n  - | -\n", "foo\na|b\n-| -\n", "foo\na|b\n-\t| -\nc\n",
    "foo\n-|-\nbar|baz\n-|-\n", "foo\n|-|-|\na|b\n:-|-:\nc|d\n", "-|-\nfoo\na|b\n-|-\n", "foo\na|b|c\nd|e\n-|-\n",
    "> foo\n> -|-\n> a|b\n> -|-\n", "- a\n  b|c\n  -|-\n- d\n",
    # a header line of a pipe alone under a paragraph's line, with white
    # space, before a body line and a later table, in a quote and an item
    "a\n|\n|-\n", "a\n |\n|-|\n", "a\n|  \n:-|\nx\n", "foo\n|\n|-\nb|c\n-|-\n", "> a\n> | \n> |:-:|\n",
    "- a\n  |\n  | - |\n",
    # a vertical tab or a form feed after a lone pipe (white space there)
    "a\n|\x0b\n|-\n", "> a\n> |\x0c\n> |-\n",
]


def random_inline():
    pieces = ["foo", "bar", " ", "  ", "*", "**", "_", "__", "~", "~~", "`", "``", "[", "]", "(", ")", "![", "<", ">", "&amp;", "&",
              "\\", "\\*", "<http://a.b>", "<a@b.c>", "www.x.org", "https://a.b/c", "x@y.zz", "<em>", "</em>", "<!-- c -->", "\"",
              "'", "!", "#", "|", "ą", "日本", " (", ") ", "[x]", "[x][]", "[x](/u)", "[y](</a b> \"t\")", "\n", "  \n", "\\\n"]
    return "".join(R.choice(pieces) for _ in range(R.randint(1, 12)))


def random_document():
    prefixes = ["", "", "", "> ", "- ", "* ", "1. ", "2) ", "  ", "    ", "\t", "   - ", "> > ", "- > ", "1. - "]
    starts = ["", "", "", "# ", "## ", "###### ", "```\n", "~~~ py\n", "---", "***", "===", "<div>", "<!-- ", "[x]: /url\n",
              "| a | b |\n| - | :-: |\n", "- [ ] ", "- [x] "]
    lines = []
    for _ in range(R.randint(1, 10)):
        line = R.choice(prefixes) + R.choice(starts) + (random_inline() if R.random() < 0.8 else "")
        lines.append(line)
        if R.random() < 0.25:
            lines.append("")
    return "\n".join(lines) + ("\n" if R.random() < 0.9 else "")


cases = [("c", c) for c in CORPUS] + [("g", c) for c in CORPUS]
for _ in range(N):
    cases.append((R.choice("cg"), random_document()))


def ask(prog, cases):
    def one(args, text):
        try:
            return subprocess.run(args, input=text.encode(), capture_output=True, check=True,
                                  timeout=CAP).stdout.decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            sys.exit("a dropped query: %s past its cap of %d s on %r" % (os.path.basename(args[0]), CAP, text))
    if os.path.basename(prog) == "md2html":
        # md4c's own program, one run a document: md_html with
        # MD_HTML_FLAG_XHTML and the dialect's flags, as markdown_oracle.c
        dialect = {"c": [], "g": ["--github"], "n": ["--ftables", "--fstrikethrough", "--ftasklists"]}
        return [one([prog, "--xhtml"] + dialect[m], t) for m, t in cases]
    if os.path.basename(prog) != "cmark-gfm" and prog != DRIVER and any(m == "n" for m, _ in cases):
        sys.exit("the dialect without the extended autolinks is md2html's alone: name md2html, not %s" % prog)
    if os.path.basename(prog) == "cmark-gfm":
        # GitHub's implementation, one run a document: raw HTML kept, URLs
        # unfiltered, as the driver asks the library
        extensions = {"c": [], "g": ["-e", "autolink", "-e", "table", "-e", "strikethrough", "-e", "tasklist"],
                      "n": ["-e", "table", "-e", "strikethrough", "-e", "tasklist"]}
        return [one([prog, "--unsafe"] + extensions[m], t) for m, t in cases]
    q = "".join("%s %s\n" % (m, t.encode().hex()) for m, t in cases)
    out = subprocess.run([prog], input=q.encode(), capture_output=True, check=True).stdout.decode().split("\n")
    return [bytes.fromhex(x).decode("utf-8", "replace") for x in out[:len(cases)]]


def spec_examples():
    # GFM 0.29's examples 622 to 635 (section 6.9), each its Markdown and its
    # HTML as the specification's text on disk spells them; None when the
    # text is absent
    if not os.path.isfile(GFM_SPEC):
        return None
    t = open(GFM_SPEC, encoding="utf-8").read()

    def text_of(code):
        code = code.replace('<span class="space"> </span>', " ")
        assert not re.search(r"<(?!/?span)", code), code
        return html.unescape(re.sub(r"</?span[^>]*>", "", code)).replace("\u2192", "\t")
    found = {}
    for m in re.finditer(r'<div class="example" id="example-(\d+)">.*?<code class="language-markdown">(.*?)</code></pre>'
                         r'.*?<code class="language-html">(.*?)</code></pre>', t, re.S):
        n = int(m.group(1))
        if 622 <= n <= 635:
            found[n] = (text_of(m.group(2)), text_of(m.group(3)))
    assert sorted(found) == list(range(622, 636)), "section 6.9's examples are not 622 to 635 in %s" % GFM_SPEC
    assert "mailto:" in found[633][0] and "xmpp:" in found[635][0], "examples 633 and 635 are not the protocols'"
    return [(n, found[n][0], found[n][1]) for n in sorted(found)]


# The one form both HTMLs are compared in (markdown.cpp's in_form, the same
# steps). It writes as one what md4c and the library spell apart in markup
# the library generates, and nothing else:
#   - md4c's class on a task list item's <li> is dropped;
#   - a task list item's checkbox, md4c's (its class, disabled="true",
#     checked="true") and the library's (disabled="", checked=""), with the
#     white space after it, becomes the mark "[x]" when checked, "[ ]" else;
#   - a line feed right after <li> is dropped;
#   - a line feed right before the start tag of a block the library writes
#     (ul, ol, pre with its code, blockquote, h1 to h6, hr, p, table) is
#     dropped, unless the row's text spells that tag itself.
# A tag in a pre's or a code span's text is escaped, so no step reaches their
# text; raw HTML passes through as the text spells it, so the step of a tag
# the text spells stands aside, and no text spells <li or <input (asserted
# below). The form is fixed by md4c's HTML and the row's text alone
TASK_MD4C = re.compile(r'<input type="checkbox" class="task-list-item-checkbox" disabled="true"( checked="true")? />[ \t\n]*')
TASK_OURS = re.compile(r'<input type="checkbox"( checked="")? disabled="" />[ \t\n]*')
BLOCKS = [("ul", "<ul>"), ("ol", "<ol>"), ("ol", '<ol start="'), ("pre", "<pre><code"), ("blockquote", "<blockquote>"),
          ("h1", "<h1>"), ("h2", "<h2>"), ("h3", "<h3>"), ("h4", "<h4>"), ("h5", "<h5>"), ("h6", "<h6>"), ("hr", "<hr />"),
          ("p", "<p>"), ("table", "<table>")]


def spelled(text):
    # the block tags the text spells, in any case of its ASCII letters: "<name"
    # then an ASCII space, tab, line feed, carriage return, form feed, vertical
    # tab, '/', '>' or the text's end (bytes, as markdown.cpp reads them)
    t = text.encode().lower()
    return {name for name, _ in BLOCKS if re.search(b"<" + name.encode() + rb"[ \t\n\r\f\v/>]", t) or t.endswith(b"<" + name.encode())}


def form(h, text):
    s = spelled(text)
    h = h.replace('<li class="task-list-item">', "<li>")
    h = TASK_MD4C.sub(lambda m: "[x]" if m.group(1) else "[ ]", h)
    h = TASK_OURS.sub(lambda m: "[x]" if m.group(1) else "[ ]", h)
    h = h.replace("<li>\n", "<li>")
    for name, tag in BLOCKS:
        if name not in s:
            h = h.replace("\n" + tag, tag)
    return h


# The reasons a difference has: md4c departs from the specification, the
# library departs from it (each a txt package of its own), the specification
# reads two ways (the library takes one, md4c the other), or the two write the
# same document apart in white space the form leaves alone.
# Example numbers are CommonMark 0.31.2's ("CM") and GFM 0.29's ("GFM")
REASONS = {
    "code-span-spaces": ("md4c departs", "a code span's line ending becomes a space and the spaces beside it stay (CM 6.1, examples 335, "
                         "337, 640): md4c drops a space before the line ending"),
    "tab-in-code-block": ("md4c departs", "a tab in a fenced code block's line is kept: tabs are not expanded where no block structure "
                          "reads them, and a fence at the margin takes nothing from its lines (CM 2.2, 4.5): md4c writes spaces"),
    "tab-in-html-block": ("md4c departs", "a tab at the start of a raw HTML block's line is kept: the block's lines are written as they "
                          "are (CM 4.6): md4c writes spaces"),
    "blank-line-in-item-code": ("md4c departs", "a line of white space alone in a fenced code block of a list item, narrower than the "
                                "item's indentation, is an empty line: the item's indentation is taken from its lines, what lies "
                                "beyond it kept (CM 5.2, example 112's rule): md4c keeps its spaces"),
    "line-feed-before-html": ("white space", "a tight item's text, then an HTML block: the library ends the text's line before the "
                              "block, md4c does not; one document under CommonMark's own test normalization, apart here because "
                              "the form never touches raw HTML"),
    "angle-autolink": ("md4c departs", "in <<http://a.b> the autolink is <http://a.b>: a scheme starts with a letter (CM 6.5, examples "
                       "594 to 610): md4c takes <http://a.b for the URI"),
    "autolink-after-bracket": ("md4c departs", "an extended www or URL autolink right after '[': one starts only at a line's start, after "
                               "white space or after *, _, ~ and ( (GFM 6.9): md4c links it"),
    "email-after-bracket": ("md4c departs", "an email right after '[': GFM 6.9 lets every extended autolink start only at "
                            "a line's start, after white space or after *, _, ~ and (, and says an email is recognised "
                            "within any text node; GitHub's implementation (cmark-gfm) reads the second, and so does the "
                            "library: md4c leaves the link out"),
    "www-or-email": ("md4c departs", "text that is both a www autolink and an email address (www.x.orgx@y.zz): GFM 6.9 orders "
                     "neither; GitHub's implementation (cmark-gfm) takes the www autolink, as the library does: md4c "
                     "the email"),
    "autolink-before-quote": ("md4c departs", "an extended autolink ends before a trailing ' or \" (GitHub's implementation, "
                              "cmark-gfm, which decides here: GFM 6.9's list of trailing punctuation, ?, !, ., ,, :, *, _ "
                              "and ~, holds neither, so the section's text would keep the quote in the link, a difference "
                              "markdown_to_html's page names): md4c makes no link there"),
    "autolink-extent": ("md4c departs", "where an extended autolink starts and ends (GFM 6.9, examples 622 to 635; GitHub's "
                        "implementation, cmark-gfm, where the section is silent): the library links at every place the "
                        "section allows, reads a www or URL autolink from the text as written and runs it to white space "
                        "or '<' before trimming its tail, so that markup inside it is characters (a document whose "
                        "two HTMLs agree when both write it without the extended autolinks); md4c leaves such links "
                        "out or ends them elsewhere"),
    "autolink-entity-tail": ("md4c departs", "a www autolink ending in an entity-like &name; leaves it as text, its ';' kept (GFM 6.9, "
                             "example 627): md4c drops the ';'"),
    "html-start-indented": ("md4c departs", "a line indented four columns or more after a paragraph's line continues the paragraph, an "
                            "HTML block start in it too: a block starts after at most three (CM 4.6, 4.8; example 113): md4c starts "
                            "an HTML block"),
    "empty-item-interrupts": ("md4c departs", "an item that starts with a blank line does not interrupt a paragraph (CM 5.2, example "
                              "285): md4c starts a list"),
    "fence-ends-with-item": ("md4c departs", "an unclosed fence in a list item ends with the item, and a line at the margin after it "
                             "is a block of its own (CM 4.5, example 128): md4c takes the line into the fence or drops it"),
    "html-block-ends-at-blank": ("md4c departs", "an HTML block of condition 6 ends at a blank line (CM 4.6, example 155), so the item's "
                                 "next line is a paragraph and the list loose: md4c runs the block on"),
    "blank-line-in-item-html": ("md4c departs", "a blank line inside an item's HTML block of conditions 1 to 5 (an "
                                "unclosed comment), which runs on through blank lines to its end condition or the item's "
                                "end (CM 4.6), makes the list loose: GitHub's implementation (cmark-gfm) does so, as the "
                                "library does, where CM 5.3 read with example 318 (blank lines in a code block) would "
                                "keep it tight: md4c keeps it tight"),
    "loose-with-empty-item": ("md4c departs", "items a blank line separates make a loose list, an empty item among them (CM 5.3, "
                              "example 315): md4c keeps it tight"),
    "item-after-heading-blank": ("md4c departs", "a line indented to an item's content after its heading and a blank line stays in "
                                 "the item (CM 5.2, example 256): md4c ends the list"),
    "strikethrough-flanking": ("md4c departs", "a tilde run opens a strikethrough only when left-flanking and closes one only when "
                               "right-flanking: strikethrough is \"an additional emphasis type\" (GFM 6.5) under emphasis's "
                               "delimiter rules (CM 6.2, example 351): md4c strikes the space between two runs"),
    "table-cell-count": ("md4c departs", "a table's header row has as many cells as its delimiter row (GFM 4.10, example 203): md4c "
                         "makes a table"),
    "table-pipe-in-code": ("md4c departs", "a pipe splits a table's cell inside a code span too, unless escaped, and the escape is "
                           "taken out (GFM 4.10, example 200): md4c keeps the span whole or the backslash"),
    "task-after-quote-item": ("md4c departs", "a task list item marker in the item after one that held a block quote (GFM 5.3, "
                              "example 279): md4c writes it as text"),
    "task-marker-paragraph": ("md4c departs", "a task list item whose line holds its marker alone writes no paragraph "
                              "after the marker (GFM 5.3 shows none; cmark-gfm and GitHub's renderer write the item's "
                              "checkbox alone): md4c writes an empty paragraph, <p></p>"),
    "table-after-paragraph": ("GitHub's reading", "a table's header line right after a paragraph's line, followed by "
                              "its delimiter row: GFM 4.10 is silent; cmark-gfm and GitHub's renderer start the table "
                              "at the header line, the lines before it the paragraph, as the library does: md4c keeps "
                              "every line in the paragraph"),
}

# The differences only their structure tells apart: a verdict per document,
# keyed by the first 16 hexadecimal digits of the SHA-256 of its dialect
# ("c" or "g"), a line feed and its text; judged one by one on a document
# reduced to what still differs. A verdict names the structure alone: what
# the structure leaves apart passes the detectors as every difference does,
# each reason added whose detector, left out, leaves more of the two apart
STRUCTURE = {
    "7feb52ac3a1dbd6b": "html-start-indented",
    "e627451dcfa18e8d": "html-start-indented",
    "772cffef00013ab0": "html-start-indented",
    "50a32441e677f828": "html-start-indented",
    "c275765c8a081ec6": "html-start-indented",
    "d00dc821c41b7558": "html-start-indented",
    "9d022075716917d2": "html-start-indented",
    "78ad5cc7c19764e1": "html-start-indented",
    "35f2bf15eee098dc": "html-start-indented",
    "466075a51ff36740": "html-start-indented",
    "794c71f2105cd00e": "html-start-indented",
    "12b7feb4367842d3": "html-start-indented",
    "334a88fc24c80a47": "html-start-indented",
    "79a08b6b86389c8d": "html-start-indented",
    "8219db4dfe016caf": "html-start-indented",
    "889816625d5f38be": "html-start-indented",
    "513ce7c46bd8e531": "html-start-indented",
    "8289cc074d3f90e2": "html-start-indented",
    "82c0ade0f5885ad2": "html-start-indented",
    "22d69fc973157dcf": "empty-item-interrupts",
    "f6bb7d1e21ac61cb": "empty-item-interrupts",
    "a80c10d4c272af07": "empty-item-interrupts",
    "9027b959f7eb8596": "empty-item-interrupts",
    "24afe4800aa16cc5": "empty-item-interrupts",
    "e1d2e127a837d8ab": "strikethrough-flanking",
    "8fd9b7ae45a8c621": "strikethrough-flanking",
    "0424d8e0d8720b9b": "strikethrough-flanking",
    "f4dd9d18c78490b3": "strikethrough-flanking",
    "412c4279e84c78bd": "strikethrough-flanking",
    "f36685b90952029d": "table-cell-count",
    "c405cfa2f6eacedf": "table-cell-count",
    "0479dddfea39e9a9": "table-cell-count",
    "3fdd395357a2c012": "table-cell-count",
    "e246fe4102fb3c6c": "table-cell-count",
    "478a02327c75fc6a": "table-cell-count",
    "2c0ff3f606bd2548": "table-pipe-in-code",
    "d1b3a3e85887f34c": "table-pipe-in-code",
    "2b6a8fe7000ac44d": "fence-ends-with-item",
    "c6475d0129076766": "fence-ends-with-item",
    "b358c7e8e212ab9b": "fence-ends-with-item",
    "60a20caeeabe4cf5": "fence-ends-with-item",
    "0a2e3620664dc844": "html-block-ends-at-blank",
    "1890c283b187ff5d": "html-block-ends-at-blank",
    "9d3c60b68a520eee": "html-block-ends-at-blank",
    "5c29d4261fd3ca0c": "html-block-ends-at-blank",
    "d7127381fcd9674d": "loose-with-empty-item",
    "2ebc7456c46aa74d": "loose-with-empty-item",
    "4defea49c1a1da5c": "task-after-quote-item",
    "dfa9fb38184ae482": "task-after-quote-item",
    "b306fa5badc0ffcb": "task-after-quote-item",
    "dd90cb5ffcdd6d89": "blank-line-in-item-html",
    "578103d17f95cd50": "item-after-heading-blank",
    "807d80a82e2bfdf4": "autolink-entity-tail",
}


def key_of(mode, text):
    return hashlib.sha256((mode + "\n" + text).encode()).hexdigest()[:16]


# The detectors: each writes alike, in both HTMLs, what one reason sets apart;
# a difference has the reasons without whose detector the two stay apart
# when every other one runs
ANCHOR = re.compile(r'<a href="([^"]*)"(?: title="[^"]*")?>(.*?)</a>', re.S)


def link_kind(href, text):
    # an autolink's kind from its href and its text; None for other links
    t = html.unescape(text)
    h = urllib.parse.unquote(html.unescape(href))
    if h.startswith("mailto:") and h[7:] == t:
        return "email"
    if t.startswith("www.") and h == "http://" + t:
        return "www"
    if h == t and t.startswith("<"):
        return "angle"
    if h == t and re.match(r"[A-Za-z][A-Za-z0-9+.-]{1,31}:", t):
        return "url"
    return None


def unwrap(h, pick):
    # the anchors pick chooses, by kind, text, the 4 characters before and the
    # HTML after, written as their text
    def one(m):
        k = link_kind(m.group(1), m.group(2))
        if k and pick(k, html.unescape(m.group(2)), h[max(0, m.start() - 4):m.start()], h[m.end():]):
            return m.group(2)
        return m.group(0)
    return ANCHOR.sub(one, h)


def trimmed(c):
    # an extended autolink's end as GFM 6.9 sets it: trailing ?, !, ., ,, :,
    # *, _ and ~ left out, a ')' left out while the link holds more ')' than
    # '(', and a ';' after '&' and alphanumerics left out with them
    while c:
        if c[-1] in "?!.,:*_~":
            c = c[:-1]
        elif c[-1] == ")" and c.count(")") > c.count("("):
            c = c[:-1]
        elif re.search(r"&[A-Za-z0-9]+;$", c):
            c = re.sub(r"&[A-Za-z0-9]+;$", "", c)
        else:
            return c


def quote_end(k, t, after, text):
    # an extended autolink that ends before a ' or a " GFM 6.9 keeps in it: the
    # characters after the link up to a tag, white space or '<', added to its
    # text and trimmed as 6.9 trims, still run past the link over a quote, and
    # the text spells them so (no entity)
    if k not in ("www", "url"):
        return False
    run = re.split(r"[\s<]", html.unescape(after.split("<", 1)[0]), maxsplit=1)[0]
    extra = trimmed(t + run)[len(t):]
    return ("'" in extra or '"' in extra) and (t + extra) in text


def entity_end(k, t, text):
    # an extended autolink whose last characters an entity reference gave:
    # the text spells the link's start, then '&', alphanumerics and ';' that
    # decode to the rest, which GFM 6.9 leaves out of the link
    if k not in ("www", "url"):
        return False
    for j in (1, 2):
        for m in re.finditer(re.escape(t[:-j]) + r"(&[A-Za-z0-9]+;)", text):
            if html.unescape(m.group(1)) == t[-j:]:
                return True
    return False


def expand_tabs(s):
    out = []
    for line in s.split("\n"):
        col, parts = 0, []
        for ch in line:
            if ch == "\t":
                parts.append(" " * (4 - col % 4))
                col += 4 - col % 4
            else:
                parts.append(ch)
                col += 1
        out.append("".join(parts))
    return "\n".join(out)


def blank_lines(h):
    while True:
        g = re.sub(r"(<pre><code[^>]*>)[ \t]+\n", r"\1\n", re.sub(r"\n[ \t]+\n", "\n\n", h))
        if g == h:
            return h
        h = g


def linked(h, kind):
    return {html.unescape(m.group(2)) for m in ANCHOR.finditer(h) if link_kind(m.group(1), m.group(2)) == kind}


def either(a, b):
    # the texts one HTML links as a www autolink and the other as an email
    return (linked(a, "www") & linked(b, "email")) | (linked(a, "email") & linked(b, "www"))


def www_or_email(a, b, text):
    both = either(a, b)
    pick = lambda k, t, before, after: k in ("www", "email") and t in both
    return unwrap(a, pick), unwrap(b, pick)


def extent(a, b, text):
    # every other extended autolink, and a CommonMark one after a text '<';
    # not one the two reasons of the library's own end claim
    both = either(a, b)
    pick = lambda k, t, before, after: (k != "angle" and before != "&lt;" and not before.endswith("[") and t not in both
                                        and not quote_end(k, t, after, text))
    return unwrap(a, pick), unwrap(b, pick)


def alike(f):
    return lambda a, b, text: (f(a), f(b))


# a delimiter row of a table, without the containers' marks before it
DELIMITER_ROW = re.compile(r"^ {0,3}\|?[ \t]*:?-+:?[ \t]*(?:\|[ \t]*:?-+:?[ \t]*)*\|?[ \t]*$")


def tables_after_paragraphs(text):
    # the library's table right after a paragraph (its header line one of
    # the paragraph's lines), written as md4c writes the lines, in the
    # paragraph: the header, the delimiter row and the body rows as the text
    # spells them, each line without the marks of its containers
    lines = [re.sub(r"^(?:[ \t]*>)*[ \t]*", "", x) for x in text.split("\n")]
    tables = []
    for i in range(2, len(lines)):
        if DELIMITER_ROW.match(lines[i]) and "|" in lines[i] and lines[i - 1] and lines[i - 2]:
            j = i + 1
            while j < len(lines) and lines[j].strip():
                j += 1
            tables.append(lines[i - 1:j])

    def one(m):
        if not tables:
            return m.group(0)
        rows = m.group(2).count("<tr>") - 1
        t = tables.pop(0)
        if len(t) < 2 + rows:
            return m.group(0)
        return m.group(1) + "".join("\n" + html.escape(x.strip(), quote=True).replace("&#x27;", "'")
                                    for x in t[:2 + rows]) + "</p>"
    return lambda h: re.sub(r"(<p>(?:(?!</p>).)*?)</p>\n?(<table>\n<thead>.*?</table>)", one, h, flags=re.S)


def split_paragraphs(text):
    # the text with a line of block quote marks alone before every table
    # header line that follows a paragraph's line, ending the paragraph there
    lines = text.split("\n")
    out = []
    for i, x in enumerate(lines):
        bare = [re.sub(r"^(?:[ \t]*>)*[ \t]*", "", y) for y in lines[max(0, i - 1):i + 2]]
        if i >= 1 and i + 1 < len(lines) and len(bare) == 3 and bare[0] and bare[1] and DELIMITER_ROW.match(bare[2]) and \
                "|" in bare[2]:
            out.append(re.match(r"(?:[ \t]*>)*", x).group(0))
        out.append(x)
    return "\n".join(out)


def own(pick):
    # the anchors pick chooses, by the row's text too, written as their text
    return lambda a, b, text: (unwrap(a, lambda k, t, before, after: pick(k, t, after, text)),
                               unwrap(b, lambda k, t, before, after: pick(k, t, after, text)))


DETECTORS = [
    ("code-span-spaces", alike(lambda h: re.sub(r"(?<!<pre>)<code>([^<]*)</code>", lambda m: "<code>" + re.sub(r" +", " ", m.group(1)) + "</code>", h))),
    ("tab-in-code-block", alike(lambda h: re.sub(r"<pre><code[^>]*>.*?</code></pre>", lambda m: expand_tabs(m.group(0)), h, flags=re.S))),
    ("tab-in-html-block", alike(expand_tabs)),
    ("blank-line-in-item-code", alike(blank_lines)),
    ("line-feed-before-html", alike(lambda h: re.sub(r"\n(?=<!)", "", h))),
    ("angle-autolink", alike(lambda h: unwrap(h, lambda k, t, b, after: k == "angle" or (k == "url" and b == "&lt;")))),
    ("email-after-bracket", alike(lambda h: unwrap(h, lambda k, t, b, after: k == "email" and b.endswith("[")))),
    ("autolink-after-bracket", alike(lambda h: unwrap(h, lambda k, t, b, after: k in ("www", "url") and b.endswith("[")))),
    ("www-or-email", www_or_email),
    ("autolink-before-quote", own(quote_end)),
    ("autolink-extent", extent),
    ("task-marker-paragraph", alike(lambda h: re.sub(r"(<li>\[[ x]\])<p></p>\n?", r"\1", h))),
    ("table-after-paragraph", lambda a, b, text: (a, tables_after_paragraphs(text)(b))),
]
assert {n for n, _ in DETECTORS} | set(STRUCTURE.values()) == set(REASONS), "a reason without a detector or a verdict"


def applied(a, b, names, text):
    for n, f in DETECTORS:
        if n in names:
            a, b = f(a, b, text)
    return a, b


def detected(a, b, names, text):
    a, b = applied(a, b, names, text)
    return a == b


def reasons_of(mode, text, a, b):
    # a and b in the form, apart; the reasons, or None
    names = [n for n, _ in DETECTORS]
    if detected(a, b, names, text):
        if key_of(mode, text) in STRUCTURE:
            sys.exit("a verdict in STRUCTURE for a difference the detectors explain: %r" % text)
        need = [n for n in names if not detected(a, b, [x for x in names if x != n], text)]
        return need or [next(n for n in names if detected(a, b, [n], text))]
    r = STRUCTURE.get(key_of(mode, text))
    return [r] if r else None


def remainders(text, two):
    # the text without one run of up to four of its lines, the shortest runs
    # first, or (two) without two of its lines apart: the documents a
    # structure verdict's own lines are looked for in
    lines = text.split("\n")
    if two:
        cuts = [(i, j) for j in range(len(lines)) for i in range(j - 1)]
    else:
        cuts = [(at, at + size) for size in range(1, min(4, len(lines)) + 1) for at in range(len(lines) - size + 1)]
    for cut in cuts:
        gone = {cut[0], cut[1]} if two else set(range(*cut))
        rest = "\n".join(l for i, l in enumerate(lines) if i not in gone)
        if rest.strip():
            yield rest


def own_departures(text, b):
    # the reasons the library's HTML shows by itself, read from it and the
    # text alone: a link ended before a quote
    if any(quote_end(link_kind(m.group(1), m.group(2)), html.unescape(m.group(2)), b[m.end():], text) for m in ANCHOR.finditer(b)):
        return ["autolink-before-quote"]
    return []


def entity_taken(text, b):
    # an extended autolink of the library's HTML whose last characters an
    # entity reference gave: the library leaves such a reference out (GFM 6.9),
    # and the run stops if it ever takes one in again
    return any(entity_end(link_kind(m.group(1), m.group(2)), html.unescape(m.group(2)), text) for m in ANCHOR.finditer(b))


# The reasons the library writes a difference otherwise than cmark-gfm, each
# judged against the specifications' text (CommonMark 0.31.2, which the
# library follows, and 0.29, which cmark-gfm 0.29.0.gfm.14 follows; GFM 0.29)
# and left to the coordinator where the library parts from GitHub's
# implementation; each with a detector over the two HTMLs, as DETECTORS are
APART = {
    "url-start": ("the section", "a URL autolink after a character that is no line start, white space, *, _, ~ or (: "
                  "GFM 6.9 lets \"all such recognized autolinks\" come only there: cmark-gfm links one after any "
                  "character but a letter (#https://a.b/c), the library makes none"),
    "semicolon-end": ("the section", "an extended autolink ending in a ';' after no '&' and alphanumerics: GFM 6.9 leaves "
                      "out a ';' only where it \"appears to resemble an entity reference\": the library keeps it, and the "
                      "link ends with it, cmark-gfm leaves out every trailing ';' and trims on before it"),
    "www-domain": ("the section", "a www or e-mail autolink whose domain GFM 6.9 refuses (segments between periods, "
                   "none empty, at least one period, for www. no '_' in the last two segments: www.*, www..x, "
                   "www.x.org_, x@.z): cmark-gfm links it, or a part of it, the library none; and a URL one whose "
                   "domain of the section starts with '-' (http://-x.org): the library links it, cmark-gfm none"),
    "pointy-destination": ("the specification", "a link destination in pointy brackets with spaces at its ends: "
                           "CommonMark 6.3 keeps every character between < and > (example 489, [link](</my uri>) "
                           "to /my%20uri): the library percent-encodes the spaces, cmark-gfm drops them"),
    "href-apostrophe": ("spelling", "a ' in a link's destination: cmark-gfm writes it &#x27;, the library %27, the same "
                        "URL; CommonMark asks neither (its examples hold no ' in a destination)"),
    "task-in-quote": ("the specification", "a task list item in a block quote: GFM 5.3 makes \"a list item where "
                      "the first block in it is a paragraph which begins with a task list item marker\" a task, "
                      "wherever the list stands: the library makes it one, cmark-gfm writes the marker as text"),
    "task-nested-start": ("the specification", "a task list item whose marker stands on its parent item's line (- - [ ] "
                          "a, 1. - [x] a): GFM 5.3 speaks of a list item, wherever it lies: the library makes it a task, "
                          "cmark-gfm writes the marker as text (and makes a task of the parent's next item)"),
    "task-checked-later": ("the section", "a task list item marker [ ] on a line that holds [x] later (- [ ] a [x]): "
                           "GFM 5.3, \"if the character between the brackets is a whitespace character, the checkbox "
                           "is unchecked\": the library leaves it unchecked, cmark-gfm checks it"),
    "task-line-end": ("the specification", "a task list item marker that ends its line, the item's text on the next "
                      "(- [ ] then z): GFM 5.3 asks \"at least one whitespace character\" after the marker, and a line "
                      "ending is one, then the content: the library makes a task, cmark-gfm writes the marker as text"),
    "task-marker-alone": ("the specification", "a task list item whose line holds its marker alone, its next block "
                          "after a blank line and indented to the item's content: CommonMark 5.2 keeps the block in an "
                          "item that does not start blank, as the library does; cmark-gfm ends the item at the blank "
                          "line"),
    "lazy-line-spaces": ("the specification", "a paragraph continuation line's leading white space: CommonMark 4.8 "
                         "strips it (\"the paragraph's raw content is formed by concatenating the lines and removing "
                         "initial and final whitespace\"): cmark-gfm keeps it where the line is lazy or follows a link "
                         "reference definition in an item, the library strips it"),
    "email-digit-end": ("the section", "an e-mail autolink, or a mailto: or xmpp: one, whose domain ends in a digit "
                        "(a@b.cd1): GFM 6.9 asks of the domain's characters only that the last be no '-' or '_', and "
                        "md4c links it: the library links it, cmark-gfm makes no link"),
    "reference-definition": ("the specification", "a link reference definition cmark-gfm reads otherwise than CommonMark "
                             "4.7: an unbalanced '(' taken for its destination ([x]:( makes nothing), or a title on its "
                             "own line taken although text follows it on that line (\"no further non-whitespace "
                             "characters may occur on the line\", example 209), or a definition after a task list "
                             "item marker; and a blank line before a definition in an item leaves the list tight "
                             "(example 317 makes it loose): the library writes the text as a paragraph, the list "
                             "loose"),
    "html-lazy-line": ("the specification", "a line that would start an HTML block of condition 7 after a paragraph's "
                       "line in a block quote or a list item: such a block \"cannot interrupt a paragraph\" (CommonMark "
                       "4.6, example 187), so the line is a lazy continuation, as the library writes it: cmark-gfm ends "
                       "the container and starts the HTML block"),
    "table-loose-item": ("the specification", "a list item holding a paragraph and then a table without body rows "
                         "(- a, b|c, -|- indented to the item): CommonMark 5.3 makes a list loose only where a blank "
                         "line stands between its items or between two blocks of an item, and none does: the library "
                         "keeps the list tight, cmark-gfm makes it loose"),
}


def task_marks(h):
    # the library's checkboxes written as cmark-gfm writes a marker it takes
    # for text: the space after it kept, but where nothing follows
    h = re.sub(r'<input type="checkbox" disabled="" />(?: (?=</li>))?', "[ ]", h)
    h = re.sub(r'<input type="checkbox" checked="" disabled="" />(?: (?=</li>))?', "[x]", h)
    # a marker taken for text that a link reference definition of x made a
    # link (cmark-gfm), written as its text
    h = re.sub(r'<li>(<p>)?<a href="[^"]*">([ xX])</a>(?= )', lambda m: "<li>" + (m.group(1) or "") + "[%s]" % m.group(2), h)
    # a hard break right after a marker taken for text as one space
    h = re.sub(r"(<li>(?:<p>)?\[[ xX]\])<br />\n", r"\1 ", h)
    # the white space after a marker taken for text as one space (the
    # library's task item starts its text after the marker's white space)
    h = re.sub(r'(<li>(?:<p>)?\[[ xX]\])[ \n]+(?!</li>|<)', r"\1 ", h)
    return re.sub(r"<li>\[([ xX])\](?= |</li>)", lambda m: "<li>[%s]" % ("x" if m.group(1) in "xX" else " "), h)


def in_quotes(f):
    # f applied to what stands inside a block quote alone
    def g(h):
        out, depth, last = [], 0, 0
        for m in re.finditer(r"</?blockquote>", h):
            out.append(f(h[last:m.start()]) if depth else h[last:m.start()])
            out.append(m.group(0))
            depth += -1 if m.group(0)[1] == "/" else 1
            last = m.end()
        out.append(f(h[last:]) if depth else h[last:])
        return "".join(out)
    return g


def digit_domains(h):
    # the library's e-mail autolinks, and its mailto: and xmpp: ones, whose
    # domain ends in a digit, written as their text (cmark-gfm links none)
    def ours(k, t, before, after):
        if k == "url" and re.match(r"(?:mailto|xmpp):", t):
            k, t = "email", t.split(":", 1)[1].split("/", 1)[0]
        return k == "email" and "@" in t and t[-1].isdigit()
    return unwrap(h, ours)


# what may stand before a URL autolink in the HTML where the text lets one
# start: a block's or an emphasis's opening tag, white space, *, _, ~ or (
URL_OPENS = re.compile(r'(?:^|<(?:p|li|em|strong|del|h[1-6]|th|td)(?: [^>]*)?>|[ \t\n*_~(])$')
URL_AFTER = re.compile(ANCHOR.pattern + r'((?:&[a-z]+;|&#x?[0-9a-f]+;|[^<&])?)', re.S)


def written(raw):
    # characters read from the text as written, as the library reads them
    # outside a link: backslash escapes and entity references, in the HTML's
    # escaping
    t = html.unescape(re.sub(r"\\([!-/:-@\[-`{-~])", r"\1", raw))
    return t.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


def url_start(b, c, text):
    # cmark-gfm's URL autolinks after something else (not a CommonMark
    # autolink of the text's <...>), written as the text they took
    def one(m):
        t = html.unescape(m.group(2))
        opens = URL_OPENS.search(c[max(0, m.start() - 40):m.start()])
        if opens and re.search(r"<(?:em|strong|del)>$", opens.group(0)) and not re.search(r"[*_~]" + re.escape(t), text):
            opens = None   # the text's own tag, raw HTML, no emphasis
        if link_kind(m.group(1), m.group(2)) != "url" or opens or "<" + t + ">" in text:
            return m.group(0)
        return written(t + html.unescape(m.group(3)))

    taken = []

    def one_kept(m):
        r = one(m)
        if r != m.group(0):
            taken.append(html.unescape(m.group(2)))
        return r
    c = URL_AFTER.sub(one_kept, c)

    def inside(m):
        # the library's e-mail autolink in the text of such a URL
        e = html.unescape(m.group(2))
        before = html.unescape(re.sub(r"<[^>]*>", "", b[max(0, m.start() - 200):m.start()]))
        late = link_kind(m.group(1), m.group(2)) == "email" and any(e in t and before.endswith(t[:t.index(e)]) for t in taken)
        return m.group(2) if late else m.group(0)
    return ANCHOR.sub(inside, b), c


def www_domains(b, c, text):
    # cmark-gfm's www and e-mail autolinks whose domain the section refuses
    # (no period after "www." or the '@', an empty segment, a '_' in the last
    # two of a www one), written as their text
    def bad(m):
        t = html.unescape(m.group(2))
        if link_kind(m.group(1), m.group(2)) == "email":
            segs = t.split("@")[-1].split(".")
            return len(segs) < 2 or "" in segs[:-1] or segs[0] == ""
        if not (link_kind(m.group(1), m.group(2)) == "www" or (m.group(1) == "http://" + m.group(2) and t == "www")):
            return False
        d = re.match(r"[A-Za-z0-9_.-]*", t).group(0)
        segs = d.split(".")
        return len(segs) < 3 or "" in segs or "_" in "".join(segs[-2:])

    def dash(k, t, before, after):
        # the library's URL autolink of a domain of the section that starts
        # with '-' and holds a period (cmark-gfm links none after "://-")
        m = re.match(r"(?i)(?:https?|ftp)://(-[A-Za-z0-9_.-]*)", t)
        return k == "url" and bool(m) and "." in m.group(1)
    return unwrap(b, dash), ANCHOR.sub(lambda m: m.group(2) if bad(m) else m.group(0), c)


def line_end_tasks(h):
    # a task list item marker that ends its line, its text on the next,
    # written as the library writes the item (cmark-gfm makes no task)
    h = re.sub(r"<li>(<p>)?\[ \]\n(?!</li>|<(?:ul|ol|blockquote|pre|p|h\d|table|hr|div)\b)", lambda m: "<li>" + (m.group(1) or "") +
               '<input type="checkbox" disabled="" /> ', h)
    h = re.sub(r"<li>(<p>)?\[[xX]\]\n(?!</li>|<(?:ul|ol|blockquote|pre|p|h\d|table|hr|div)\b)", lambda m: "<li>" + (m.group(1) or "") +
               '<input type="checkbox" checked="" disabled="" /> ', h)
    # or a task item of nothing, the next line a paragraph after the list
    # (cmark-gfm takes the lazy line out of the item)
    return re.sub(r'<li>(<input type="checkbox"(?: checked="")? disabled="" />) </li>\n</(ul|ol)>\n<p>(.*?)</p>\n',
                  r"<li>\1 \3</li>\n</\2>\n", h, flags=re.S)


def semicolon_end(b, c, text):
    # the www and URL autolinks of the library ending in ';', and cmark-gfm's
    # followed by a ';' before white space or '<', written as their text
    def ours(k, t, before, after):
        return k in ("www", "url") and t.endswith(";")

    def theirs(k, t, before, after):
        return k in ("www", "url") and ";" in re.split(r"[\s<]", html.unescape(after.split("<", 1)[0]), maxsplit=1)[0]
    return unwrap(b, ours), unwrap(c, theirs)


def nested_tasks(h):
    # a task item that opens a list standing first in its parent item (the
    # item's marker on its parent's line), written as cmark-gfm writes its
    # marker, as text, the white space after it as one space
    h = re.sub(r"(<li>(?:<p>)?\[[ xX]\])[ \t]{2,}", r"\1 ", h)
    h = re.sub(r'(<li>\n<(?:ul|ol)(?: start="\d+")?>\n)(<li>(?:<input type="checkbox"(?: checked="")? disabled="" />'
               r'(?: (?=</li>))?|<a href="[^"]*">[ xX]</a> ))', lambda m: m.group(1) + task_marks(m.group(2)), h)
    return re.sub(r"(<li>\n<(?:ul|ol)(?: start=\"\d+\")?>\n<li>\[[ xX]\]) </li>", r"\1</li>", h)


def later_x(h):
    # a checked task item whose line holds [x] or [X] after its marker (a
    # reference link's text x too), written unchecked
    return re.sub(r'<input type="checkbox" checked="" disabled="" />(?=(?:(?!</li>).)*?(?:\[[xX]\]|>[xX]</a>))',
                  '<input type="checkbox" disabled="" />', h, flags=re.S)


def lazy_spaces(h):
    # the white space at the start of a paragraph's line, outside code blocks
    # (cmark-gfm keeps it on a lazy line and after a hard break there)
    parts = re.split(r"(<pre>.*?</pre>)", h, flags=re.S)
    return "".join(p if p.startswith("<pre>") else re.sub(r"(<br />\n|<li>|<p>|\n)[ \t]+(?=\S)", r"\1", p) for p in parts)


APART_DETECTORS = [
    ("url-start", url_start),
    ("www-domain", www_domains),
    ("email-digit-end", lambda b, c, text: (digit_domains(b), c)),
    ("semicolon-end", semicolon_end),
    ("pointy-destination", lambda b, c, text: tuple(re.sub(r'href="(?:%20)*([^"]*?)(?:%20)*"', r'href="\1"', h)
                                                    for h in (b, c))),
    ("href-apostrophe", lambda b, c, text: tuple(re.sub(r'href="[^"]*"', lambda m: m.group(0).replace("&#x27;", "%27"), h)
                                                 for h in (b, c))),
    ("task-in-quote", lambda b, c, text: (in_quotes(task_marks)(b), in_quotes(task_marks)(c))),
    ("task-line-end", lambda b, c, text: (b, line_end_tasks(c))),
    ("task-nested-start", lambda b, c, text: (nested_tasks(b), nested_tasks(c))),
    ("task-checked-later", lambda b, c, text: (later_x(b), later_x(c))),
    ("lazy-line-spaces", lambda b, c, text: (lazy_spaces(b), lazy_spaces(c))),
]
# The differences from cmark-gfm only their structure tells apart: the reasons
# per document, keyed as STRUCTURE is, each judged on the document reduced
APART_ROWS = {
    "c44ef70ab4c4bdbf": "html-lazy-line",
    "4defea49c1a1da5c": "reference-definition task-checked-later",
    "b94e7782b04f9bd8": "html-lazy-line",
    "af5a122ac8c00d42": "html-lazy-line",
    "4956d6f9d4326377": "reference-definition",
    "639fefbffd09d92e": "task-marker-alone",
    "980b99ae1e22d1da": "task-in-quote task-line-end",
    "756376e5e292f015": "html-lazy-line",
    "e919fcf3188e16b7": "www-domain",
    "6628fc4b4d0a89e0": "reference-definition",
    "b997889e92b42bb9": "task-nested-start",
    "1f696fce30fff23d": "task-marker-alone",
    "9ad727ec088161a5": "task-nested-start html-lazy-line",
    "3e6b45e6916dcbb9": "task-nested-start lazy-line-spaces",
    "794c71f2105cd00e": "task-in-quote",
    "8b128dc3039eb73d": "task-nested-start",
    "566f36c8520cfb1d": "task-nested-start task-in-quote",
    "87e564ebf813ea6e": "task-nested-start url-start",
    "70a6620d08f5e419": "task-nested-start",
    "69e199d4acb9aea1": "reference-definition",
    "dd98b21b85bfe591": "table-loose-item",
}
assert {n for n, _ in APART_DETECTORS} | {r for v in APART_ROWS.values() for r in v.split(" ")} == set(APART), \
    "a reason apart from cmark-gfm without its detector or a verdict"


def autolink_apart(b, c, text):
    # the reasons of the extended autolinks the two HTMLs show: a URL
    # autolink of cmark-gfm's after something else, a link of the library's
    # ending in ';' or one of cmark-gfm's before a ';', a www autolink of
    # cmark-gfm's on a domain the section refuses
    found = []
    if url_start(b, c, text)[1] != c:
        found.append("url-start")
    if semicolon_end(b, c, text) != (b, c):
        found.append("semicolon-end")
    if www_domains(b, c, text) != (b, c):
        found.append("www-domain")
    if digit_domains(b) != b:
        found.append("email-digit-end")
    return found


def apart_of(mode, text, b, c, off=None):
    # the library's HTML b and cmark-gfm's c of a difference: [] when they are
    # the same bytes, else the reasons of APART without whose detector the two
    # stay apart when every other one runs, or None when they explain nothing.
    # off: the two HTMLs of the document without the extended autolinks
    # (GitHub's dialect), where the detectors leave b and c apart: the
    # autolinks' reasons where that pair is explained
    if b == c:
        return []

    def needed(b, c):
        def alike(names):
            x, y = b, c
            for n, f in APART_DETECTORS:
                if n in names:
                    x, y = f(x, y, text)
            return x == y
        if b == c:
            return []
        if not alike(names):
            return None
        need = [n for n in names if not alike([x for x in names if x != n])]
        return need or [next(n for n in names if alike([n]))]
    names = [n for n, _ in APART_DETECTORS]
    need = needed(b, c)
    if need is None and off is not None:
        rest, links = needed(*off), autolink_apart(b, c, text)
        if rest is not None and links:
            need = [n for n in names if n in rest + links]
    if need is None:
        # what only the document's structure tells: a verdict per document,
        # with each detector that leaves fewer of the two HTMLs' lines apart
        r = APART_ROWS.get(key_of(mode, text))
        if not r:
            return None

        def apart_lines(x, y):
            return len(set(x.split("\n")) ^ set(y.split("\n")))
        more = [n for n, f in APART_DETECTORS if apart_lines(*f(b, c, text)) < apart_lines(b, c)]
        return [n for n in APART if n in r.split(" ") or n in more]
    if key_of(mode, text) in APART_ROWS:
        sys.exit("a verdict in APART_ROWS for a difference the detectors explain: %r" % text)
    return need


def structure_reasons(rows):
    # A verdict names the structure alone; what the document holds beside it
    # passes the detectors as every difference does: the document without
    # the first run of lines, or pair of lines, whose leaving out leaves no
    # structure apart (it agrees
    # with md4c in the form, or the detectors explain it) gives its reasons,
    # and a departure of the library's own its HTML shows anywhere is named
    # too. rows: (mode, text, the library's HTML); the reasons to add to each
    added = [None] * len(rows)
    names = [n for n, _ in DETECTORS]
    for two in (False, True):
        tried = [(i, mode, rest) for i, (mode, text, _) in enumerate(rows) if added[i] is None for rest in remainders(text, two)]
        theirs = ask(ORACLE, [(m, t) for _, m, t in tried])
        ours = ask(DRIVER, [(m, t) for _, m, t in tried])
        for (i, mode, rest), a, b in zip(tried, theirs, ours):
            if added[i] is not None:
                continue
            fa, fb = form(a, rest), form(b, rest)
            if fa == fb:
                added[i] = []
            elif detected(fa, fb, names, rest):
                added[i] = reasons_of(mode, rest, fa, fb)
    for i, (mode, text, b) in enumerate(rows):
        if added[i] is None:
            sys.exit("a structure verdict whose document keeps a structure without a run of up to four lines or two "
                     "lines: %r" % text)
        added[i] = [n for n in added[i] + own_departures(text, b) if n != STRUCTURE[key_of(mode, text)]]
    return added


def c_literal(s):
    out = ['"']
    for ch in s.encode():
        if ch == 0x22:
            out.append('\\"')
        elif ch == 0x5C:
            out.append("\\\\")
        elif 0x20 <= ch < 0x7F and ch != 0x3F:
            out.append(chr(ch))
        else:
            out.append("\\%03o" % ch)
    out.append('"')
    return "".join(out)


def c_unliteral(s):
    # the inverse of c_literal, for the check of the written header
    assert s[0] == '"' and s[-1] == '"', s
    out, i = bytearray(), 1
    while i < len(s) - 1:
        if s[i] == "\\":
            if s[i + 1] in '"\\':
                out.append(ord(s[i + 1]))
                i += 2
            else:
                out.append(int(s[i + 1:i + 4], 8))
                i += 4
        else:
            out.append(ord(s[i]))
            i += 1
    return out.decode("utf-8")


LIT = r'("(?:[^"\\]|\\.)*")'
VECTOR = re.compile(r'^    \{(true|false), ' + LIT + ", " + LIT + r"\},$")
DIFFERENCE = re.compile(r'^    \{(true|false), "([a-z -]+)", ' + LIT + ", " + LIT + r', "([a-z -]*)", ' + LIT + r"\},$")
EXAMPLE = re.compile(r'^    \{(\d+), ' + LIT + ", " + LIT + r"\},$")


def rows_of(header):
    # (vectors, differences, examples): (mode, text, md4c's HTML); (mode,
    # reasons, text, md4c's HTML, the reasons apart from cmark-gfm,
    # cmark-gfm's HTML); (number, text, the specification's HTML)
    vectors, differences, examples = [], [], []
    for line in header.split("\n"):
        m = VECTOR.match(line)
        if m:
            vectors.append(("g" if m.group(1) == "true" else "c", c_unliteral(m.group(2)), c_unliteral(m.group(3))))
        m = DIFFERENCE.match(line)
        if m:
            differences.append(("g" if m.group(1) == "true" else "c", m.group(2).split(" "), c_unliteral(m.group(3)),
                                c_unliteral(m.group(4)), m.group(5).split(" ") if m.group(5) else [],
                                c_unliteral(m.group(6))))
        m = EXAMPLE.match(line)
        if m:
            examples.append((int(m.group(1)), c_unliteral(m.group(2)), c_unliteral(m.group(3))))
    return vectors, differences, examples


def counts_of(differences, which, names):
    counts = {r: 0 for r in names}
    for row in differences:
        for r in row[which]:
            counts[r] += 1
    return counts


def wrapped(text):
    words, line, lines = text.split(" "), "//   ", []
    for w in words:
        if len(line) + len(w) + 1 > 80 and line.strip() != "//":
            lines.append(line.rstrip())
            line = "//     "
        line += w + " "
    lines.append(line.rstrip())
    return lines


def header_of(vectors, differences, examples):
    lines = [
        "//------------------------------------------------------------------------------",
        "// SGCL: a C++20 application platform",
        "// Copyright (c) 2022-2026 Sebastian Nibisz",
        "// SPDX-License-Identifier: Apache-2.0",
        "//------------------------------------------------------------------------------",
        "// Generated by tools/markdown_vectors.py: do not edit. The HTML is md4c's",
        "// (md_html with MD_HTML_FLAG_XHTML: raw HTML kept, URLs unfiltered; github:",
        "// GitHub's dialect). MarkdownVectors: the documents whose HTML the library",
        "// writes as md4c does in the one form of the generator's form() (markdown.cpp's",
        "// in_form). MarkdownDifferences: those it writes otherwise, each with its",
        "// reasons, a document counted under each, and with cmark-gfm's HTML",
        "// (0.29.0.gfm.14, --unsafe; github: -e autolink -e table -e strikethrough",
        "// -e tasklist), which the library writes byte for byte unless the row names",
        "// why not. The reasons the library and md4c part, and their counts:",
    ]
    counts = counts_of(differences, 1, REASONS)
    for r, (verdict, text) in REASONS.items():
        lines += wrapped("%s (%d, %s): %s" % (r, counts[r], verdict, text))
    lines += ["// The reasons the library and cmark-gfm part, and their counts:"]
    counts = counts_of(differences, 4, APART)
    for r, (verdict, text) in APART.items():
        lines += wrapped("%s (%d, %s): %s" % (r, counts[r], verdict, text))
    lines += [
        "// GfmAutolinkExamples: the examples of GFM 0.29's section 6.9 with the",
        "// specification's own HTML.",
        "#pragma once",
        "",
        "struct MarkdownVector {",
        "    bool github;",
        "    const char* text;",
        "    const char* html;",
        "};",
        "",
        "inline const MarkdownVector MarkdownVectors[] = {",
    ]
    for mode, text, h in vectors:
        lines.append("    {%s, %s, %s}," % ("true" if mode == "g" else "false", c_literal(text), c_literal(h)))
    lines += [
        "};",
        "",
        "struct MarkdownDifference {",
        "    bool github;",
        "    const char* reasons;   // apart from md4c: the ids, separated by a space",
        "    const char* text;",
        "    const char* html;      // md4c's",
        "    const char* apart;     // apart from cmark-gfm: the ids; \"\" where the library writes its HTML",
        "    const char* gfm;       // cmark-gfm's",
        "};",
        "",
        "inline const MarkdownDifference MarkdownDifferences[] = {",
    ]
    for mode, rs, text, h, ap, g in differences:
        lines.append("    {%s, \"%s\", %s, %s, \"%s\", %s}," % ("true" if mode == "g" else "false", " ".join(rs), c_literal(text),
                                                            c_literal(h), " ".join(ap), c_literal(g)))
    lines += [
        "};",
        "",
        "struct MarkdownExample {",
        "    int number;",
        "    const char* text;",
        "    const char* html;",
        "};",
        "",
        "inline const MarkdownExample GfmAutolinkExamples[] = {",
    ]
    for n, text, h in examples:
        lines.append("    {%d, %s, %s}," % (n, c_literal(text), c_literal(h)))
    lines.append("};")
    return "\n".join(lines) + "\n"


if CHECK:
    # every row's HTML is what md4c and cmark-gfm write of its text today,
    # every example what the specification says; a reference absent, its
    # rows are counted as not checked
    vectors, differences, examples = rows_of(open(CHECK, encoding="utf-8").read())
    rows = [(m, t, h) for m, t, h in vectors] + [(m, t, h) for m, _, t, h, _, _ in differences]
    again = ask(ORACLE, [(m, t) for m, t, _ in rows])
    wrong = [(m, t) for (m, t, h), a in zip(rows, again) if a != h]
    for m, t in wrong[:SHOW]:
        sys.stderr.write("not md4c's HTML (%s): %r\n" % (m, t))
    gfm_wrong, unchecked = [], []
    if present(GFM):
        again = ask(GFM, [(m, t) for m, _, t, _, _, _ in differences])
        gfm_wrong = [(m, t) for (m, _, t, _, _, g), c in zip(differences, again) if c != g]
        for m, t in gfm_wrong[:SHOW]:
            sys.stderr.write("not cmark-gfm's HTML (%s): %r\n" % (m, t))
    else:
        unchecked.append("%d differences not checked against cmark-gfm: %s" % (len(differences), "%s is absent" % GFM if GFM else
                                                                                 "no program named"))
    spec, spec_wrong = spec_examples(), []
    if spec is None:
        unchecked.append("%d examples not checked against the specification: %s is absent" % (len(examples), GFM_SPEC))
    else:
        spec_wrong = [n for n, t, h in examples if (n, t, h) not in spec] + [n for n, _, _ in spec if n not in [e[0] for e in examples]]
        for n in spec_wrong:
            sys.stderr.write("example %d is not the specification's\n" % n)
    for u in unchecked:
        sys.stderr.write("NOT CHECKED: %s\n" % u)
    sys.stderr.write("%d vectors, %d differences, %d examples; %d not md4c's, %d not cmark-gfm's, %d not the specification's\n" %
                     (len(vectors), len(differences), len(examples), len(wrong), len(gfm_wrong), len(spec_wrong)))
    sys.exit(1 if wrong or gfm_wrong or spec_wrong or not vectors or not examples else 0)

if not present(GFM):
    sys.exit("cmark-gfm is needed to make the header: name it as the third argument (%s is no program)" % GFM)
examples = spec_examples()
if examples is None:
    sys.exit("GFM 0.29's text is needed to make the header: %s is absent (GFM_SPEC)" % GFM_SPEC)
for _, t in cases:
    assert not re.search(rb"<(li|input)", t.encode().lower()), "a text spells a tag the form rewrites: %r" % t
theirs = ask(ORACLE, cases)
ours = ask(DRIVER, cases)
gfms = ask(GFM, cases)
vectors, differences, exact, unexplained = [], [], 0, []
gfm_vectors = 0
for (mode, text), a, b, c in zip(cases, theirs, ours, gfms):
    if mode == "g" and entity_taken(text, b):
        sys.exit("the library takes an entity reference's character into an extended autolink: %r" % text)
    fa, fb = form(a, text), form(b, text)
    if fa == fb:
        vectors.append((mode, text, a))
        exact += a == b
        gfm_vectors += b != c
        continue
    rs = reasons_of(mode, text, fa, fb)
    if rs is None:
        unexplained.append((mode, text, a, b, c))
        continue
    differences.append((mode, rs, text, a, b, c))
# a document of GitHub's dialect no detector explains, written again without
# the extended autolinks: the autolinks' difference where that pair agrees,
# or where the detectors explain what stays apart
off = [(m, t) for m, t, _, _, _ in unexplained if m == "g"]
off_explained = {}
for (_, t), a, b in zip(off, ask(ORACLE, [("n", t) for _, t in off]), ask(DRIVER, [("n", t) for _, t in off])):
    fa, fb = form(a, t), form(b, t)
    rs = [] if fa == fb else reasons_of("g", t, fa, fb)
    if rs is not None:
        off_explained[t] = [n for n in rs if n != "autolink-extent"] + ["autolink-extent"]
still = []
for mode, text, a, b, c in unexplained:
    if mode == "g" and text in off_explained:
        differences.append((mode, off_explained[text], text, a, b, c))
    else:
        still.append((mode, text, a, b, c))
# one where a table's header line follows a paragraph's line, written again
# with the paragraph ended before the header line (a line of the header's
# block quote marks alone): table-after-paragraph where that pair is
# explained, md4c then starting the table too
split = [(m, t, split_paragraphs(t)) for m, t, _, _, _ in still if m == "g" and split_paragraphs(t) != t]
split_explained = {}
for (m, t, v), a, b in zip(split, ask(ORACLE, [(m, v) for m, _, v in split]), ask(DRIVER, [(m, v) for m, _, v in split])):
    fa, fb = form(a, v), form(b, v)
    rs = [] if fa == fb else reasons_of(m, v, fa, fb)
    if rs is not None:
        split_explained[t] = [n for n in rs if n != "table-after-paragraph"] + ["table-after-paragraph"]
unexplained = []
for mode, text, a, b, c in still:
    if mode == "g" and text in split_explained:
        differences.append((mode, split_explained[text], text, a, b, c))
    else:
        unexplained.append((mode, text, a, b))
structural = [i for i, (m, rs, t, _, _, _) in enumerate(differences) if key_of(m, t) in STRUCTURE]
for i, more in zip(structural, structure_reasons([(differences[i][0], differences[i][2], differences[i][4]) for i in structural])):
    m, rs, t, a, b, c = differences[i]
    differences[i] = (m, rs + [n for n in dict.fromkeys(more) if n not in rs], t, a, b, c)
for mode, text, a, b in unexplained[:SHOW]:
    sys.stderr.write("no reason (%s, %s): %r\n--- md4c\n%s--- ours\n%s\n" % (mode, key_of(mode, text), text, a, b))
if unexplained:
    sys.exit("%d differences without a reason: judge each, then a detector or a verdict in STRUCTURE" % len(unexplained))
stale = set(STRUCTURE) - {key_of(m, t) for m, _, t, _, _, _ in differences}
if stale:
    sys.exit("verdicts in STRUCTURE for no difference: %s" % ", ".join(sorted(stale)))

# cmark-gfm's side of each difference
rows, apart_unexplained, contradicted = [], [], []
# the documents of GitHub's dialect whose two HTMLs the detectors leave apart,
# written again by both without the extended autolinks
offs = [(i, t) for i, (m, _, t, _, b, c) in enumerate(differences) if m == "g" and apart_of(m, t, b, c) is None]
off_of = {i: (x, y) for (i, t), x, y in zip(offs, ask(DRIVER, [("n", t) for _, t in offs]), ask(GFM, [("n", t) for _, t in offs]))}
for i, (mode, rs, text, a, b, c) in enumerate(differences):
    ap = apart_of(mode, text, b, c, off_of.get(i))
    if ap is None:
        apart_unexplained.append((mode, text, b, c))
        continue
    if not ap:
        contradicted += [(r, text) for r in rs if REASONS[r][0] == "the library departs"]
    # md4c writing what cmark-gfm writes contradicts "md4c departs", but where
    # cmark-gfm departs too, from a text the library keeps (a reason of
    # APART whose verdict is the section's or the specification's)
    if len(rs) == 1 and REASONS[rs[0]][0] == "md4c departs" and form(a, text) == form(c, text) and \
            not any(APART[r][0] in ("the section", "the specification") for r in ap):
        contradicted.append((rs[0], text))
    rows.append((mode, rs, text, a, ap, c))
for mode, text, b, c in apart_unexplained[:SHOW]:
    sys.stderr.write("no reason apart from cmark-gfm (%s, %s): %r\n--- cmark-gfm\n%s--- ours\n%s\n" % (mode, key_of(mode, text), text, c, b))
if apart_unexplained:
    sys.exit("%d differences the library writes otherwise than cmark-gfm without a reason of APART" % len(apart_unexplained))
for r, text in contradicted[:SHOW]:
    sys.stderr.write("the verdict of %s (%s) contradicted by cmark-gfm: %r\n" % (r, REASONS[r][0], text))
if contradicted:
    sys.exit("%d verdicts contradicted by cmark-gfm: judge each reason again" % len(contradicted))
differences = rows

# the specification's examples, each written by the library as the text says
ex_ours = ask(DRIVER, [("g", t) for _, t, _ in examples])
for (n, t, h), b in zip(examples, ex_ours):
    if b != h:
        sys.exit("the library writes example %d otherwise than GFM 0.29:\n%s--- ours\n%s" % (n, h, b))

out = header_of(vectors, differences, examples)
assert rows_of(out) == (vectors, differences, examples), "the header does not read back as its rows"
sys.stdout.write(out)
apart = {(m, t) for m, _, t, _, _, _ in differences}
sys.stderr.write("%d vectors (%d byte for byte; %d written otherwise by cmark-gfm), %d differences (%d of the corpus's %d documents), "
                 "%d examples:\n" % (len(vectors), exact, gfm_vectors, len(differences),
                                     sum(1 for c in cases[:2 * len(CORPUS)] if c in apart), 2 * len(CORPUS), len(examples)))
for r, n in counts_of(differences, 1, REASONS).items():
    sys.stderr.write("  %s %d\n" % (r, n))
sys.stderr.write("  apart from cmark-gfm: %d, written as cmark-gfm writes them: %d\n" %
                 (sum(1 for d in differences if d[4]), sum(1 for d in differences if not d[4])))
for r, n in counts_of(differences, 4, APART).items():
    sys.stderr.write("  %s %d\n" % (r, n))
