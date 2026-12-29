# The translation system (`translate.h` / `translate.cpp`)

English is the source language. Other languages come from ready-made files, `Assets/Lang/<code>.lang`, built on the developer's computer with **Meta NLLB-200** (free, offline, no character limit; model licence CC BY-NC 4.0, non-commercial). The game never connects to a translation service, needs no API key and costs players nothing.

> Google Translate is **not** used: its service needs a billed API key. The class only reads language files, so files made with any other tool work too.

## What is and is not supported

| Item | State |
| --- | --- |
| Languages | 20 plus English: German, Spanish, French, Italian, Portuguese, Dutch, Polish, Chinese, Japanese, Korean, Hindi, Arabic, Russian, Turkish, Bengali, Urdu, Indonesian, Vietnamese, Persian, Marathi (`kSupported` in `translate.cpp`). `Tools/Translate/languages.py` lists more for later |
| Menus, HUD text, vector lettering, title scroller, How To Play paragraphs | translated at draw / load time |
| Western European accents | drawn by the vector font (`VectorAccentGlyph`) |
| Any other letter (Polish, Czech, Turkish marks; Cyrillic, Greek, Chinese, Japanese, Korean, Hindi, Arabic, Thai ...) | that string is drawn by the **platform text renderer** instead (`VPlatformText`): readable and correctly shaped, but not vector lettering. Checked on neither Linux nor Android, whose text renderers may lack these scripts |
| Right-to-left languages | text order is handled by the platform renderer; screen layouts are not mirrored |
| Licence (`LICENSE`), credits (`credits.bin`) | English only, on purpose (legal text) |
| Typing in the player's language (input methods) | **not** provided |
| Text built at run time from words (`%s`), How To Play tables and headings | stays in English |
| Voices and sound | English |

Machine translation makes mistakes, especially with short game words. Have a native speaker check a language before you advertise it.

## The language pack (separate from the game)

The game ships in English. The **language pack** is the folder `Assets/Lang` (one `<code>.lpk` file per language), archived on its own. A player unpacks it into the game's `Assets` folder.

At start-up the game looks for the files: the selector lists only the languages it finds. If the saved language is missing (pack not installed or removed), the game uses English and saves that. When a player picks a language that is not installed, the game downloads it from the address in `translate.cpp` (`kLangHost`, `kLangPath`), which must be public. Nothing is downloaded at start-up.

| File | Put in | Needed by |
| --- | --- | --- |
| `Assets/Lang/*.lpk` | the language pack | players |
| `translate.h`, `translate.cpp`, `VectorScript.h`, `VectorScript.cpp` | source backup (compiled into the game) | developer |
| `Tools/Translate/build_lang.py`, `languages.py`, `fixes/*.tsv` | source backup | developer, to rebuild the pack |
| `Docs/translate-usage-example.md` | source backup | developer |

## Packing and encryption

The game reads only `<code>.lpk`: the text gzip-compressed, then sealed with PUNPack (stream cipher and CRC32, `PUNPack::OpenArchive`). The plain `.lang` files are the working copies: edit them or the fixes file, then run `python Tools/Translate/pack_lang.py` (the build tool does it itself). Ship only the `.lpk` files. A saved language is unpacked during the loading screen, which shows "UNPACKING LANGUAGE PACK". The key travels inside the file, so this stops casual reading and editing, not a determined person.

## For players

**System Options (Alt+O) > Game Play > Language.** The change applies at once; **Save** keeps it, **Close** restores the previous language. It is stored as `language` in the configuration (`"en"`, `"fr"`, ...).

## Using the class in code

```cpp
#include "translate.h"

Translator& tr = Translator::Get();                 // one shared instance
tr.SetDirectory(AssetsDir / L"Lang");               // once, at start-up
tr.SetLanguage("fr");                               // loads fr.lang; "en" switches translation off

const std::wstring& a = tr.Tr(std::wstring(L"GAME OVER"));
std::wstring b = tr.Tr(L"SCORE 1500");              // uses the entry "SCORE #", keeps 1500
const wchar_t* c = tr.TrC(L"PRESS FIRE OR ENTER");  // pointer form for drawing helpers
```

| Member | Purpose |
| --- | --- |
| `Get()` | the instance |
| `SetDirectory(path)` | folder with the `.lang` files |
| `Available()` | English plus every language whose file exists: code and own name |
| `SetLanguage(code)` | load a language; `false` if unknown or the file is missing (English is shown) |
| `Code()` | the current code |
| `Active()` | `true` when a translation table is loaded |
| `Generation()` | goes up at every change; rebuild any prepared text when it differs |
| `Tr(string)` / `Tr(pointer)` | translation, or the English unchanged |
| `TrC(pointer)` | pointer version that does not copy when English |

### Rules

- **Do not translate by hand in game code** if you draw through `VDrawText`, `VDrawTextCentered`, `DrawHallText`, `ChText`, `ChTextC`, `SoFit`, `SuFit` or `KsText`: they already call the translator.
- **A new drawing helper that measures text** must translate *before* measuring, or longer languages overflow:

  ```cpp
  text = Translator::Get().TrC(text);          // first
  const float width = advance * wcslen(text);  // then measure
  ```
- **Numbers:** every run of digits is a `#` in the key. A string that itself contains `#` is left in English.
- **Prepared text** (wrapped paragraphs, cached strings): remember `Generation()` and rebuild when it changes, as `HtpLoad` and the title scroller do.
- **Do not translate** file names, configuration keys, log messages or anything compared as data.
- **Threads:** every member is safe to call from any thread.
- **Cost:** English is one atomic read. Otherwise one locked hash lookup per draw, with results cached.

## The language file

`Assets/Lang/fr.lang`, UTF-8, one entry per line, a single TAB between:

```
GAME OVER	FIN DE LA PARTIE
SCORE #	SCORE #
```

- The left side must match the English exactly (capitals included), with digits written as `#`.
- Keep the same number of `#` on both sides.
- To fix a bad translation, edit the right side. The build tool keeps existing lines.

## Building or updating the language files

```sh
python -m venv .translate
.translate/Scripts/python -m pip install ctranslate2 transformers sentencepiece huggingface_hub      # Linux / macOS: .translate/bin/python
.translate/Scripts/python Tools/Translate/build_lang.py all
```

The first run downloads the model once (about 1.4 GB). Hand-checked corrections go in `Tools/Translate/fixes/<code>.tsv` (English, TAB, translation) and always win. Game names stay in English. The tool collects the strings from the `.inl` files, `main-gaming-funcs.cpp`, `GUIConfigWindow.cpp`, the title scroller and the How To Play guide. Run it again after adding English text. To retranslate a line, delete it from the `.lang` file first.

Ship the `Assets/Lang` folder with the game.

## Making more letters vector-drawn

On Windows nothing needs adding: `VectorScript` (DirectWrite) takes the outlines of any letter the stroke font lacks from the installed fonts, shapes them (Arabic joining, Indic clusters, right-to-left) and the game strokes them as vector lines. A machine without a font for a script shows missing-letter boxes. Linux, Android and Apple still use the platform text renderer.

A language already works through the platform renderer. To give it vector lettering, add its letters to `VectorAccentGlyph` (`main-gaming-funcs.cpp`). Scripts with thousands of characters, or that need shaping, would need their outlines generated from the open-licensed **Noto** fonts.

## Finding what is still English

Play in another language. Each line that had no translation is added to `Assets/Lang/missing.txt` (some are names, which are fine). Run `build_lang.py` again: it includes them, translates only what is new and repacks. Do not ship `missing.txt`.

## Testing

1. Pick a language and check the menus, a few games' HUDs, the title scroller and Ctrl+H.
2. Look for text that overflows its box: longer languages (German, French) show it first.
3. Choose English again and confirm everything returns.
