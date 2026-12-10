// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

namespace Shops
{
	struct Shop;
}

// A shop's flyers (Config flyers): each kind of shop has a note of its own (EspIds::kFlyerOf; one shop of each kind),
// printed at the ledger, named for the shop as it's called now ("Flyer: The Gilded Ladle") and reading as that shop's
// own (its name, trade, hours and where it is, written when it's opened). Talk to someone with one on you and there's
// a line, "Give a flyer": one's taken from your pack, they hum over it, and know of the shop; the town they're in hears
// of it too (Shops::Reach). The old single note (EspIds::kFlyer, named on its stack) is still read and given.
namespace Flyers
{
	void Install();      // kDataLoaded: the note's text, and the line said
	void GameLoaded();   // a game loaded or begun: the line's quest running
	void Tick(float a_dt);  // each shop's flyer named as the shop's called now

	// printed from your purse (Config flyerPrice each) into your pack; false and why if you can't
	bool        Print(Shops::Shop& a_shop, int a_count, std::string& a_why);
	int         InPack(const Shops::Shop& a_shop);  // that shop's flyers on you
	std::string NameFor(const Shops::Shop& a_shop);  // "Flyer: <shop>"
	inline constexpr int kMaxInPack = 50;            // printed at most up to so many on you

	// the town or place someone in that location is in, as flyers reach it: the first town, city or settlement up from
	// it (an inn's room is its town); out in the wilds, the place itself (never a whole hold)
	RE::BGSLocation* TownOf(RE::BGSLocation* a_loc);
}
