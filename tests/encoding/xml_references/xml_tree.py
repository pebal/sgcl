# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# A reference of xml's writers in tests/encoding/xml_references.cpp: Python's
# xml.sax with namespaces on and its lexical handler (the standard library's
# expat underneath, run as a program, python3 -I), and pyexpat's own
# declaration handler for the XML declaration, read each document given:
#
#   xml_tree.py <file>...
#
# For each file, its events, a line each, then the line "%%end":
#   D <version> <encoding>            the XML declaration ("-" for no encoding)
#   S <{uri}local>                    a start tag ("{}local" for no namespace)
#   A <{uri}local> <hex of the value> its attributes, sorted, the namespace
#                                     declarations left out
#   T <hex>                           text, CDATA's included, adjacent pieces joined
#   C <hex>                           a comment
#   P <target> <hex of the data>      a processing instruction
#   E                                 an end tag
# or the one line "error <why>" before "%%end" when the reader refuses it.
# Text outside the root element is not reported by sax.
import sys
import xml.parsers.expat
import xml.sax
import xml.sax.handler


def hx(s):
    return s.encode('utf-8', 'surrogatepass').hex()


def name(pair):
    uri, local = pair
    return '{%s}%s' % (uri or '', local)


class Events(xml.sax.handler.ContentHandler):
    def __init__(self):
        super().__init__()
        self.out = []
        self.text = []

    def flush(self):
        if self.text:
            self.out.append('T ' + hx(''.join(self.text)))
            self.text = []

    def startElementNS(self, pair, qname, attrs):
        self.flush()
        self.out.append('S ' + name(pair))
        for key in sorted(attrs.getNames(), key=name):
            self.out.append('A %s %s' % (name(key), hx(attrs.getValue(key))))

    def endElementNS(self, pair, qname):
        self.flush()
        self.out.append('E')

    def characters(self, content):
        self.text.append(content)

    def processingInstruction(self, target, data):
        self.flush()
        self.out.append('P %s %s' % (target, hx(data or '')))

    # the lexical handler's
    def comment(self, content):
        self.flush()
        self.out.append('C ' + hx(content))

    def startCDATA(self):
        pass

    def endCDATA(self):
        pass

    def startDTD(self, name, public_id, system_id):
        pass

    def endDTD(self):
        pass


def declaration(data):
    found = []

    def handler(version, encoding, standalone):
        found.append('D %s %s' % (version, encoding or '-'))

    p = xml.parsers.expat.ParserCreate()
    p.XmlDeclHandler = handler
    try:
        p.Parse(data, True)
    except xml.parsers.expat.ExpatError:
        pass
    return found


def main():
    for path in sys.argv[1:]:
        data = open(path, 'rb').read()
        events = Events()
        parser = xml.sax.make_parser()
        parser.setFeature(xml.sax.handler.feature_namespaces, True)
        parser.setFeature(xml.sax.handler.feature_external_ges, False)
        parser.setProperty(xml.sax.handler.property_lexical_handler, events)
        parser.setContentHandler(events)
        try:
            parser.feed(data)
            parser.close()
            for line in declaration(data) + events.out:
                print(line)
        except xml.sax.SAXException as e:
            print('error %s' % str(e).replace('\n', ' '))
        print('%%end')


if __name__ == '__main__':
    main()
