# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The test vectors of sgcl/txt/transliterate.h: for every built-in transform
# a corpus — the code points of its source script singly and in pairs of
# neighbours (Scripts.txt of the UCD on disk), for a transform from Latin
# what ICU writes of that script in Latin, and words and sentences besides —
# and ICU 78's answers (tools/translit_oracle.cpp, run as a program). ICU 78
# carries CLDR 48's transforms where the library carries CLDR 46's: the test
# (tests/txt/transliterate.cpp) holds the library to every answer but the
# cases it lists with their reasons. From the root of the tree:
#
#     python3 -I tools/translit_vectors.py ORACLE [--ucd DIR] > tests/txt/translit_tests.h
#
# ORACLE is the built tools/translit_oracle.cpp (its comment says how).
import os
import subprocess
import sys
import unicodedata

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unicode_version   # the tree's Unicode version, one place

unicode_version.require("translit_vectors")   # it reads unicodedata.category as well as .ucd/
ORACLE = sys.argv[1]
UCD = unicode_version.UCD
if "--ucd" in sys.argv:
    UCD = sys.argv[sys.argv.index("--ucd") + 1]
CAP = 300   # cases a transform at most, spread over its corpus

scripts = {}
for line in open(os.path.join(UCD, "Scripts.txt"), encoding="utf-8"):
    line = line.split("#")[0].strip()
    if not line:
        continue
    cps, name = (x.strip() for x in line.split(";"))
    lo, _, hi = cps.partition("..")
    scripts.setdefault(name, []).extend(range(int(lo, 16), int(hi or lo, 16) + 1))

def spread(items, n):
    if len(items) <= n:
        return items
    step = len(items) / n
    return [items[int(k * step)] for k in range(n)]

def corpus_of(script, words=()):
    cps = [c for c in scripts[script] if unicodedata.category(chr(c)) not in ("Cn", "Co", "Cs")]
    singles = [chr(c) for c in cps]
    pairs = [chr(a) + chr(b) for a, b in zip(cps, cps[1:])]
    return spread(singles, CAP // 2) + spread(pairs, CAP // 3) + list(words)

# ICU's utrans takes no BCP 47 form: asked by the name it stands for
ICU_NAME = {"und-Latn-t-und-cyrl": "Cyrillic-Latin"}

def ask(questions):
    text = "".join(f"{ICU_NAME.get(i, i)}\t{q.replace(chr(92), chr(92) * 2).replace(chr(10), chr(92) + 'n')}\n"
                   for i, q in questions)
    env = dict(os.environ, DYLD_LIBRARY_PATH="/opt/homebrew/opt/icu4c@78/lib")
    out = subprocess.run([ORACLE], input=text.encode("utf-8"), capture_output=True, check=True, env=env)
    answers = out.stdout.decode("utf-8").split("\n")[:-1]
    assert len(answers) == len(questions)
    return [a.replace("\\n", "\n").replace("\\t", "\t").replace("\\\\", "\\") for a in answers]

SCRIPT_OF = {
    "Cyrillic-Latin": ("Cyrillic", ["Москва", "Щёлково", "Український", "Беларусь", "Съезд"]),
    "Greek-Latin": ("Greek", ["Ελληνικά", "Αθήνα", "ψυχή", "Ἀριστοτέλης"]),
    "Armenian-Latin": ("Armenian", ["Հայաստան", "Երևան"]),
    "Georgian-Latin": ("Georgian", ["საქართველო", "თბილისი"]),
    "Hebrew-Latin": ("Hebrew", ["שלום", "ירושלים", "עִבְרִית"]),
    "Arabic-Latin": ("Arabic", ["مرحبا", "القاهرة", "العربية"]),
    "Syriac-Latin": ("Syriac", ["ܫܠܡܐ"]),
    "Thaana-Latin": ("Thaana", ["ދިވެހި"]),
    "Bengali-Latin": ("Bengali", ["বাংলা", "কলকাতা"]),
    "Devanagari-Latin": ("Devanagari", ["नमस्ते", "हिन्दी", "संस्कृतम्"]),
    "Gujarati-Latin": ("Gujarati", ["ગુજરાતી"]),
    "Gurmukhi-Latin": ("Gurmukhi", ["ਪੰਜਾਬੀ"]),
    "Kannada-Latin": ("Kannada", ["ಕನ್ನಡ"]),
    "Malayalam-Latin": ("Malayalam", ["മലയാളം"]),
    "Oriya-Latin": ("Oriya", ["ଓଡ଼ିଆ"]),
    "Tamil-Latin": ("Tamil", ["தமிழ்", "வணக்கம்"]),
    "Telugu-Latin": ("Telugu", ["తెలుగు"]),
    "Hangul-Latin": ("Hangul", ["안녕하세요", "서울", "한국어"]),
    "Hiragana-Latin": ("Hiragana", ["こんにちは", "ひらがな", "きゃっと"]),
    "Katakana-Latin": ("Katakana", ["カタカナ", "コーヒー", "ヴァイオリン"]),
    "Han-Latin": ("Han", ["中文", "北京", "重庆", "银行", "你好世界"]),
    "Hiragana-Katakana": ("Hiragana", ["ひらがな"]),
    "Katakana-Hiragana": ("Katakana", ["カタカナ"]),
}
# Thai-Latin: ICU parts Thai words with its dictionary (Any-BreakInternal),
# the library with txt's where the program has it; tests_txt has none: asked
# of single code points and pairs, where no word is parted
SCRIPT_OF_NO_WORDS = {"Thai-Latin": "Thai", "Ethiopic-Latin/Williamson": "Ethiopic"}

LATIN_OF = {   # a transform from Latin: its corpus, what ICU writes of the script in Latin
    "Latin-Cyrillic": "Cyrillic-Latin", "Latin-Greek": "Greek-Latin", "Latin-Armenian": "Armenian-Latin",
    "Latin-Georgian": "Georgian-Latin", "Latin-Hebrew": "Hebrew-Latin", "Latin-Arabic": "Arabic-Latin",
    "Latin-Syriac": "Syriac-Latin", "Latin-Thaana": "Thaana-Latin", "Latin-Bengali": "Bengali-Latin",
    "Latin-Devanagari": "Devanagari-Latin", "Latin-Gujarati": "Gujarati-Latin",
    "Latin-Gurmukhi": "Gurmukhi-Latin", "Latin-Kannada": "Kannada-Latin", "Latin-Malayalam": "Malayalam-Latin",
    "Latin-Oriya": "Oriya-Latin", "Latin-Tamil": "Tamil-Latin", "Latin-Telugu": "Telugu-Latin",
    "Latin-Hangul": "Hangul-Latin", "Latin-Hiragana": "Hiragana-Latin", "Latin-Katakana": "Katakana-Latin",
    "Latin-Thai": "Thai-Latin", "Latin-Ethiopic/Williamson": "Ethiopic-Latin/Williamson",
}

WORDS = ["hello", "world", "Zażółć gęślą jaźń", "naïve café", "Ærøskøbing", "straße", "Œuvre", "ĳ",
         "“quoted” – ‘text’…", "© ® ™ ½", "x² 10³", "ﬁve ﬂowers"]

questions = []
for id_, (script, words) in SCRIPT_OF.items():
    for q in corpus_of(script, words):
        questions.append((id_, q))
for id_, script in SCRIPT_OF_NO_WORDS.items():
    for q in corpus_of(script):
        questions.append((id_, q))
# the Latin of each script, as ICU writes it, for the transforms back
answers = ask(questions)
latin_of = {}
for (id_, q), a in zip(questions, answers):
    latin_of.setdefault(id_, []).append(a)
for id_, src in LATIN_OF.items():
    for q in spread(latin_of[src], CAP // 2) + ["a", "ka", "shri", "zh", "nya", "yo"]:
        questions.append((id_, q))
latin = corpus_of("Latin", WORDS)
for c in spread(list(range(0x2000, 0x2070)) + list(range(0x2100, 0x2190)) + list(range(0xFF01, 0xFF5F)), 120):
    latin.append(chr(c))
for q in latin:
    questions.append(("Latin-ASCII", q))
for q in ["a`b", "e^", "o\"", "`` text '' and \"double\" -- dash...", "(c) (tm) 1/2 a/b", "<---> ->", "c/o"]:
    for id_ in ("Any-Accents", "Accents-Any", "Any-Publishing", "Publishing-Any"):
        questions.append((id_, q))
for q in ["ＡＢＣ１２３", "ｶﾀｶﾅ", "abc 123", "！？", "ガ"]:
    questions.append(("Fullwidth-Halfwidth", q))
    questions.append(("Halfwidth-Fullwidth", q))
SENTENCES = ["Привет, мир! Это тест 2024.", "Ελληνικά και English", "中文和日本語のテキスト", "안녕 세상",
             "नमस्ते दुनिया", "שלום עולם", "مرحبا بالعالم", "Բարեւ Ձեզ", "გამარჯობა", "வணக்கம் உலகம்",
             "こんにちは世界", "Mixed Кириллица and Ελληνικά and 漢字", "ጤና ይስጥልኝ", "Zażółć gęślą jaźń"]
for q in SENTENCES:
    questions.append(("Any-Latin", q))
    questions.append(("Any-Latin; Latin-ASCII", q))
    questions.append(("und-Latn-t-und-cyrl", q))
    questions.append(("[:Greek:] Greek-Latin", q))
    questions.append(("NFD; [:Nonspacing Mark:] Any-Remove; NFC", q))
    questions.append(("Any-Lower", q))
    questions.append(("Any-Upper", q))
    questions.append(("NFKD", q))

# Words and sentences of each script, asked of its transform to Latin (and of
# Any-Latin): the contexts the rules hold between syllables, vowels and
# signs (a vowel after a final consonant in Hangul, a long vowel mark after
# each kana, a virama between consonants), which single code points and
# pairs do not reach (review of 2026-10-18, M7). Kept last, so the cases
# above stay as they were.
WORDS_OF = {
    "Cyrillic-Latin": ["Россия", "Хрущёв", "объявление", "подъезд", "Чайковский", "щука", "Київ", "Їжак",
                       "Ґанок", "Беларусь", "Македонија", "Ђорђе", "Љубљана", "Њујорк", "Џеп",
                       "Съешь же ещё этих мягких французских булок, да выпей чаю.",
                       "Широкая электрификация южных губерний даст мощный толчок подъёму сельского хозяйства."],
    "Greek-Latin": ["Θεσσαλονίκη", "Ξάνθη", "ψάρι", "ευχαριστώ", "αυγό", "Ευρώπη", "μπαμπάς", "ντομάτα",
                    "γκρεμός", "άγγελος", "Ἑλλάς", "ῥήτωρ", "ᾠδή",
                    "Ξεσκεπάζω την ψυχοφθόρα βδελυγμία.", "Ο Ζεύς και η Ήρα ευλόγησαν την Αθηνά."],
    "Armenian-Latin": ["Գյումրի", "Վանաձոր", "ուրախ", "եղբայր", "ճաշ", "Ես սիրում եմ Հայաստանը։"],
    "Georgian-Latin": ["ქუთაისი", "ბათუმი", "მადლობა", "წყალი", "ჭადრაკი", "მე მიყვარს საქართველო."],
    "Hebrew-Latin": ["תל אביב", "חיפה", "בְּרֵאשִׁית", "שָׁלוֹם", "כֹּהֵן", "ספר", "אני אוהב את ירושלים."],
    "Arabic-Latin": ["دمشق", "بيروت", "الرياض", "مُحَمَّد", "شُكْرًا", "مدرسة", "أنا أحب اللغة العربية."],
    "Syriac-Latin": ["ܐܠܗܐ", "ܡܠܟܐ", "ܟܬܒܐ"],
    "Thaana-Latin": ["މާލެ", "ދިވެހިރާއްޖެ", "ޝުކުރިއްޔާ"],
    "Bengali-Latin": ["ঢাকা", "রবীন্দ্রনাথ", "ধন্যবাদ", "ক্ষমা", "আমি বাংলায় গান গাই।"],
    "Devanagari-Latin": ["दिल्ली", "मुंबई", "क्षत्रिय", "ज्ञान", "श्री", "धन्यवाद", "हिंदी", "मैं हिंदी बोलता हूँ।"],
    "Gujarati-Latin": ["અમદાવાદ", "ગાંધી", "આભાર", "હું ગુજરાતી બોલું છું."],
    "Gurmukhi-Latin": ["ਅੰਮ੍ਰਿਤਸਰ", "ਸਤਿ ਸ੍ਰੀ ਅਕਾਲ", "ਧੰਨਵਾਦ"],
    "Kannada-Latin": ["ಬೆಂಗಳೂರು", "ಮೈಸೂರು", "ಧನ್ಯವಾದ"],
    "Malayalam-Latin": ["തിരുവനന്തപുരം", "കൊച്ചി", "നന്ദി"],
    "Oriya-Latin": ["ଭୁବନେଶ୍ୱର", "କଟକ", "ଧନ୍ୟବାଦ"],
    "Tamil-Latin": ["சென்னை", "மதுரை", "நன்றி", "க்ஷ", "ஸ்ரீ", "நான் தமிழ் பேசுவேன்."],
    "Telugu-Latin": ["హైదరాబాద్", "విజయవాడ", "ధన్యవాదాలు"],
    "Hangul-Latin": ["국어", "먹어", "각아", "읽어요", "앉아", "없어요", "한국어를 배워요", "부산", "대한민국",
                     "감사합니다", "괜찮아요", "닭", "삶", "값이", "꽃잎", "신라", "같이", "좋아요",
                     "저는 학생입니다.", "오늘 날씨가 좋네요."],
    "Hiragana-Latin": ["ありがとう", "おおさか", "とうきょう", "がっこう", "きっぷ", "しんぶん", "ちゃわん", "じゅう",
                       "おかあさん", "ほんや", "こんや", "ぢ", "づ", "ゔ", "わたしはがくせいです。"],
    "Katakana-Latin": ["カー", "ター", "サー", "ナー", "ハー", "マー", "ラー", "ガー", "パー", "キー", "クー", "ケー",
                       "コー", "スーパー", "ラーメン", "ビール", "コンピューター", "ニューヨーク", "ティー", "ディズニー",
                       "ファイル", "ウォーター", "チェック", "ジェット", "ヴィーナス", "テレビ", "メール",
                       "カタカナで書きます"],
    "Han-Latin": ["中华人民共和国", "上海", "广州", "长城", "银行行长", "重要", "重新", "音乐", "快乐", "北京大学",
                  "我爱北京天安门。", "今天天气很好。"],
    "Hiragana-Katakana": ["ありがとう", "がっこう", "ちゃわん"],
    "Katakana-Hiragana": ["コーヒー", "ラーメン", "チェック"],
}
for id_, words in WORDS_OF.items():
    for q in words:
        questions.append((id_, q))
        questions.append(("Any-Latin", q))

answers = ask(questions)

def cpp(s):
    out = '"'
    for ch in s:
        o = ord(ch)
        if ch == '"':
            out += '\\"'
        elif ch == "\\":
            out += "\\\\"
        elif ch == "\n":
            out += "\\n"
        elif ch == "?":
            out += "\\?"
        elif o < 0x20 or o == 0x7F or 0x80 <= o < 0xA0 or 0xD800 <= o < 0xE000:
            out += '" "\\x%02x" "' % o if o < 0x80 else ch
        else:
            out += ch
    return out + '"'

print("//------------------------------------------------------------------------------")
print("// SGCL: a C++20 application platform")
print("// Copyright (c) 2022-2026 Sebastian Nibisz")
print("// SPDX-License-Identifier: Apache-2.0")
print("//------------------------------------------------------------------------------")
print("#pragma once")
print()
print("// Generated by tools/translit_vectors.py (ICU 78 through tools/translit_oracle.cpp):")
print("// do not edit. Each case: a transform's ID, a text, what ICU writes of it")
print("// (ERROR … where ICU refuses the ID).")
print()
print("namespace oracle {")
print("    struct TranslitCase {")
print("        const char* id;")
print("        const char* text;")
print("        const char* icu;")
print("    };")
print()
print("    inline constexpr TranslitCase IcuTranslit[] = {")
for (id_, q), a in zip(questions, answers):
    print(f"        {{{cpp(id_)}, {cpp(q)}, {cpp(a)}}},")
print("    };")
print("}")
print(f"{len(questions)} cases", file=sys.stderr)
