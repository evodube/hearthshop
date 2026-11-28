// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// Translations. Every piece of text the player sees is written in English in the code, wrapped in Lang::T (plain
// text) or Lang::F (text with {named} blanks filled in). The English is the key: a language file,
// Data\SKSE\Plugins\Hearthshop\Lang\<language>.json, maps it to the translation. The language is the game's own
// (sLanguage in Skyrim.ini), or Language= under [Interface] in Hearthshop.ini. Anything a file doesn't have stays
// English, so half a translation works. tools/lang_extract.py writes Lang\english.json from the code: the list of
// everything there is to translate (see TRANSLATING.md).
#pragma once

#include <fmt/args.h>

namespace Lang
{
	void Load();  // the language and its file (at data loaded, before the ledger's fonts)

	const std::string& Language();  // "english", "french", "russian", ...

	// Every line the language file translates (English, translation): for the Magelight page, which looks its own
	// text up in them (WebUi)
	std::vector<std::pair<std::string, std::string>> All();

	// The text in the player's language. a_en must be a string literal (or a pointer to one, from a table marked
	// with N): the answer's kept against its address
	const char* T(const char* a_en);

	// The same for text that isn't a literal itself (a copy of one, kept in a std::string): looked up each time
	std::string TS(std::string_view a_en);

	// Marks a string literal in a table for translation (tools/lang_extract.py finds it); translated where it's
	// shown, with T. Does nothing itself
	constexpr const char* N(const char* a_en) { return a_en; }

	std::string Format(const char* a_en, const fmt::dynamic_format_arg_store<fmt::format_context>& a_args);

	// Text with named blanks: Lang::F("{name} works at {shop}", fmt::arg("name", n), fmt::arg("shop", s)). A
	// translation can put the blanks in any order. One that doesn't fit (a blank misspelt) falls back to English,
	// and is named in the log
	template <class... A>
	std::string F(const char* a_en, const A&... a_args)
	{
		fmt::dynamic_format_arg_store<fmt::format_context> store;
		(store.push_back(a_args), ...);
		return Format(a_en, store);
	}

	// The language's own font (Data\SKSE\Plugins\Hearthshop\<_font>), for scripts the bundled fonts haven't: empty
	// for the bundled ones
	const std::string& FontFile();

	// Which letters to load: "latin" (with Greek and Cyrillic: the default), "chinese", "chinese-full", "japanese",
	// "korean", "thai", "vietnamese"
	const std::string& Glyphs();

	// Letters past Latin and Greek: the bundled title font (Cinzel) hasn't them, so titles are in the text font
	bool NeedsWideFont();
}
