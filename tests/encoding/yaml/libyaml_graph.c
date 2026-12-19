// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The live reference of yaml::to_string in tests/encoding/yaml.cpp: libyaml
// (Homebrew's, linked statically: cc -O1 libyaml_graph.c -I<libyaml>/include
// <libyaml>/lib/libyaml.a, compiled by the test at its first use) reads each
// document the writer wrote today, as tools/yaml_oracle.cpp reads its texts:
//
//     libyaml_graph <documents>
//
// The documents in the corpus form ("#%%% <name>" before each, "#%%% end"
// after the last); for each, one line "<name>\t<graph>": every document's
// graph in tools/yaml_oracle.cpp's form, but for a plain scalar without a
// core tag, whose kind the core schema decides: it is written "P:<hex of
// its value>|", for the test to resolve; a sequence "[ ... ] ", a mapping
// "{ key value ... } ", an alias the graph of its anchor, an application's
// tag "<tag>" before its node, a document's end "\n" (written as the two
// characters \n here, the line being one); or "error".
#include <yaml.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char* data;
    size_t size, room;
} text;

static void add(text* t, const char* s, size_t n) {
    if (t->size + n + 1 > t->room) {
        t->room = (t->size + n + 1) * 2;
        t->data = realloc(t->data, t->room);
        if (!t->data) {
            exit(3);
        }
    }
    memcpy(t->data + t->size, s, n);
    t->size += n;
    t->data[t->size] = 0;
}

static void adds(text* t, const char* s) {
    add(t, s, strlen(s));
}

static const char Core[] = "tag:yaml.org,2002:";

// the value escaped as the oracle escapes it: '\' and '|' with a '\'
// before, NUL as \0, a line feed as \n
static void escaped(text* t, const unsigned char* v, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        char c = (char)v[i];
        if (c == '\\' || c == '|') {
            add(t, "\\", 1);
            add(t, &c, 1);
        } else if (c == 0) {
            adds(t, "\\0");
        } else if (c == '\n') {
            adds(t, "\\n");
        } else {
            add(t, &c, 1);
        }
    }
}

static void scalar(text* t, const char* tag, int plain, const unsigned char* v, size_t n) {
    char k = 0;
    if (tag && strcmp(tag, "!") == 0) {
        k = 's';
    } else if (tag && strncmp(tag, Core, sizeof Core - 1) == 0) {
        const char* name = tag + sizeof Core - 1;
        if (strcmp(name, "str") == 0) k = 's';
        else if (strcmp(name, "int") == 0) k = 'i';
        else if (strcmp(name, "float") == 0) k = 'f';
        else if (strcmp(name, "bool") == 0) k = 'b';
        else if (strcmp(name, "null") == 0) k = 'n';
    }
    if (tag && !k && strcmp(tag, "!") != 0) {
        adds(t, "<");
        adds(t, tag);
        adds(t, ">");
    }
    if (!k && plain) {
        static const char H[] = "0123456789abcdef";
        adds(t, "P:");
        for (size_t i = 0; i < n; ++i) {
            char h[2] = {H[v[i] >> 4], H[v[i] & 15]};
            add(t, h, 2);
        }
        adds(t, "| ");
        return;
    }
    char kind = k ? k : 's';
    add(t, &kind, 1);
    adds(t, "|");
    escaped(t, v, n);
    adds(t, "| ");
}

typedef struct {
    char* name;
    char* graph;
} anchor;

// The graph of every document of the text, or NULL when libyaml refuses it
static char* read_graph(const char* data, size_t size) {
    yaml_parser_t parser;
    yaml_parser_initialize(&parser);
    yaml_parser_set_input_string(&parser, (const unsigned char*)data, size);
    text out = {0};
    adds(&out, "");
    anchor anchors[4096];
    size_t nanchors = 0;
    struct {
        char* anchor;
        size_t start;
    } open[1024];
    size_t nopen = 0;
    int failed = 0;
    for (;;) {
        yaml_event_t e;
        if (!yaml_parser_parse(&parser, &e)) {
            failed = 1;
            break;
        }
        yaml_event_type_t type = e.type;
        if (type == YAML_DOCUMENT_START_EVENT) {
            for (size_t i = 0; i < nanchors; ++i) {
                free(anchors[i].name);
                free(anchors[i].graph);
            }
            nanchors = 0;
        } else if (type == YAML_DOCUMENT_END_EVENT) {
            adds(&out, "\\n");
        } else if (type == YAML_SCALAR_EVENT) {
            size_t start = out.size;
            scalar(&out, (const char*)e.data.scalar.tag, e.data.scalar.style == YAML_PLAIN_SCALAR_STYLE, e.data.scalar.value, e.data.scalar.length);
            if (e.data.scalar.anchor && nanchors < 4096) {
                anchors[nanchors].name = strdup((const char*)e.data.scalar.anchor);
                anchors[nanchors].graph = strndup(out.data + start, out.size - start);
                ++nanchors;
            }
        } else if (type == YAML_ALIAS_EVENT) {
            for (size_t i = nanchors; i-- > 0;) {
                if (strcmp(anchors[i].name, (const char*)e.data.alias.anchor) == 0) {
                    adds(&out, anchors[i].graph);
                    break;
                }
            }
        } else if (type == YAML_SEQUENCE_START_EVENT || type == YAML_MAPPING_START_EVENT) {
            int seq = type == YAML_SEQUENCE_START_EVENT;
            const char* tag = (const char*)(seq ? e.data.sequence_start.tag : e.data.mapping_start.tag);
            const char* a = (const char*)(seq ? e.data.sequence_start.anchor : e.data.mapping_start.anchor);
            size_t start = out.size;
            if (tag && strcmp(tag, "!") != 0 && !(strncmp(tag, Core, sizeof Core - 1) == 0 && strcmp(tag + sizeof Core - 1, seq ? "seq" : "map") == 0)) {
                adds(&out, "<");
                adds(&out, tag);
                adds(&out, ">");
            }
            adds(&out, seq ? "[ " : "{ ");
            if (nopen < 1024) {
                open[nopen].anchor = a ? strdup(a) : NULL;
                open[nopen].start = start;
                ++nopen;
            }
        } else if (type == YAML_SEQUENCE_END_EVENT || type == YAML_MAPPING_END_EVENT) {
            adds(&out, type == YAML_SEQUENCE_END_EVENT ? "] " : "} ");
            if (nopen > 0) {
                --nopen;
                if (open[nopen].anchor && nanchors < 4096) {
                    anchors[nanchors].name = open[nopen].anchor;
                    anchors[nanchors].graph = strndup(out.data + open[nopen].start, out.size - open[nopen].start - 1);
                    ++nanchors;
                } else {
                    free(open[nopen].anchor);
                }
            }
        }
        yaml_event_delete(&e);
        if (type == YAML_STREAM_END_EVENT) {
            break;
        }
    }
    yaml_parser_delete(&parser);
    for (size_t i = 0; i < nanchors; ++i) {
        free(anchors[i].name);
        free(anchors[i].graph);
    }
    if (failed) {
        free(out.data);
        return NULL;
    }
    return out.data;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        return 2;
    }
    FILE* f = fopen(argv[1], "rb");
    if (!f) {
        return 2;
    }
    text all = {0};
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        add(&all, buf, n);
    }
    fclose(f);
    size_t at = 0;
    const char* p = all.data;
    for (;;) {
        const char* head = strstr(p + at, "#%%% ");
        if (!head) {
            break;
        }
        const char* nl = strchr(head, '\n');
        if (!nl) {
            break;
        }
        size_t name_len = (size_t)(nl - head - 5);
        if (name_len == 3 && strncmp(head + 5, "end", 3) == 0) {
            break;
        }
        const char* next = strstr(nl, "\n#%%% ");
        if (!next) {
            break;
        }
        const char* body = nl + 1;
        size_t body_len = (size_t)(next + 1 - body);
        char* graph = read_graph(body, body_len);
        fwrite(head + 5, 1, name_len, stdout);
        fputc('\t', stdout);
        fputs(graph ? graph : "error", stdout);
        fputc('\n', stdout);
        free(graph);
        at = (size_t)(next + 1 - p);
    }
    return 0;
}
