// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// What's in a shelf (a container) is shown on it: copies of the items laid out on its boards, side by side, found by
// sampling the furniture's own collision from above on a grid (so any mesh works: shelves, tables, round tables), and
// packed where they fit whole: turned lengthways, tall thin things laid down, flat things (ingots, books) stacked, a
// few of small things; what doesn't fit isn't shown. The copies can't be picked up or knocked off; activating the
// furniture opens its inventory, and whatever changes its contents lays it out again (only what changed).
namespace Display
{
	// Off: goods are put out by hand (Goods.h); the chests, shelves and cases are storage, and nothing is laid out on
	// them by itself (copies left from older saves are taken away as their rooms load)
	inline constexpr bool kLayout = false;

	void Refresh(RE::TESObjectREFR* a_shelf);  // lay it out again (after its contents changed)
	void Clear(RE::FormID a_shelf);           // take its copies away
	void RefreshCell(RE::TESObjectCELL* a_cell);  // every shelf of ours in it (on arriving)
	bool IsCopy(const RE::TESObjectREFR* a_ref, RE::FormID* a_shelf = nullptr);
	bool HasLid(const RE::TESObjectREFR* a_ref);  // a glass display case (its lid opens; goods go inside, under it)
	void Install();                           // (kDataLoaded) shelves laid out again whenever their contents change
	void Tick(float a_dt);                    // settle new copies (their physics, once their 3D is in); changed shelves

	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // the 'DISP' record  // old copies removed; laid out again when the cell loads
	void Revert();
}
