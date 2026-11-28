# Translating Hearthshop

Hearthshop's text lives in one file per language. A translation is a single JSON file, and you don't need to compile anything.

## Where the text is

`Data\SKSE\Plugins\Hearthshop\Lang\english.json` lists every piece of text the mod shows, one line each:

```json
 "Open for business": "Open for business",
 "{shop} is yours. Open it for business in the ledger.": "{shop} is yours. Open it for business in the ledger.",
```

The left side is the English, and the mod looks lines up by it. The right side is what the player sees.

## Making a translation

1. Copy `english.json` and name the copy after the game's language. This is `sLanguage` in Skyrim.ini, in lower case: `french.json`, `german.json`, `italian.json`, `spanish.json`, `polish.json`, `russian.json`, `chinese.json`, `japanese.json`, and so on.
2. Translate the **right-hand side** of each line. Leave the left side exactly as it is.
3. Save the file as UTF-8.
4. Put it in `Data\SKSE\Plugins\Hearthshop\Lang\`.

The mod uses the game's language. To try a translation in an English game, set `Language = french` under `[Interface]` in `Data\SKSE\Plugins\Hearthshop.ini`.

You can stop partway. Any line you leave out, or leave empty, stays in English.

## Blanks and codes

- **`{name}`, `{gold}`, `{shop}`, ...** are filled in by the mod. Keep each one with exactly the same name. You can move them anywhere in the sentence, for example `"{gold} or {shop}"` → `"{shop}: {gold}"`. A line with a misspelt blank shows in English, and Hearthshop.log names it.
- **`%d`, `%s`, `%.0f`, `%.1f`, `%%`** (on sliders and a few labels) must stay as they are, and in the same order.
- `·` and `×` are just characters. Keep or change them as you like.

## Lines that start with `_`

| Line | What it's for |
|---|---|
| `_language`, `_about` | Notes for people: put your language, your name and the version. |
| `_font` | A font for scripts the bundled fonts don't have, relative to `Data\SKSE\Plugins\Hearthshop\`, e.g. `"Lang/NotoSansSC-Regular.otf"`. Ship the font with your translation (check its licence; Noto fonts are free). |
| `_glyphs` | Which letters to load: `chinese`, `chinese-full`, `japanese`, `korean`, `thai` or `vietnamese`. Leave it empty for Latin, Greek and Cyrillic, which load already. |

Russian, Ukrainian, Polish, Czech, Greek and other Latin, Greek and Cyrillic languages need neither `_font` nor `_glyphs`. Chinese, Japanese, Korean and Thai need both: a font that has the letters, and the matching `_glyphs`.

## A few lines to know about

- **Town names** (`Solitude`, `Whiterun`, ...) help the mod recognise which town a shop is in. Translate them to the names *the game* uses in your language.
- **Key names** (`Left Ctrl`, `Page Up`, ...) are shown in the ledger's Controls.
- **Furniture names** (`Shelf 1`, `Fine Shelf 1`, ...) are shown in the ledger and on the workshop bar.

## Hearthshop.esp

The names the game itself shows for the mod's objects, such as the crosshair over a shelf, come from `Hearthshop.esp`. Translate those with [xTranslator](https://www.nexusmods.com/skyrimspecialedition/mods/134) like any other mod, and include the translated esp in your patch.

## Packaging your patch

```
Data\SKSE\Plugins\Hearthshop\Lang\<language>.json
Data\SKSE\Plugins\Hearthshop\Lang\<your font>           (only if you set _font)
Data\Hearthshop.esp                                     (only if you translated it)
```

## After a Hearthshop update

New text shows in English until you add it. When the game starts with your language, Hearthshop.log lists:

```
Language: french - 893 of 915 lines translated; 22 not (in English); 3 no longer used (the English changed or went)
Language:   not translated: "..."
```

Copy the missing lines from the new `english.json` and translate them. You can delete the lines that are no longer used.

## For the code

All text the player sees must go through `Lang`:

- `Lang::T("Plain text")`: string literals only, because the translation is kept against the literal's address.
- `Lang::F("{count} sold for {gold} gold", fmt::arg("count", n), fmt::arg("gold", g))`: give every blank a name. Write whole sentences, not pieces joined together, and split plurals into two lines (`"1 day"`, `"{days} days"`).
- `Lang::N("...")` (or `LANG_N` in `src/sim`) marks a literal in a table. Translate it where it's shown, with `Lang::T(ptr)`, or `Lang::TS(str)` for a copy kept in a `std::string`.

The Magelight pages (`assets/magelight/Hearthshop/views`) do the same in JavaScript: `t("Plain text")`, `tf("{gold} gold", { gold: n })` with named blanks, and `N("...")` for a table's lines. Their text lands in the same `english.json`, and the game sends the page the player's translation, so one language file covers both ledgers.

Logs, ini keys, editor IDs and other text the player never sees stay plain.

Afterwards, run `python3 tools/lang_extract.py` to rewrite `assets/lang/english.json`. CI fails if the file is out of date, or if any `Lang::F` blank has no `fmt::arg`.
