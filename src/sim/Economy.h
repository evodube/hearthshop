// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The shop's economy as plain C++ (no game types), so it can be tested on its own: who comes in, what they want, what
// they'll pay, and what happens to the shelves while the player is away. The plugin feeds it the shelves' contents and
// applies what it decides (takes the items off the shelves, puts the gold in the till).

#include <cstdint>
#include <random>
#include <string>
#include <vector>

// Marks a name shown to the player, for tools/lang_extract.py (translated where it's shown, with Lang::T). Does nothing
#ifndef LANG_N
#define LANG_N(a_s) a_s
#endif

namespace sim
{
	enum class ShopKind : std::uint8_t
	{
		GeneralGoods,
		Alchemy,
		Jewelry,
		Clothing,
		Blacksmith,
		Tavern,
		Count
	};
	inline constexpr int kShopKinds = static_cast<int>(ShopKind::Count);
	const char* KindName(ShopKind a_k);

	enum class ItemCat : std::uint8_t
	{
		Weapon,
		Armor,
		Clothing,
		Jewelry,
		Potion,
		Poison,
		Ingredient,
		Food,
		Drink,
		Book,
		Scroll,
		SoulGem,
		OreIngot,
		Misc,
		SpellTome,  // a book that teaches a spell
		Tool,       // a pick, a hammer, tongs (the game's tool vendors' keyword)
		Hide,       // pelts, hides, leather and strips
		Count
	};
	inline constexpr int kItemCats = static_cast<int>(ItemCat::Count);
	const char* CatName(ItemCat a_c);
	// What a shop deals in: a smithy arms and armour (and ore), an apothecary potions, poisons and ingredients, a
	// jeweller jewellery and gems, a clothier clothes, a tavern food and drink; a general store anything
	bool        Sells(ShopKind a_k, ItemCat a_c);
	const char* TradeName(ShopKind a_k);  // "arms and armour", ...

	enum class CustomerKind : std::uint8_t
	{
		Local,
		Traveler,
		Noble,
		Adventurer,
		Khajiit,
		Smith,    // blacksmiths, miners, fletchers: ore and ingots, hides, tools
		Scholar,  // apothecaries, court wizards, priests, bards: ingredients, potions, books, tomes
		Count
	};
	inline constexpr int kCustomerKinds = static_cast<int>(CustomerKind::Count);
	const char* CustomerName(CustomerKind a_k);

	// How a kind of shop does business
	struct ShopProfile
	{
		float trafficPerHour;           // customers an hour at reputation 50, fair prices, a full shop
		float affinity[kItemCats];      // how much its customers came for each kind of thing (0 = never buy it here)
		int   openHour, closeHour;      // when people come (close may be past 24)
		float suggestedMarkup;          // what the town would call a fair price, x the item's value
		int   price;                    // what it costs to set up
		int   upkeepPerDay;             // rent, candles, the tax man
	};
	const ShopProfile& Profile(ShopKind a_k);

	// What's on the shelves, as the economy sees it
	struct StockItem
	{
		std::uint32_t key = 0;   // the plugin's own key for the stack (which shelf, which form)
		ItemCat       cat = ItemCat::Misc;
		int           value = 0;  // the game's base value, one of them
		int           count = 0;
	};

	struct Customer
	{
		CustomerKind kind = CustomerKind::Local;
		int          purse = 0;            // gold they came with
		float        tolerance = 1.0f;     // how far over a fair price they'll still go
		float        want[kItemCats]{};    // what they're after
		int          maxItems = 1;
	};

	struct Sale
	{
		std::uint32_t key = 0;
		int           count = 0;
		int           gold = 0;  // what they paid, all of them together
		CustomerKind  who = CustomerKind::Local;
	};

	struct ShopState
	{
		ShopKind kind = ShopKind::GeneralGoods;
		float    markup = 1.0f;       // the player's price, x the item's value
		float    reputation = 0.0f;   // 0..100 (a new shop: unknown)
		float    wealth = 1.0f;       // the town: 0.6 poor (Winterhold) .. 1.4 rich (Solitude)
		bool     open = false;
		int      staff = 0;           // hired hands (0..2): more trade (they serve while you're away, keep it stocked)
		float    word = 1.0f;         // word of mouth (flyers handed out round the land): 1 .. 1.6, x the trade
		bool     flyers = true;       // flyers in the game (Config): an unknown shop's trade is theirs (Unknown below)
	};
	// Under this reputation a shop is "Unknown": only those the word reached (flyers) come, and a walk-in a day besides,
	// until its name is made (with flyers off, as any shop)
	inline constexpr float kKnownRep = 15.0f;
	bool Unknown(const ShopState& a_shop);
	// Within its hours (the profile's open to close, at this hour of the day)
	bool InHours(ShopKind a_k, float a_hour);

	// A fair price for one, at a markup (never under 1 gold)
	int PriceOf(int a_value, float a_markup);

	// How keen the town is on the prices: 1 at the suggested markup, more if cheaper, less (down to ~0) if dearer
	float PriceAppeal(const ShopState& a_shop);

	// How many kinds of thing it sells that its customers want, 0..1
	float Variety(ShopKind a_kind, const std::vector<StockItem>& a_stock);

	// Customers an hour, at a time of day (0..24); 0 when closed
	float ArrivalsPerHour(const ShopState& a_shop, const std::vector<StockItem>& a_stock, float a_hour);

	CustomerKind RollKind(const ShopState& a_shop, std::mt19937& a_rng);  // (someone whose kind can't be told: by chance)
	// How much this kind of customer is drawn to this shop (1: no more than any; nobles to a jeweller's, smiths to a
	// smithy, more): who comes in is weighed by it
	float        KindAppeal(const ShopState& a_shop, CustomerKind a_kind);
	Customer     MakeCustomer(const ShopState& a_shop, CustomerKind a_kind, std::mt19937& a_rng);

	// The chance this customer buys one of these, if they look at it
	float BuyChance(const ShopState& a_shop, const Customer& a_c, const StockItem& a_item);

	// One visit: what they buy (taken out of a_stock). Every visit nudges the reputation (a_repDelta).
	std::vector<Sale> Visit(const ShopState& a_shop, Customer a_c, std::vector<StockItem>& a_stock, std::mt19937& a_rng, float& a_repDelta);

	// The hours the player was away, from game time a_fromHours to a_toHours (hours since the game began): every
	// customer who'd have come in, in order. Upkeep is charged for every whole day.
	struct AwayResult
	{
		std::vector<Sale> sales;
		int               visitors = 0;
		int               gold = 0;
		int               upkeep = 0;
		float             repDelta = 0.0f;
	};
	AwayResult SimulateAway(const ShopState& a_shop, std::vector<StockItem>& a_stock, double a_fromHours, double a_toHours, std::mt19937& a_rng);

	float ClampRep(float a_rep);
}
