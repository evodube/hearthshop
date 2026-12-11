// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Talk.h"

#include "Config.h"
#include "Staff.h"
#include "World.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>

namespace Talk
{
	namespace
	{
		// which voice types (their editor IDs, lower case) have a recording of each line (Skyrim.esm's info ID)
		std::unordered_map<std::uint32_t, std::vector<std::string>> g_voices;
		std::atomic<bool>                                            g_ready{ false };
		std::mt19937                                                 g_rng{ std::random_device{}() };
		std::chrono::steady_clock::time_point                        g_lastSaid{};

		std::string Lower(std::string a_s)
		{
			std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}

		bool Wanted(std::uint32_t a_info)
		{
			return std::any_of(std::begin(EspIds::kChatter), std::end(EspIds::kChatter), [&](const EspIds::ChatLine& l) { return l.info == a_info; });
		}

		// A voice file's name: <quest>_<topic>_<info ID, 8 hex>_<response>.fuz (or .xwm, .wav): the info, from it
		bool InfoOf(std::string_view a_name, std::uint32_t& a_info)
		{
			const auto dot = a_name.rfind('.');
			if (dot == std::string_view::npos) {
				return false;
			}
			a_name = a_name.substr(0, dot);
			const auto u1 = a_name.rfind('_');
			if (u1 == std::string_view::npos || u1 < 9) {
				return false;
			}
			const auto hex = a_name.substr(u1 - 8, 8);
			if (a_name[u1 - 9] != '_') {
				return false;
			}
			std::uint32_t v = 0;
			const auto    r = std::from_chars(hex.data(), hex.data() + hex.size(), v, 16);
			if (r.ec != std::errc() || r.ptr != hex.data() + hex.size()) {
				return false;
			}
			a_info = v;
			return true;
		}

		// "sound\voice\skyrim.esm\femaleeventoned": the voice type's, if it's one of Skyrim.esm's voice folders
		bool VoiceFolder(std::string a_dir, std::string& a_type)
		{
			a_dir = Lower(std::move(a_dir));
			std::replace(a_dir.begin(), a_dir.end(), '/', '\\');
			static constexpr std::string_view kPre = "sound\\voice\\skyrim.esm\\";
			if (a_dir.rfind(kPre, 0) != 0) {
				return false;
			}
			a_type = a_dir.substr(kPre.size());
			return !a_type.empty() && a_type.find('\\') == std::string::npos;
		}

		void Add(std::uint32_t a_info, const std::string& a_type, int& a_found)
		{
			auto& v = g_voices[a_info];
			if (std::find(v.begin(), v.end(), a_type) == v.end()) {
				v.push_back(a_type);
				++a_found;
			}
		}

		// An archive's names (its folders and files), read from its header: the voice files of the lines wanted
		int ReadArchive(const std::filesystem::path& a_path)
		{
			std::ifstream f(a_path, std::ios::binary);
			if (!f) {
				return 0;
			}
			struct Header
			{
				char          magic[4];
				std::uint32_t version, offset, flags, folders, files, folderNames, fileNames, fileFlags;
			} h{};
			f.read(reinterpret_cast<char*>(&h), sizeof(h));
			if (!f || std::memcmp(h.magic, "BSA\0", 4) != 0 || (h.version != 104 && h.version != 105) || !(h.flags & 0x1) || !(h.flags & 0x2)) {
				spdlog::warn("Talk: {} isn't an archive that can be read for its voice files (version {}, flags {:X})", a_path.filename().string(), h.version, h.flags);
				return 0;
			}
			std::vector<std::uint32_t> counts(h.folders);
			for (auto& c : counts) {
				char rec[24];
				f.read(rec, h.version == 105 ? 24 : 16);
				std::memcpy(&c, rec + 8, 4);
			}
			// each folder: its name, then its files' records (their names come after, all together, in the same order)
			std::vector<std::string> folderOf;
			folderOf.reserve(h.files);
			for (std::uint32_t i = 0; i < h.folders && f; ++i) {
				const int n = f.get();
				std::string name(static_cast<std::size_t>((std::max)(n, 1)), '\0');
				f.read(name.data(), n);
				if (!name.empty() && name.back() == '\0') {
					name.pop_back();
				}
				f.seekg(static_cast<std::streamoff>(counts[i]) * 16, std::ios::cur);
				for (std::uint32_t k = 0; k < counts[i]; ++k) {
					folderOf.push_back(name);
				}
			}
			std::string names(h.fileNames, '\0');
			f.read(names.data(), h.fileNames);
			if (!f) {
				spdlog::warn("Talk: {}: its names cut short", a_path.filename().string());
				return 0;
			}
			int         found = 0;
			std::size_t at = 0;
			std::string type;
			std::string lastDir;
			bool        lastOk = false;
			for (std::size_t i = 0; i < folderOf.size() && at < names.size(); ++i) {
				const auto end = names.find('\0', at);
				const std::string_view file(names.data() + at, (end == std::string::npos ? names.size() : end) - at);
				at = end == std::string::npos ? names.size() : end + 1;
				if (folderOf[i] != lastDir) {
					lastDir = folderOf[i];
					lastOk = VoiceFolder(lastDir, type);
				}
				std::uint32_t info = 0;
				if (lastOk && InfoOf(file, info) && Wanted(info)) {
					Add(info, type, found);
				}
			}
			return found;
		}

		void Build()
		{
			const std::filesystem::path data = "Data";
			int                         archives = 0, found = 0;
			std::error_code             ec;
			for (const auto& e : std::filesystem::directory_iterator(data, ec)) {
				const auto nm = Lower(e.path().filename().string());
				if (e.is_regular_file() && nm.size() > 4 && nm.ends_with(".bsa") && nm.find("voices") != std::string::npos) {
					++archives;
					found += ReadArchive(e.path());
				}
			}
			// and loose files (a mod's, or unpacked)
			const auto loose = data / "Sound" / "Voice" / "Skyrim.esm";
			for (const auto& e : std::filesystem::recursive_directory_iterator(loose, ec)) {
				if (!e.is_regular_file()) {
					continue;
				}
				std::uint32_t info = 0;
				if (InfoOf(e.path().filename().string(), info) && Wanted(info)) {
					Add(info, Lower(e.path().parent_path().filename().string()), found);
				}
			}
			std::size_t lines = 0;
			for (const auto& l : EspIds::kChatter) {
				if (g_voices.count(l.info)) {
					++lines;
				} else {
					spdlog::info("Talk: Skyrim.esm {:08X} has no voice file for anyone: never said", l.info);
				}
			}
			spdlog::info("Talk: {} of the {} chatter lines have voice files ({} recordings in all, in {} voice archive(s) and loose files)", lines,
				std::size(EspIds::kChatter), found, archives);
			g_ready = true;
		}

		std::string VoiceOf(RE::Actor* a_a)
		{
			auto* npc = a_a ? a_a->GetActorBase() : nullptr;
			auto* vt = npc ? static_cast<RE::TESActorBaseData*>(npc)->voiceType : nullptr;
			const char* id = vt ? vt->GetFormEditorID() : nullptr;
			return id && *id ? Lower(id) : std::string();
		}

		std::vector<int> LinesFor(RE::Actor* a_a, EspIds::ChatPool a_pool)
		{
			std::vector<int> out;
			if (!g_ready) {
				return out;
			}
			const auto vt = VoiceOf(a_a);
			if (vt.empty()) {
				return out;
			}
			for (int i = 0; i < static_cast<int>(std::size(EspIds::kChatter)); ++i) {
				const auto& l = EspIds::kChatter[i];
				if (l.pool != a_pool) {
					continue;
				}
				const auto it = g_voices.find(l.info);
				if (it != g_voices.end() && std::find(it->second.begin(), it->second.end(), vt) != it->second.end()) {
					out.push_back(i);
				}
			}
			return out;
		}
	}

	void Index()
	{
		if (!EspIds::kChatterTopic) {
			return;
		}
		std::thread([] {
			try {
				Build();
			} catch (const std::exception& e) {
				spdlog::error("Talk: reading the voice archives failed: {}", e.what());
			}
		}).detach();
	}

	void GameLoaded()
	{
		auto* q = EspIds::kChatterQuest ? RE::TESForm::LookupByID<RE::TESQuest>(World::Ours(EspIds::kChatterQuest)) : nullptr;
		if (q && !q->IsRunning()) {
			const bool ok = q->Start();
			spdlog::info("Talk: the chatter quest {}", ok ? "started" : "couldn't be started");
		}
		auto* topic = EspIds::kChatterTopic ? RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(EspIds::kChatterTopic)) : nullptr;
		auto* glob = RE::TESForm::LookupByID<RE::TESGlobal>(World::Ours(EspIds::kChatterLine));
		spdlog::info("Talk: on loading: the chatter quest {}, its topic {} ({} line(s), {} in the DLL's list), the line's global {}", q ? (q->IsRunning() ? "running" : "not running") : "missing",
			topic ? "there" : "missing", topic ? topic->numTopicInfos : 0, std::size(EspIds::kChatter), glob ? "there" : "missing");
	}

	bool Has(RE::Actor* a_speaker, EspIds::ChatPool a_pool) { return !LinesFor(a_speaker, a_pool).empty(); }

	bool Say(RE::Actor* a_speaker, EspIds::ChatPool a_pool)
	{
		auto* glob = RE::TESForm::LookupByID<RE::TESGlobal>(World::Ours(EspIds::kChatterLine));
		auto* topic = RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(EspIds::kChatterTopic));
		auto why = [&](const char* a_why) {
			// (each reason once a speaker, a pool: not every frame they're asked)
			static std::set<std::tuple<RE::FormID, int, std::string>> s_told;
			if (Config::Get().logChatter && a_speaker && s_told.insert({ a_speaker->GetFormID(), static_cast<int>(a_pool), a_why }).second) {
				const char* nm = a_speaker->GetDisplayFullName();
				spdlog::info("[chatter] {} ({:08X}, {}): nothing said from pool {}: {}", nm && *nm ? nm : "?", a_speaker->GetFormID(), VoiceOf(a_speaker), static_cast<int>(a_pool), a_why);
			}
			return false;
		};
		if (!a_speaker) {
			return false;
		}
		if (!glob || !topic) {
			return why("the chatter topic or its global isn't in the game (Hearthshop.esp?)");
		}
		// (one at a time: the global says which line, till the game has picked it. Two at once, one said the other's)
		const auto now = std::chrono::steady_clock::now();
		if (now - g_lastSaid < std::chrono::milliseconds(1500)) {
			return false;
		}
		const auto lines = LinesFor(a_speaker, a_pool);
		if (lines.empty()) {
			return why(!g_ready ? "the voice files aren't read yet" : VoiceOf(a_speaker).empty() ? "they have no voice type" : "no line of it recorded in their voice");
		}
		const int i = lines[std::uniform_int_distribution<std::size_t>(0, lines.size() - 1)(g_rng)];
		glob->value = static_cast<float>(i);
		if (!Staff::Speak(a_speaker, topic->GetFormID())) {
			return why("the game didn't take the Say (dead, not loaded, or the script call failed)");
		}
		g_lastSaid = now;
		if (Config::Get().logChatter) {
			const char* nm = a_speaker->GetDisplayFullName();
			spdlog::info("[chatter] {} ({}): line {} of the chatter ({:08X} of Skyrim.esm's), one of {} they have a voice for", nm && *nm ? nm : "?",
				VoiceOf(a_speaker), i, EspIds::kChatter[i].info, lines.size());
		}
		return true;
	}
}
