// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// What furniture costs to build, as Hearthfire's does (Settings: Materials): sawn logs and nails for wood, iron
// ingots for metal, quarried stone, clay, glass, linen and leather, hinges, locks and iron fittings, more for bigger
// pieces. Worked out from each piece's kind, name, model and size. Taken from your pack as a piece is put down (not
// as one is moved); given back as one is put away. Natural things (trees, rocks, plants, bones) and small clutter
// cost nothing.
namespace Materials
{
	struct Need
	{
		RE::TESBoundObject* item = nullptr;
		int                 count = 0;
	};

	bool              On();                         // Settings: Materials
	std::vector<Need> CostOf(int a_catalog);        // (nothing: free)
	int               Have(const RE::TESBoundObject* a_item);  // in your pack
	bool              CanAfford(int a_catalog, std::string* a_why = nullptr);
	bool              Take(int a_catalog);          // out of your pack (false: short, nothing taken)
	void              GiveBack(int a_catalog);      // into your pack
	int               CatalogOf(const RE::TESObjectREFR* a_ref);  // the catalog piece it is (-1: none)
	std::string       Describe(const std::vector<Need>& a_cost);  // "2 Sawn Log, 4 Nails"
}
