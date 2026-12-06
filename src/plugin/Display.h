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

	// A board of a shelf, table or case where a point on it is: its height, and how far it runs either way from there
	// (in the furniture's own frame: x along it, y front to back, from its origin)
	struct Board
	{
		RE::FormID   shelf = 0;
		RE::NiPoint3 origin;
		float        yaw = 0.0f;
		float        z = 0.0f;          // world height of its top
		float        lx = 0.0f, ly = 0.0f;  // the point, in the furniture's frame
		float        x0 = 0.0f, x1 = 0.0f;  // the board's run along it, through the point
		float        y0 = 0.0f, y1 = 0.0f;  // its depth at the point
		RE::NiPoint3 ToWorld(float a_lx, float a_ly, float a_z) const
		{
			const float s = std::sin(yaw), c = std::cos(yaw);
			return RE::NiPoint3(origin.x + a_lx * c + a_ly * s, origin.y - a_lx * s + a_ly * c, a_z);
		}
		void ToLocal(const RE::NiPoint3& a_p, float& a_lx, float& a_ly) const
		{
			const float s = std::sin(yaw), c = std::cos(yaw), dx = a_p.x - origin.x, dy = a_p.y - origin.y;
			a_lx = dx * c - dy * s;
			a_ly = dx * s + dy * c;
		}
	};
	bool BoardAt(RE::TESObjectREFR* a_shelf, const RE::NiPoint3& a_point, Board& a_out);

	void Refresh(RE::TESObjectREFR* a_shelf);  // lay it out again (after its contents changed)
	void Clear(RE::FormID a_shelf);           // take its copies away
	void RefreshCell(RE::TESObjectCELL* a_cell);  // every shelf of ours in it (on arriving)
	bool IsCopy(const RE::TESObjectREFR* a_ref, RE::FormID* a_shelf = nullptr);
	bool HasLid(const RE::TESObjectREFR* a_ref);  // a glass display case (its lid opens; goods go inside, under it)
	// its lid up, or down again (it has no inventory: just the lid); by you (the Activate key) or a customer browsing it
	bool ToggleLid(RE::TESObjectREFR* a_case, bool a_byYou = true);
	bool IsLidOpen(const RE::TESObjectREFR* a_case);
	bool LidUpForCustomer(const RE::TESObjectREFR* a_case);  // up because a customer put it up (you've not touched it since)
	bool LidShutByYouLately(const RE::TESObjectREFR* a_case);  // you put it down in the last 15 s: customers leave it down
	void KeepLids();  // each frame: a lid that's up, its 3D loaded again (shown closed), put up again
	void Install();                           // (kDataLoaded) shelves laid out again whenever their contents change
	void Tick(float a_dt);                    // settle new copies (their physics, once their 3D is in); changed shelves

	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // the 'DISP' record  // old copies removed; laid out again when the cell loads
	void Revert();
}
