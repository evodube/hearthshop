// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Lang.h"

#include <cctype>
#include <nlohmann/json.hpp>

namespace Lang
{
	namespace
	{
		const char* kFolder = "Data\\SKSE\\Plugins\\Hearthshop\\";

		std::mutex                                   g_lock;
		std::string                                  g_language = "english";
		std::unordered_map<std::string, std::string> g_text;   // English -> the translation
		std::unordered_map<const char*, const char*> g_known;  // a literal's address -> what's shown for it
		std::set<std::string>                        g_badSaid; // translations that didn't fit their blanks (said once)
		std::string                                  g_font;
		std::string                                  g_glyphs = "latin";
		bool                                         g_wide = false;

		std::string Lower(std::string a_s)
		{
			std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}

		std::string Trim(const std::string& a_s)
		{
			const auto b = a_s.find_first_not_of(" \t\r\n");
			const auto e = a_s.find_last_not_of(" \t\r\n");
			return b == std::string::npos ? std::string() : a_s.substr(b, e - b + 1);
		}

		// The game's language: Language= in Hearthshop.ini if set; else the game's sLanguage; else Skyrim.ini's
		std::string GameLanguage()
		{
			char buf[64]{};
			::GetPrivateProfileStringA("Interface", "Language", "", buf, sizeof(buf), "Data\\SKSE\\Plugins\\Hearthshop.ini");
			std::string v = buf;
			if (const auto semi = v.find(';'); semi != std::string::npos) {
				v.erase(semi);  // (a comment after it)
			}
			if (auto s = Trim(v); !s.empty()) {
				return Lower(s);
			}
			if (auto* set = RE::GetINISetting("sLanguage:General"); set && set->GetType() == RE::Setting::Type::kString) {
				if (const char* v = set->GetString(); v && *v) {
					return Lower(Trim(v));
				}
			}
			return "english";
		}

		// any letter past Latin Extended-B (U+024F), dashes and quotes aside: the title font can't draw it
		bool HasWideLetters(const std::string& a_s)
		{
			for (std::size_t i = 0; i < a_s.size();) {
				const auto     c = static_cast<unsigned char>(a_s[i]);
				std::uint32_t  cp = c;
				std::size_t    n = 1;
				if (c >= 0xF0) {
					n = 4;
					cp = c & 0x07;
				} else if (c >= 0xE0) {
					n = 3;
					cp = c & 0x0F;
				} else if (c >= 0xC0) {
					n = 2;
					cp = c & 0x1F;
				}
				for (std::size_t k = 1; k < n && i + k < a_s.size(); ++k) {
					cp = (cp << 6) | (static_cast<unsigned char>(a_s[i + k]) & 0x3F);
				}
				i += n;
				if (cp > 0x024F && !(cp >= 0x2010 && cp <= 0x2027)) {
					return true;
				}
			}
			return false;
		}

		std::optional<nlohmann::json> ReadJson(const std::string& a_path)
		{
			std::ifstream in(a_path, std::ios::binary);
			if (!in) {
				return std::nullopt;
			}
			try {
				return nlohmann::json::parse(in, nullptr, true, true);  // (comments allowed)
			} catch (const std::exception& e) {
				spdlog::error("Language: {} couldn't be read: {}", a_path, e.what());
				return std::nullopt;
			}
		}
	}

	void Load()
	{
		std::scoped_lock lk(g_lock);
		g_text.clear();
		g_known.clear();
		g_badSaid.clear();
		g_font.clear();
		g_glyphs = "latin";
		g_wide = false;
		g_language = GameLanguage();
		if (g_language == "english") {
			spdlog::info("Language: english (the text as it's written)");
			return;
		}
		const std::string path = std::string(kFolder) + "Lang\\" + g_language + ".json";
		auto              j = ReadJson(path);
		if (!j || !j->is_object()) {
			spdlog::info("Language: {} - no {} (or not readable): English", g_language, path);
			return;
		}
		for (auto it = j->begin(); it != j->end(); ++it) {
			if (!it.value().is_string()) {
				continue;
			}
			const std::string& k = it.key();
			const std::string  v = it.value().get<std::string>();
			if (k == "_font") {
				if (!v.empty()) {
					g_font = std::string(kFolder) + v;
				}
			} else if (k == "_glyphs") {
				if (!v.empty()) {
					g_glyphs = Lower(Trim(v));
				}
			} else if (!k.empty() && k[0] == '_') {
				// (_language, _author, _version, notes: for people)
			} else if (!v.empty()) {
				g_text[k] = v;
				g_wide = g_wide || HasWideLetters(v);
			}
		}
		spdlog::info("Language: {} - {} lines from {}{}{}", g_language, g_text.size(), path, g_font.empty() ? "" : ", its own font " + g_font,
			g_glyphs == "latin" ? "" : ", letters: " + g_glyphs);
		if (!g_font.empty() && !std::filesystem::exists(g_font)) {
			spdlog::warn("Language: its font {} isn't there: the bundled ones (letters they haven't show as ?)", g_font);
			g_font.clear();
		}
		// What's left to translate, against english.json (everything there is): for whoever keeps the translation up
		if (auto en = ReadJson(std::string(kFolder) + "Lang\\english.json"); en && en->is_object()) {
			std::vector<std::string> missing;
			std::size_t              all = 0;
			for (auto it = en->begin(); it != en->end(); ++it) {
				if (!it.key().empty() && it.key()[0] != '_') {
					++all;
					if (!g_text.contains(it.key())) {
						missing.push_back(it.key());
					}
				}
			}
			std::size_t stale = 0;
			for (const auto& [k, v] : g_text) {
				stale += en->contains(k) ? 0 : 1;
			}
			spdlog::info("Language: {} of {} lines translated; {} not (in English){}", all - missing.size(), all, missing.size(),
				stale ? fmt::format("; {} no longer used (the English changed or went)", stale) : "");
			for (std::size_t i = 0; i < missing.size() && i < 40; ++i) {
				spdlog::info("Language:   not translated: \"{}\"", missing[i]);
			}
			if (missing.size() > 40) {
				spdlog::info("Language:   ... and {} more", missing.size() - 40);
			}
		}
	}

	const std::string& Language() { return g_language; }

	std::vector<std::pair<std::string, std::string>> All()
	{
		std::scoped_lock lk(g_lock);
		return { g_text.begin(), g_text.end() };
	}

	const char* T(const char* a_en)
	{
		if (!a_en) {
			return "";
		}
		std::scoped_lock lk(g_lock);
		if (g_text.empty()) {
			return a_en;
		}
		if (auto it = g_known.find(a_en); it != g_known.end()) {
			return it->second;
		}
		const char* out = a_en;
		if (auto it = g_text.find(a_en); it != g_text.end()) {
			out = it->second.c_str();  // (g_text isn't changed again till another Load, which forgets g_known too)
		}
		g_known.emplace(a_en, out);
		return out;
	}

	std::string TS(std::string_view a_en)
	{
		std::scoped_lock lk(g_lock);
		if (!g_text.empty()) {
			if (auto it = g_text.find(std::string(a_en)); it != g_text.end()) {
				return it->second;
			}
		}
		return std::string(a_en);
	}

	std::string Format(const char* a_en, const fmt::dynamic_format_arg_store<fmt::format_context>& a_args)
	{
		const char* t = T(a_en);
		try {
			return fmt::vformat(t, a_args);
		} catch (const std::exception& e) {
			if (t != a_en) {
				bool say = false;
				{
					std::scoped_lock lk(g_lock);
					say = g_badSaid.insert(a_en).second;
				}
				if (say) {
					spdlog::warn("Language: the {} for \"{}\" doesn't fit its blanks ({}): English instead", g_language, a_en, e.what());
				}
				try {
					return fmt::vformat(a_en, a_args);
				} catch (...) {
				}
			} else {
				spdlog::error("Language: \"{}\" doesn't fit its blanks: {}", a_en, e.what());
			}
			return a_en;
		}
	}

	const std::string& FontFile() { return g_font; }
	const std::string& Glyphs() { return g_glyphs; }
	bool               NeedsWideFont() { return g_wide || !g_font.empty(); }
}
