// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Materials.h"

#include "Config.h"
#include "EspIds.h"
#include "Lang.h"
#include "World.h"

namespace Materials
{
	namespace
	{
		enum class M
		{
			Log,       // HearthFires.esm: Sawn Log
			Nails,     // HearthFires.esm: Nails
			Hinge,     // HearthFires.esm: Hinge
			Lock,      // HearthFires.esm: Lock
			Fittings,  // HearthFires.esm: Iron Fittings
			Horn,      // HearthFires.esm: Goat Horns
			Clay,      // HearthFires.esm: Clay
			Stone,     // HearthFires.esm: Quarried Stone
			Straw,     // HearthFires.esm: Straw
			Glass,     // HearthFires.esm: Glass
			Iron,      // Skyrim.esm: Iron Ingot
			Strips,    // Skyrim.esm: Leather Strips
			Leather,   // Skyrim.esm: Leather
			Linen,     // Skyrim.esm: Linen Wrap
			Firewood,  // Skyrim.esm: Firewood
			Dwarven,   // Skyrim.esm: Dwarven Metal Ingot
			Count
		};

		RE::TESBoundObject* ItemOf(M a_m)
		{
			static RE::TESBoundObject* s_items[static_cast<int>(M::Count)]{};
			static bool                s_looked = false;
			if (!s_looked) {
				s_looked = true;
				auto* dh = RE::TESDataHandler::GetSingleton();
				auto  hf = [&](RE::FormID a_local) { return dh ? dh->LookupForm<RE::TESBoundObject>(a_local, "HearthFires.esm") : nullptr; };
				auto  sk = [](RE::FormID a_id) { return RE::TESForm::LookupByID<RE::TESBoundObject>(a_id); };
				s_items[static_cast<int>(M::Log)] = hf(0x300E);
				s_items[static_cast<int>(M::Nails)] = hf(0x300F);
				s_items[static_cast<int>(M::Hinge)] = hf(0x3011);
				s_items[static_cast<int>(M::Lock)] = hf(0x3012);
				s_items[static_cast<int>(M::Fittings)] = hf(0x3035);
				s_items[static_cast<int>(M::Horn)] = hf(0x303F);
				s_items[static_cast<int>(M::Clay)] = hf(0x3043);
				s_items[static_cast<int>(M::Stone)] = hf(0x306C);
				s_items[static_cast<int>(M::Straw)] = hf(0x5A68);
				s_items[static_cast<int>(M::Glass)] = hf(0x5A69);
				s_items[static_cast<int>(M::Iron)] = sk(0x0005ACE4);
				s_items[static_cast<int>(M::Strips)] = sk(0x000800E4);
				s_items[static_cast<int>(M::Leather)] = sk(0x000DB5D2);
				s_items[static_cast<int>(M::Linen)] = sk(0x00034CD6);
				s_items[static_cast<int>(M::Firewood)] = sk(0x0006F993);
				s_items[static_cast<int>(M::Dwarven)] = sk(0x000DB8A2);
				if (!s_items[static_cast<int>(M::Log)]) {
					spdlog::warn("Materials: HearthFires.esm's building materials not found: furniture costs only Skyrim.esm's (iron, leather, linen, firewood)");
				}
			}
			return s_items[static_cast<int>(a_m)];
		}

		bool Has(const std::string& a_s, std::initializer_list<const char*> a_words)
		{
			for (const char* w : a_words) {
				if (a_s.find(w) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		// How big: from the piece's bounds (its longest side), 0 tiny (clutter) to 4 huge
		int SizeOf(const RE::TESBoundObject* a_base)
		{
			if (!a_base) {
				return 1;
			}
			const auto& b = a_base->boundData;
			const int   dx = b.boundMax.x - b.boundMin.x, dy = b.boundMax.y - b.boundMin.y, dz = b.boundMax.z - b.boundMin.z;
			const int   s = (std::max)({ dx, dy, dz });
			if (s <= 0) {
				return 1;  // (no bounds: a light, say)
			}
			return s < 40 ? 0 : s < 90 ? 1 : s < 160 ? 2 : s < 260 ? 3 : 4;
		}

		std::vector<Need> Work(int a_i)
		{
			std::vector<Need> out;
			if (a_i < 0 || a_i >= static_cast<int>(std::size(EspIds::kCatalog))) {
				return out;
			}
			const auto&      e = EspIds::kCatalog[a_i];
			const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
			auto*            base = e.id ? RE::TESForm::LookupByID<RE::TESBoundObject>(id) : nullptr;
			// what it is, by its name (its subgroup and model only where said: a model's folders say "furniture", which
			// has "urn" in it)
			auto lower = [](std::string a_s) {
				std::transform(a_s.begin(), a_s.end(), a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return a_s;
			};
			const std::string n = lower(e.name);
			const std::string sg = lower(e.sub);
			std::string       m;
			if (auto* model = base ? base->As<RE::TESModel>() : nullptr; model && model->GetModel()) {
				m = lower(model->GetModel());
			}
			const int  t = SizeOf(base);
			const auto cat = e.cat;
			auto add = [&](M a_m, int a_n) {
				auto* item = ItemOf(a_m);
				if (!item || a_n <= 0) {
					return;
				}
				for (auto& o : out) {
					if (o.item == item) {
						o.count += a_n;
						return;
					}
				}
				out.push_back({ item, a_n });
			};
			auto by = [&](std::initializer_list<int> a_tiers) { return *(a_tiers.begin() + (std::min)(t, static_cast<int>(a_tiers.size()) - 1)); };
			auto wood = [&] {
				add(M::Log, by({ 1, 1, 2, 3, 4 }));
				add(M::Nails, by({ 2, 2, 4, 6, 8 }));
			};

			// natural things, and small clutter: nothing
			if ((cat == EspIds::Cat::Outdoor || cat == EspIds::Cat::Decor) &&
				(Has(n, { "tree", "shrub", "bush", "plant", "flower", "fern", "rock", "boulder", "moss", "grass", "mushroom", "bone", "skull", "skeleton",
						    "ribcage", "driftwood", "stump", "ivy", "vine", "carcass", "corpse", "root", "thistle", "lavender", "deathbell", "nirnroot", "cabbage",
						    "wheat", "gourd", "leek", "potato" }) ||
					(cat == EspIds::Cat::Outdoor && Has(m, { "landscape\\", "plants\\", "trees\\" }))) &&
				!Has(n, { "planter", "potted", "trophy", "mounted", "banner", "sign" })) {
				return out;
			}
			if (t == 0 && cat != EspIds::Cat::Light && cat != EspIds::Cat::Staff) {
				return out;
			}
			if (base && base->Is(RE::FormType::NPC)) {  // a mannequin
				add(M::Log, 1);
				add(M::Nails, 2);
				add(M::Linen, 1);
				return out;
			}
			if (Has(n, { "dwemer", "dwarven" }) || Has(m, { "dwemer" })) {
				add(M::Dwarven, (std::max)(1, t));
				return out;
			}
			if (Has(n, { "sign" })) {  // (an inn's signpost before its name: "Frozen Hearth" is no fire)
				add(M::Log, 1);
				add(M::Nails, 2);
				add(M::Fittings, 1);
				return out;
			}
			// lights
			if (cat == EspIds::Cat::Light || Has(n, { "chandelier", "lantern", "sconce", "candelabra", "candlestick", "brazier", "firepit", "fire pit", "campfire", "hearth" })) {
				if (Has(n, { "chandelier" })) {
					add(M::Iron, (std::max)(1, t / 2 + 1));
					add(M::Fittings, 1);
				} else if (Has(n, { "lantern", "lamp" })) {
					add(M::Iron, 1);
					add(M::Glass, 1);
				} else if (Has(n, { "brazier" })) {
					add(M::Iron, 2);
					add(M::Firewood, 2);
				} else if (Has(n, { "fire", "hearth" })) {
					add(M::Stone, 2);
					add(M::Firewood, 2);
				} else if (Has(n, { "sconce", "candelabra", "candlestick", "stand" })) {
					add(M::Iron, 1);
				}
				return out;  // (a candle on its own: nothing)
			}
			// beds and bedding
			if (Has(n, { "bedroll" })) {
				add(M::Leather, 1);
				add(M::Straw, 1);
				return out;
			}
			if (Has(n, { "bed" }) && !Has(n, { "bedside" })) {
				const bool big = t >= 3;
				add(M::Log, big ? 3 : 2);
				add(M::Nails, big ? 6 : 4);
				add(M::Straw, big ? 3 : 2);
				add(M::Linen, big ? 2 : 1);
				return out;
			}
			if (Has(n, { "door" })) {
				add(M::Log, 2);
				add(M::Nails, 4);
				add(M::Fittings, 1);
				add(M::Hinge, 2);
				return out;
			}
			// cloth and hide
			if (Has(n, { "rug", "carpet" }) || sg == "rugs") {
				add(Has(n, { "fur", "bear", "pelt", "hide", "wolf" }) ? M::Leather : M::Linen, by({ 1, 1, 2, 3, 4 }));
				return out;
			}
			if (Has(n, { "banner", "tapestry", "hanging", "curtain", "flag", "cloth" })) {
				add(Has(n, { "pelt", "hide", "fur" }) ? M::Leather : M::Linen, (std::max)(1, t));
				add(M::Strips, 1);
				return out;
			}
			if (Has(n, { "tent" })) {
				add(M::Leather, 2 + t);
				add(M::Log, 1);
				add(M::Strips, 2);
				return out;
			}
			if (Has(n, { "sack", "pillow", "cushion" })) {
				add(M::Linen, 1);
				return out;
			}
			// trophies on the wall
			if (Has(n, { "mounted", "trophy", "plaque", "antler", "horn" })) {
				add(M::Log, 1);
				add(M::Nails, 2);
				add(M::Fittings, 1);
				if (Has(n, { "goat" })) {
					add(M::Horn, 1);
				}
				return out;
			}
			// containers
			if (Has(n, { "display case", "displaycase", "glass" }) || (cat == EspIds::Cat::Display && Has(n, { "case" }))) {
				add(M::Log, (std::max)(1, t - 1));
				add(M::Nails, 2 + t);
				add(M::Glass, (std::max)(1, t / 2 + 1));
				add(M::Hinge, 1);
				return out;
			}
			if (Has(n, { "crate", "box" })) {
				add(M::Log, 1);
				add(M::Nails, 2);
				return out;
			}
			if (Has(n, { "barrel", "keg" })) {
				add(M::Log, (std::max)(1, t - 1));
				add(M::Nails, 2);
				add(M::Fittings, 1);
				return out;
			}
			if (Has(n, { "wardrobe", "cupboard", "dresser", "cabinet", "drawer", "armoire" })) {
				wood();
				add(M::Hinge, 2);
				return out;
			}
			if (Has(n, { "chest", "trunk", "coffer", "strongbox", "safe" })) {
				add(M::Log, (std::max)(1, t - 1));
				add(M::Nails, 2);
				add(M::Fittings, 1);
				add(M::Hinge, 1);
				add(M::Lock, 1);
				return out;
			}
			if (Has(n, { "basket" })) {
				add(M::Straw, 2);
				return out;
			}
			if (Has(n, { "dummy", "target" })) {
				add(M::Log, 1);
				add(M::Straw, 2);
				add(M::Linen, 1);
				return out;
			}
			// metal, stone, clay
			if (Has(n, { "anvil", "cauldron", "cookpot", "cage", "grill", "iron", "steel", "metal", "spit" })) {
				add(M::Iron, by({ 1, 1, 2, 3, 4 }));
				return out;
			}
			if (Has(n, { "stone", "statue", "shrine", "pillar", "column", "well", "tomb", "sarcophag", "altar", "monument", "marble", "brick", "grave", "headstone" })) {
				add(M::Stone, by({ 1, 1, 2, 4, 6 }));
				return out;
			}
			if (Has(n, { "urn", "vase", "jug", "pottery", "planter", "pot" })) {
				add(M::Clay, by({ 1, 1, 1, 2, 3 }));
				return out;
			}
			// anything else: wood (shelves, tables, chairs, benches, counters, stairs, fences, stalls, racks)
			wood();
			return out;
		}

		std::map<int, std::vector<Need>> g_cache;
	}

	bool On() { return Config::Get().materials; }

	std::vector<Need> CostOf(int a_catalog)
	{
		if (!On()) {
			return {};
		}
		auto it = g_cache.find(a_catalog);
		if (it == g_cache.end()) {
			it = g_cache.emplace(a_catalog, Work(a_catalog)).first;
		}
		return it->second;
	}

	int Have(const RE::TESBoundObject* a_item)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_item) {
			return 0;
		}
		const auto counts = player->GetInventoryCounts([&](RE::TESBoundObject& a_obj) { return &a_obj == a_item; });
		int        n = 0;
		for (const auto& [item, c] : counts) {
			n += c;
		}
		return n;
	}

	std::string Describe(const std::vector<Need>& a_cost)
	{
		std::string s;
		for (const auto& c : a_cost) {
			const char* nm = c.item ? c.item->GetName() : nullptr;
			s += (s.empty() ? "" : ", ") + fmt::format("{} {}", c.count, nm && *nm ? nm : "?");
		}
		return s;
	}

	bool CanAfford(int a_catalog, std::string* a_why)
	{
		std::string short_;
		for (const auto& c : CostOf(a_catalog)) {
			if (const int have = Have(c.item); have < c.count) {
				const char* nm = c.item->GetName();
				short_ += (short_.empty() ? "" : ", ") + fmt::format("{} {}", c.count - have, nm && *nm ? nm : "?");
			}
		}
		if (!short_.empty() && a_why) {
			*a_why = Lang::F("Not enough materials: {missing} more", fmt::arg("missing", short_));
		}
		return short_.empty();
	}

	bool Take(int a_catalog)
	{
		const auto cost = CostOf(a_catalog);
		if (cost.empty()) {
			return true;
		}
		if (!CanAfford(a_catalog)) {
			return false;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		for (const auto& c : cost) {
			player->RemoveItem(c.item, c.count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		spdlog::info("Materials: {} built with {}", EspIds::kCatalog[a_catalog].name, Describe(cost));
		return true;
	}

	void GiveBack(int a_catalog)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || a_catalog < 0 || a_catalog >= static_cast<int>(std::size(EspIds::kCatalog))) {
			return;
		}
		auto it = g_cache.find(a_catalog);
		const auto cost = it != g_cache.end() ? it->second : (g_cache[a_catalog] = Work(a_catalog));  // (given back whether it's on now or not: it was paid)
		for (const auto& c : cost) {
			player->AddObjectToContainer(c.item, nullptr, c.count, nullptr);
		}
		if (!cost.empty()) {
			World::Notify(Lang::F("Materials back: {list}", fmt::arg("list", Describe(cost))));
			spdlog::info("Materials: {} put away, given back {}", EspIds::kCatalog[a_catalog].name, Describe(cost));
		}
	}

	int CatalogOf(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base) {
			return -1;
		}
		for (int i = 0; i < static_cast<int>(std::size(EspIds::kCatalog)); ++i) {
			const auto& e = EspIds::kCatalog[i];
			if (e.id && (e.vanilla ? e.id : World::Ours(e.id)) == base->GetFormID()) {
				return i;
			}
		}
		return -1;
	}
}
