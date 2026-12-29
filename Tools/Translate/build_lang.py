#!/usr/bin/env python3
"""Builds Assets/Lang/<code>.lang from the game's English text with Meta NLLB-200 (free, offline).

    pip install ctranslate2 transformers sentencepiece huggingface_hub
    python Tools/Translate/build_lang.py all            (or a list: es fr de ...)

Collects the wide string literals the game draws, the title scroller and the How To Play guide.  Numbers (and printf number
formats) become '#', which translate.cpp fills in again.  A translation that loses a '#' is dropped (the game shows English).
Already translated lines are kept, so a re-run only translates what is new.
"""
import glob, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from languages import LANGUAGES  # noqa: E402
from pack_lang import pack  # noqa: E402

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
SKIP_FILES = ("GamingAI", "OSMImporter", "Debug", "Network", "LicenseWindow")          # not player-facing, or legal text
LITERAL = re.compile(r'//[^\n]*|/\*.*?\*/|((?:L"(?:[^"\\\n]|\\.)*"\s*)+)', re.S)
PART = re.compile(r'L"((?:[^"\\\n]|\\.)*)"')
NUMFMT = re.compile(r'%[-+ 0#]*\d*(?:\.(\d+))?(?:ll|l|h|z)?([diuf])')


def normal(s):
    """The lookup key, as Translator::Lookup makes it."""
    def fmt(m):
        if m.group(2) == "f" and m.group(1) != "0":
            return "#.#"
        return "#"
    s = NUMFMT.sub(fmt, s).replace("%%", "%")
    return re.sub(r"\d+", "#", s).strip(" ")


def wanted(s):
    if not re.search(r"[A-Za-z]{2}", s) or "\t" in s or "\n" in s:
        return False
    if re.search(r"%|\\|\.(wav|mp3|png|jpg|inl|dat|bin|txt|json|lang|cfg|md)\b|^\[|::|_", s):
        return False
    return True


def code_strings():
    out = []
    for f in sorted(glob.glob(os.path.join(ROOT, "*.inl")) + [os.path.join(ROOT, n) for n in ("main-gaming-funcs.cpp", "GUIConfigWindow.cpp", "GUIManager.cpp") if os.path.exists(os.path.join(ROOT, n))]):
        if os.path.basename(f).startswith(SKIP_FILES):
            continue
        text = open(f, encoding="utf-8", errors="ignore").read()
        for m in LITERAL.finditer(text):
            if not m.group(1):
                continue
            line = text[text.rfind("\n", 0, m.start()) + 1:m.start()]
            if re.search(r"debug\.log|Log\(|#include", line):
                continue
            s = "".join(PART.findall(m.group(1)))
            s = s.replace('\\"', '"').replace("\\'", "'")
            s = re.sub(r"\\u([0-9A-Fa-f]{4})", lambda x: chr(int(x.group(1), 16)), s)
            out.append(s)
    return out


def guide_strings():
    """The How To Play paragraphs, cleaned about as HowToPlay.inl cleans them."""
    out = []
    path = os.path.join(ROOT, "Assets", "HowToPlay", "Games-How-To-Play.md")
    if not os.path.exists(path):                                       # optional: not every project has a guide
        return out
    for raw in open(path, encoding="utf-8", errors="ignore"):
        s = raw.strip()
        if not s or s == "---" or s.startswith("See "):
            continue
        if s.startswith("#"):                                          # a heading: drawn in capitals as a section name
            h = re.sub(r"[*`]", "", s.lstrip("#")).strip()
            h = re.sub(r"^\d+ - ", "", h.split(" (")[0])
            out.extend([h, h.upper()])
            continue
        if s.startswith("|"):                                          # a table row: the game joins the cells, and translates each
            out.extend(c for c in (re.sub(r"[*`]", "", x).strip() for x in s.strip("|").split("|")) if c and not set(c) <= set("-: "))
            continue
        s = re.sub(r"^[*-] ", "", s)
        s = re.sub(r"^\*\*[^*]{4,60}\.\*\*\s*", "", s)
        s = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", s).replace("**", "").replace("`", "")
        s = re.sub(r"(?<!\w)\*(?!\s)|(?<!\s)\*(?!\w)", "", s).strip()
        if s:
            out.append(s)
    return out


def ticker_strings():
    """The title scroller: its literals joined, split on two spaces as TitleScreen.inl splits them."""
    path = os.path.join(ROOT, "TitleScreen.inl")
    if not os.path.exists(path):                                       # optional: no title scroller
        return []
    text = open(path, encoding="utf-8", errors="ignore").read()
    a = text.index("static const wchar_t kText[]")
    body = text[a:text.index(";\n", a)]
    joined = "".join(PART.findall(body))
    return [p.strip() for p in joined.split("  ") if p.strip()]


def keys():
    seen = {}
    for s in code_strings():
        k = normal(s)
        if wanted(s.replace("%", "") if NUMFMT.search(s) else s) and "%" not in NUMFMT.sub("", s).replace("%%", ""):
            seen.setdefault(k, None)
    missing = os.path.join(ROOT, "Assets", "Lang", "missing.txt")            # what the game could not translate while it was played
    extra = open(missing, encoding="utf-8", errors="ignore").read().split("\n") if os.path.exists(missing) else []
    for s in guide_strings() + ticker_strings() + extra:
        seen.setdefault(re.sub(r"\d+", "#", s), None)
    return [k for k in seen if k and "\t" not in k]


MODEL = "OpenNMT/nllb-200-distilled-1.3B-ct2-int8"     # Meta NLLB-200 (CC BY-NC 4.0: non-commercial use), CTranslate2 format


def game_titles():
    """Game names stay as they are in every language."""
    path = os.path.join(ROOT, "ArcadeMenu.inl")
    if not os.path.exists(path):                                       # no fixed names to keep in English
        return set()
    text = open(path, encoding="utf-8", errors="ignore").read()
    a = text.index("kArcadeMenuNames")
    return {t.upper() for t in PART.findall(text[a:text.index("};", a)])}


def engine():
    """Returns translate(rows, nllb_code) using the GPU when it works, else all CPU threads."""
    import ctranslate2
    import transformers
    from huggingface_hub import snapshot_download
    folder = os.environ.get("NLLB_MODEL") or snapshot_download(MODEL)
    tok = transformers.AutoTokenizer.from_pretrained(folder, src_lang="eng_Latn")
    tr = None
    for device, compute in (("cuda", "int8_float32"), ("cpu", "int8")):
        try:
            tr = ctranslate2.Translator(folder, device=device, compute_type=compute, intra_threads=max(1, (os.cpu_count() or 8) // 2))
            tr.translate_batch([tok.convert_ids_to_tokens(tok.encode("test"))], target_prefix=[["fra_Latn"]])
            print("using", device, flush=True)
            break
        except Exception as ex:
            print(device, "not usable:", ex, flush=True)

    def run(rows, code):
        tokens = [tok.convert_ids_to_tokens(tok.encode(r, truncation=True, max_length=500)) for r in rows]
        res = tr.translate_batch(tokens, target_prefix=[[code]] * len(rows), batch_type="tokens", max_batch_size=1536,
                                 beam_size=2, max_decoding_length=512, no_repeat_ngram_size=4)
        return [tok.decode(tok.convert_tokens_to_ids(h.hypotheses[0][1:]), skip_special_tokens=True).strip() for h in res]
    return run


def write_table():
    """Refreshes the language list inside translate.cpp from languages.py."""
    path = os.path.join(ROOT, "translate.cpp")
    text = open(path, "rb").read().decode("utf-8")
    nl = "\r\n" if "\r\n" in text else "\n"

    def esc(s):
        return "".join(c if ord(c) < 128 else ("\\u%04X" % ord(c)) for c in s)
    rows = "".join('        { "%s", L"%s" },%s' % (c, esc(n), nl) for c, _, n in LANGUAGES)
    a = text.index("const Translator::Language kLanguages[] =")
    a = text.index("{", a) + 1
    b = text.index("    };", a)
    open(path, "wb").write((text[:a] + nl + rows + text[b:]).encode("utf-8"))


def tidy(k, v):
    """Removes what the model adds to short game text; returns "" (= keep the English) when it clearly guessed."""
    v = re.sub(r"\s+([,.!?:;…])", r"\1", v).strip()
    if not re.search(r"[.!?…。！？।]\s*$", k):
        v = re.sub(r"\s*[.。।…]+$", "", v)
    if not k.lstrip().startswith("-"):
        v = v.lstrip("-–— ")
    words = len(k.split())
    if words <= 2 and len(v.split()) > words + 2:
        return ""
    return v


def main():
    codes = sys.argv[1:]
    if not codes:
        sys.exit(__doc__)
    if codes == ["--list"]:
        write_table()
        return
    known = {c: n for c, n, _ in LANGUAGES}
    if codes == ["all"]:
        codes = [c for c, _, _ in LANGUAGES]
    titles = game_titles()
    english = [k for k in keys() if k.upper() not in titles]
    print(len(english), "strings,", len(codes), "languages", flush=True)
    folder = os.path.join(ROOT, "Assets", "Lang")
    fixes = os.path.join(ROOT, "Tools", "Translate", "fixes")
    os.makedirs(folder, exist_ok=True)
    run = engine()

    def read(path):
        rows = {}
        if os.path.exists(path):
            for row in open(path, encoding="utf-8"):
                k, tab, v = row.rstrip("\r\n").partition("\t")
                if tab:
                    rows[k] = v
        return rows

    # German in full, then EVERY language's short (menu and game) text, then the long text of each
    FIRST = 3000
    ticker = {re.sub(r"\d+", "#", x) for x in ticker_strings()}
    plan = [("ticker", c) for c in codes] + [(None, c) for c in codes[:1]] + [(FIRST, c) for c in codes[1:]] + [(None, c) for c in codes[1:]]
    for limit, code in plan:
        try:
            path = os.path.join(folder, code + ".lang")
            done = read(path)
            todo = sorted((k for k in english if k not in done), key=len)      # menu and HUD text is short: it comes first
            if limit == "ticker":                                       # the title scroller in every language comes before all else
                todo = [k for k in todo if k in ticker]
            elif limit:
                todo = todo[:max(0, limit - len(done))]
            hand = read(os.path.join(fixes, code + ".tsv"))                   # hand-checked lines always win

            def save():
                merged = dict(done)
                merged.update(hand)
                n = 0
                with open(path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
                    for k, v in merged.items():
                        if k not in hand:
                            v = tidy(k, v)
                        if not v or v.count("#") != k.count("#") or len(v) >= 6 * len(k) + 20:
                            v = k                                       # rejected: keep the English, and do not ask again
                        f.write(k + "\t" + v + "\n")
                        n += 1
                os.replace(path + ".tmp", path)                              # a part-made file is usable and is carried on from
                return n

            save()
            for i in range(0, len(todo), 200):
                part = todo[i:i + 200]
                # ALL CAPS translates badly: give the model ordinary sentence case (the vector font draws capitals anyway)
                for k, v in zip(part, run([k.capitalize() if k.isupper() else k for k in part], known[code])):
                    done[k] = v.replace("\t", " ").replace("\n", " ").replace("\uff03", "#").strip()
                count = save()
                print(code, i + len(part), "/", len(todo), flush=True)
            count = save()
            pack(code)                                                    # the encrypted file the game loads
            print("OK", code, count, flush=True)
        except Exception as ex:
            print("FAILED", code, repr(ex), flush=True)


if __name__ == "__main__":
    main()
