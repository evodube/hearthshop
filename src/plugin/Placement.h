// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "../sim/Economy.h"

// Putting things down: a preview of the thing follows where you look (on the ground in front of you), the mouse wheel
// or the arrow keys turn it, left-click puts it down, right-click cancels. Used for buying a shop or a stall, and for
// arranging the furniture (edit mode: add a piece from the catalog, move the one you look at, take it away).
namespace Placement
{
	enum class Purpose
	{
		Building,   // a shop front or a stall, being bought
		Furniture,  // a new piece from the catalog
		Move        // a piece already there, picked up
	};

	bool Begin(Purpose a_purpose, RE::TESBoundObject* a_base, sim::ShopKind a_kind, int a_catalog = -1, RE::FormID a_moving = 0);
	bool Active();
	void Cancel();

	// Edit mode: inside your shop (or at your stall), arranging it
	bool Editing();
	void SetEditing(bool a_on);
	int  Category();      // the catalog's category in the edit panel
	int  Choice();        // and the piece picked in it
	std::vector<int> InCategory(int a_cat);  // catalog indices
	RE::TESObjectREFR* LookedAt();          // the piece of ours under the crosshair, in edit mode
	std::string        Hint();              // what the keys do right now
	bool               LayoutBlocked();     // the last check found no way from the door to the counter

	void Tick(float a_dt);
	void OnKey(int a_scan);          // gameplay keys (edit mode, placing)
	void OnMouse(int a_button);      // 0 left, 1 right
	void OnWheel(float a_dir);
}
