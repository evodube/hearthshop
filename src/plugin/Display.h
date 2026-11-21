// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// What's in a shelf (a container) is shown on it: copies of the items laid out on its boards, side by side, found by
// sampling the shelf's own collision from above (so any shelf mesh works). The copies can't be picked up or knocked
// off; activating the shelf opens its inventory, and closing it lays the shelf out again.
namespace Display
{
	void Refresh(RE::TESObjectREFR* a_shelf);  // lay it out again (after its contents changed)
	void Clear(RE::FormID a_shelf);           // take its copies away
	void RefreshCell(RE::TESObjectCELL* a_cell);  // every shelf of ours in it (on arriving)
	bool IsCopy(const RE::TESObjectREFR* a_ref, RE::FormID* a_shelf = nullptr);
	void Tick();                              // settle new copies (their physics, once their 3D is in)

	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // the 'DISP' record  // old copies removed; laid out again when the cell loads
	void Revert();
}
