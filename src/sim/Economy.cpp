// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Economy.h"

#include <algorithm>
#include <cmath>

namespace sim
{
	namespace
	{
		using C = ItemCat;
		constexpr int I(C a_c) { return static_cast<int>(a_c); }

		// affinity rows in ItemCat order:
		// Weapon Armor Cloth Jewel Potion Poison Ingr Food Drink Book Scroll Soul Ore Misc Tome Tool Hide
		const ShopProfile kProfiles[kShopKinds] = {
			// General Goods: a bit of everything, a lot of food, tools and ingredients
			{ 3.0f, { 0.5f, 0.5f, 0.6f, 0.4f, 0.6f, 0.2f, 0.8f, 1.0f, 0.8f, 0.7f, 0.4f, 0.5f, 0.5f, 1.0f, 0.6f, 0.9f, 0.6f }, 10, 19, 1.10f, 2500, 50 },
			// Alchemy
			{ 2.2f, { 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.8f, 1.0f, 0.0f, 0.0f, 0.0f, 0.7f, 0.7f, 0.0f, 0.0f, 0.8f, 0.0f, 0.0f }, 10, 19, 1.20f, 3000, 50 },
			// Jewelry
			{ 1.2f, { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.6f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }, 10, 19, 1.30f, 4500, 50 },
			// Clothing
			{ 2.0f, { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }, 10, 19, 1.20f, 3000, 50 },
			// Blacksmith
			{ 2.0f, { 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.9f, 0.0f, 0.0f, 0.4f, 0.3f }, 10, 19, 1.15f, 4000, 50 },
			// Tavern: food and drink, all evening
			{ 4.5f, { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }, 10, 26, 1.25f, 5000, 50 },
		};

		struct KindTraits
		{
			float purseMin, purseMax;  // gold, before the town's wealth
			float tolerance;
			int   maxItems;
			float tilt[kItemCats];     // on top of the shop's affinity
		};
		// Weapon Armor Cloth Jewel Potion Poison Ingr Food Drink Book Scroll Soul Ore Misc Tome Tool Hide
		const KindTraits kTraits[kCustomerKinds] = {
			{ 20, 160, 1.00f, 3, { 0.6f, 0.6f, 1.0f, 0.6f, 1.0f, 0.3f, 1.0f, 1.4f, 1.3f, 0.7f, 0.4f, 0.4f, 0.8f, 1.3f, 0.4f, 1.2f, 1.0f } },    // Local
			{ 40, 260, 1.10f, 3, { 0.9f, 0.9f, 1.0f, 0.8f, 1.2f, 0.5f, 0.7f, 1.3f, 1.4f, 1.0f, 0.8f, 0.6f, 0.4f, 0.8f, 0.6f, 0.8f, 0.7f } },    // Traveler
			{ 250, 1200, 1.45f, 5, { 0.6f, 0.6f, 1.5f, 1.8f, 0.8f, 0.6f, 0.4f, 0.8f, 1.0f, 1.3f, 0.8f, 0.8f, 0.2f, 0.6f, 1.0f, 0.3f, 0.4f } },  // Noble
			{ 120, 700, 1.20f, 4, { 1.6f, 1.6f, 0.5f, 0.7f, 1.7f, 1.4f, 0.8f, 0.8f, 0.9f, 0.9f, 1.5f, 1.5f, 0.6f, 0.6f, 1.5f, 0.8f, 0.9f } },   // Adventurer
			{ 60, 400, 0.90f, 3, { 0.8f, 0.6f, 0.8f, 1.2f, 1.2f, 1.2f, 1.5f, 1.0f, 0.9f, 0.6f, 0.6f, 1.0f, 0.8f, 1.0f, 0.8f, 0.9f, 1.0f } },    // Khajiit: haggle hard
			{ 80, 500, 1.05f, 4, { 1.0f, 1.0f, 0.5f, 0.4f, 0.6f, 0.3f, 0.4f, 0.9f, 1.0f, 0.4f, 0.2f, 0.3f, 2.2f, 0.8f, 0.2f, 1.8f, 1.9f } },    // Smith: raw stuff
			{ 60, 450, 1.10f, 3, { 0.3f, 0.3f, 0.8f, 0.8f, 1.5f, 1.0f, 1.9f, 0.8f, 0.8f, 1.9f, 1.6f, 1.4f, 0.2f, 0.6f, 1.8f, 0.6f, 0.4f } },    // Scholar: learning, and the makings of potions
		};

		float Uniform(std::mt19937& a_rng, float a_lo, float a_hi) { return std::uniform_real_distribution<float>(a_lo, a_hi)(a_rng); }

		float OpenAt(const ShopProfile& a_p, float a_hour)
		{
			// a closing time past midnight: the small hours count as the evening before
			float h = std::fmod(a_hour, 24.0f);
			if (h < 0) {
				h += 24.0f;
			}
			if (a_p.closeHour > 24 && h < static_cast<float>(a_p.closeHour - 24)) {
				h += 24.0f;
			}
			if (h < a_p.openHour || h >= a_p.closeHour) {
				return 0.0f;
			}
			// busiest in the middle of the day (or the evening, for a tavern)
			const float mid = (a_p.openHour + a_p.closeHour) * 0.5f + (a_p.closeHour > 24 ? 2.0f : 0.0f);
			const float span = (a_p.closeHour - a_p.openHour) * 0.5f;
			const float d = std::clamp(std::fabs(h - mid) / (std::max)(span, 1.0f), 0.0f, 1.0f);
			return 1.25f - 0.6f * d * d;
		}
	}

	const char* KindName(ShopKind a_k)
	{
		static const char* names[kShopKinds] = { LANG_N("General Goods"), LANG_N("Alchemy"), LANG_N("Jewelry"), LANG_N("Clothing"), LANG_N("Blacksmith"), LANG_N("Tavern") };
		const int i = static_cast<int>(a_k);
		return i >= 0 && i < kShopKinds ? names[i] : LANG_N("Shop");
	}

	bool Sells(ShopKind a_k, ItemCat a_c)
	{
		using C = ItemCat;
		switch (a_k) {
		case ShopKind::Blacksmith:
			return a_c == C::Weapon || a_c == C::Armor || a_c == C::OreIngot || a_c == C::Tool || a_c == C::Hide;
		case ShopKind::Alchemy:
			return a_c == C::Potion || a_c == C::Poison || a_c == C::Ingredient || a_c == C::SpellTome || a_c == C::Scroll || a_c == C::SoulGem;
		case ShopKind::Jewelry:
			return a_c == C::Jewelry || a_c == C::Book;
		case ShopKind::Clothing:
			return a_c == C::Clothing;
		case ShopKind::Tavern:
			return a_c == C::Food || a_c == C::Drink;
		default:
			return true;  // a general store
		}
	}

	const char* TradeName(ShopKind a_k)
	{
		switch (a_k) {
		case ShopKind::Blacksmith:
			return LANG_N("arms, armour, ore, tools, hides and leather");
		case ShopKind::Alchemy:
			return LANG_N("potions, poisons, ingredients, spell tomes, scrolls and soul gems");
		case ShopKind::Jewelry:
			return LANG_N("jewellery, gems and books");
		case ShopKind::Clothing:
			return LANG_N("clothes");
		case ShopKind::Tavern:
			return LANG_N("food and drink");
		default:
			return LANG_N("anything");
		}
	}

	const char* CatName(ItemCat a_c)
	{
		static const char* names[kItemCats] = { LANG_N("Weapons"), LANG_N("Armor"), LANG_N("Clothing"), LANG_N("Jewelry"), LANG_N("Potions"), LANG_N("Poisons"), LANG_N("Ingredients"), LANG_N("Food"),
			LANG_N("Drink"), LANG_N("Books"), LANG_N("Scrolls"), LANG_N("Soul Gems"), LANG_N("Ore and Ingots"), LANG_N("Miscellaneous"), LANG_N("Spell Tomes"), LANG_N("Tools"), LANG_N("Hides and Leather") };
		const int i = static_cast<int>(a_c);
		return i >= 0 && i < kItemCats ? names[i] : LANG_N("Goods");
	}

	const char* CustomerName(CustomerKind a_k)
	{
		static const char* names[kCustomerKinds] = { LANG_N("Local"), LANG_N("Traveler"), LANG_N("Noble"), LANG_N("Adventurer"), LANG_N("Khajiit trader"), LANG_N("Smith"), LANG_N("Scholar") };
		const int i = static_cast<int>(a_k);
		return i >= 0 && i < kCustomerKinds ? names[i] : LANG_N("Customer");
	}

	const ShopProfile& Profile(ShopKind a_k)
	{
		const int i = std::clamp(static_cast<int>(a_k), 0, kShopKinds - 1);
		return kProfiles[i];
	}

	float ClampRep(float a_rep) { return std::clamp(a_rep, 0.0f, 100.0f); }

	int PriceOf(int a_value, float a_markup)
	{
		const double p = std::round(static_cast<double>((std::max)(a_value, 0)) * (std::max)(a_markup, 0.0f));
		return (std::max)(1, static_cast<int>(p));
	}

	float PriceAppeal(const ShopState& a_shop)
	{
		const float fair = Profile(a_shop.kind).suggestedMarkup;
		const float r = a_shop.markup / fair;  // 1 = fair
		if (r <= 1.0f) {
			return 1.0f + (1.0f - r) * 1.2f;  // cheap: up to 2.2x at give-away prices
		}
		return std::exp(-(r - 1.0f) * 2.2f);  // dear: falls off fast (1.5x fair -> ~0.33)
	}

	float Variety(ShopKind a_kind, const std::vector<StockItem>& a_stock)
	{
		const auto& p = Profile(a_kind);
		float want = 0.0f, have = 0.0f;
		bool  seen[kItemCats]{};
		for (const auto& s : a_stock) {
			if (s.count > 0) {
				seen[static_cast<int>(s.cat)] = true;
			}
		}
		for (int c = 0; c < kItemCats; ++c) {
			want += p.affinity[c];
			if (seen[c]) {
				have += p.affinity[c];
			}
		}
		return want > 0.0f ? have / want : 0.0f;
	}

	bool InHours(ShopKind a_k, float a_hour) { return OpenAt(Profile(a_k), a_hour) > 0.0f; }

	bool Unknown(const ShopState& a_shop) { return a_shop.flyers && ClampRep(a_shop.reputation) < kKnownRep; }

	float ArrivalsPerHour(const ShopState& a_shop, const std::vector<StockItem>& a_stock, float a_hour)
	{
		if (!a_shop.open) {
			return 0.0f;
		}
		const auto& p = Profile(a_shop.kind);
		const float time = OpenAt(p, a_hour);
		if (time <= 0.0f) {
			return 0.0f;
		}
		int total = 0;
		for (const auto& s : a_stock) {
			total += (std::max)(0, s.count);
		}
		if (total == 0) {
			return 0.0f;  // nothing on the shelves: nobody stops
		}
		const float rep = 0.35f + 1.3f * ClampRep(a_shop.reputation) / 100.0f;  // 0.35 .. 1.65
		const float variety = 0.4f + 0.6f * Variety(a_shop.kind, a_stock);
		const float fullness = (std::min)(1.0f, 0.5f + total / 60.0f);
		const float price = std::sqrt(PriceAppeal(a_shop));  // the price is half word of mouth, half what's in the window
		const float staff = 1.0f + 0.35f * std::clamp(a_shop.staff, 0, 2);
		return p.trafficPerHour * time * rep * variety * fullness * price * std::clamp(a_shop.wealth, 0.4f, 1.6f) * staff * std::clamp(a_shop.word, 1.0f, 1.6f);
	}

	float KindAppeal(const ShopState& a_shop, CustomerKind a_kind)
	{
		const float rep = ClampRep(a_shop.reputation) / 100.0f;
		const auto  k = a_shop.kind;
		switch (a_kind) {
		case CustomerKind::Noble:  // (richer towns and better shops draw nobles)
			return (0.6f + 0.8f * rep * a_shop.wealth) * (k == ShopKind::Jewelry || k == ShopKind::Clothing ? 2.0f : 1.0f);
		case CustomerKind::Adventurer:
			return (0.8f + 0.5f * rep) * (k == ShopKind::Blacksmith || k == ShopKind::Alchemy ? 1.8f : 1.0f);
		case CustomerKind::Smith:
			return k == ShopKind::Blacksmith ? 3.0f : k == ShopKind::GeneralGoods ? 1.5f : k == ShopKind::Jewelry ? 0.4f : 0.7f;
		case CustomerKind::Scholar:
			return k == ShopKind::Alchemy ? 2.5f : k == ShopKind::Jewelry ? 1.5f : k == ShopKind::Blacksmith ? 0.4f : 0.9f;
		case CustomerKind::Local:
			return k == ShopKind::Tavern || k == ShopKind::GeneralGoods ? 1.2f : 1.0f;
		default:
			return 1.0f;
		}
	}

	CustomerKind RollKind(const ShopState& a_shop, std::mt19937& a_rng)
	{
		// how many of each there are about (most are townsfolk), x how drawn they are to this shop
		const float n[kCustomerKinds] = { 5.0f, 2.5f, 0.5f, 1.4f, 0.5f, 0.6f, 0.6f };
		float       w[kCustomerKinds];
		for (int i = 0; i < kCustomerKinds; ++i) {
			w[i] = n[i] * KindAppeal(a_shop, static_cast<CustomerKind>(i));
		}
		std::discrete_distribution<int> d(std::begin(w), std::end(w));
		return static_cast<CustomerKind>(d(a_rng));
	}

	Customer MakeCustomer(const ShopState& a_shop, CustomerKind a_kind, std::mt19937& a_rng)
	{
		const auto& t = kTraits[static_cast<int>(a_kind)];
		const auto& p = Profile(a_shop.kind);
		Customer c;
		c.kind = a_kind;
		c.purse = static_cast<int>(Uniform(a_rng, t.purseMin, t.purseMax) * std::clamp(a_shop.wealth, 0.4f, 1.6f));
		// (a shop with a name draws those with the coin to spend: x1 unknown, up to x1.75 at the top of its reputation)
		c.purse = static_cast<int>(static_cast<float>(c.purse) * (1.0f + 0.75f * ClampRep(a_shop.reputation) / 100.0f));
		// (to the smith's for arms and armour: come with the coin for them. With an ordinary purse, 20 to 260 for most,
		// nearly everything on the smith's shelves was beyond them: they looked, bought nothing, and ordered)
		if (a_shop.kind == ShopKind::Blacksmith) {
			c.purse *= 3;
		}
		c.tolerance = t.tolerance * Uniform(a_rng, 0.9f, 1.1f);
		c.maxItems = 1 + static_cast<int>(a_rng() % static_cast<unsigned>(t.maxItems));
		for (int k = 0; k < kItemCats; ++k) {
			c.want[k] = p.affinity[k] * t.tilt[k] * Uniform(a_rng, 0.5f, 1.5f);
		}
		return c;
	}

	float BuyChance(const ShopState& a_shop, const Customer& a_c, const StockItem& a_item)
	{
		if (a_item.count <= 0) {
			return 0.0f;
		}
		const int price = PriceOf(a_item.value, a_shop.markup);
		if (price > a_c.purse) {
			return 0.0f;
		}
		const float want = a_c.want[static_cast<int>(a_item.cat)];
		if (want <= 0.0f) {
			return 0.0f;
		}
		// over what they think is fair (the town's price x their own tolerance): quickly no
		const float fair = Profile(a_shop.kind).suggestedMarkup * a_c.tolerance;
		const float over = a_shop.markup / fair;
		float price_ok = over <= 1.0f ? 1.0f + (1.0f - over) * 0.5f : std::exp(-(over - 1.0f) * 3.0f);
		// dear things for a thin purse: less likely
		const float share = static_cast<float>(price) / static_cast<float>((std::max)(a_c.purse, 1));
		const float afford = 1.0f - 0.6f * std::clamp(share, 0.0f, 1.0f);
		const float rep = 0.7f + 0.6f * ClampRep(a_shop.reputation) / 100.0f;
		return std::clamp(0.35f * want * price_ok * afford * rep, 0.0f, 0.95f);
	}

	std::vector<Sale> Visit(const ShopState& a_shop, Customer a_c, std::vector<StockItem>& a_stock, std::mt19937& a_rng, float& a_repDelta)
	{
		std::vector<Sale> out;
		if (a_stock.empty()) {
			a_repDelta -= 0.2f;
			return out;
		}
		// they look over a handful of things (more in a small shop's worth of stock), in no order
		std::vector<std::size_t> order(a_stock.size());
		for (std::size_t i = 0; i < order.size(); ++i) {
			order[i] = i;
		}
		std::shuffle(order.begin(), order.end(), a_rng);
		const std::size_t looks = (std::min)(order.size(), static_cast<std::size_t>(6 + a_rng() % 6));
		int bought = 0;
		for (std::size_t n = 0; n < looks && bought < a_c.maxItems; ++n) {
			auto& item = a_stock[order[n]];
			if (Uniform(a_rng, 0.0f, 1.0f) >= BuyChance(a_shop, a_c, item)) {
				continue;
			}
			const int price = PriceOf(item.value, a_shop.markup);
			// cheap things (food, ingredients) go by the handful
			int want = 1;
			if (item.cat == ItemCat::Food || item.cat == ItemCat::Drink || item.cat == ItemCat::Ingredient || item.cat == ItemCat::OreIngot) {
				want = 1 + static_cast<int>(a_rng() % 3);
			}
			const int n_take = (std::min)({ want, item.count, a_c.purse / (std::max)(price, 1) });
			if (n_take <= 0) {
				continue;
			}
			item.count -= n_take;
			a_c.purse -= n_take * price;
			out.push_back({ item.key, n_take, n_take * price, a_c.kind });
			++bought;
		}
		// word of mouth: a fair deal helps, walking out empty-handed hurts a little, gouging hurts more
		const float appeal = PriceAppeal(a_shop);
		if (bought > 0) {
			a_repDelta += 0.25f * (std::min)(appeal, 1.5f);
		} else {
			a_repDelta -= appeal < 0.6f ? 0.35f : 0.08f;
		}
		a_stock.erase(std::remove_if(a_stock.begin(), a_stock.end(), [](const StockItem& s) { return s.count <= 0; }), a_stock.end());
		return out;
	}

	AwayResult SimulateAway(const ShopState& a_shop, std::vector<StockItem>& a_stock, double a_fromHours, double a_toHours, std::mt19937& a_rng)
	{
		AwayResult r;
		if (a_toHours <= a_fromHours) {
			return r;
		}
		// at most 30 days at a time (a long absence still empties the shelves, it just stops counting)
		const double from = (std::max)(a_fromHours, a_toHours - 24.0 * 30.0);
		ShopState    shop = a_shop;
		const auto&  prof = Profile(a_shop.kind);
		r.upkeep = prof.upkeepPerDay * static_cast<int>(std::floor(a_toHours / 24.0) - std::floor(a_fromHours / 24.0));
		// hour by hour: Poisson arrivals at that hour's rate
		for (double t = std::floor(from); t < a_toHours; t += 1.0) {
			const double lo = (std::max)(t, from), hi = (std::min)(t + 1.0, a_toHours);
			if (hi <= lo) {
				continue;
			}
			float rate = ArrivalsPerHour(shop, a_stock, static_cast<float>(std::fmod(lo, 24.0))) * static_cast<float>(hi - lo);
			if (rate > 0.0f && Unknown(shop)) {
				// unknown: the word's share of the trade (flyers out: word over 1), and a walk-in a day (open about half of it)
				rate = rate * std::clamp((shop.word - 1.0f) / 0.3f, 0.0f, 1.0f) + static_cast<float>(hi - lo) / 12.0f;
			}
			if (rate <= 0.0f) {
				continue;
			}
			const int n = std::poisson_distribution<int>(rate)(a_rng);
			for (int k = 0; k < n && !a_stock.empty(); ++k) {
				float d = 0.0f;
				auto  c = MakeCustomer(shop, RollKind(shop, a_rng), a_rng);
				auto  sales = Visit(shop, c, a_stock, a_rng, d);
				shop.reputation = ClampRep(shop.reputation + d);
				r.repDelta += d;
				++r.visitors;
				for (const auto& s : sales) {
					r.gold += s.gold;
					r.sales.push_back(s);
				}
			}
		}
		return r;
	}
}
