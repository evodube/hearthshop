// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "../sim/Economy.h"

// Putting things down: a preview of the thing follows where you look (on the ground in front of you), the mouse wheel
// or the arrow keys turn it, left-click puts it down, right-click (or the ledger key) cancels. Used for buying a shop,
// and for furnishing it from the ledger: a new piece from the catalog, or one already there picked up to move.
namespace Placement
{
	enum class Purpose
	{
		Building,   // a shop front, being bought
		Furniture,  // a new piece from the catalog
		Move,       // a piece already there, picked up
		MoveShop,   // a shop's building, picked up (its door follows)
		Good        // a thing from the shop's storage, put out for sale
	};

	bool Begin(Purpose a_purpose, RE::TESBoundObject* a_base, sim::ShopKind a_kind, int a_catalog = -1, RE::FormID a_moving = 0);
	bool Active();
	void Cancel();

	// Furnishing, from the ledger's Furnish page (inside your shop, or in its yard)
	bool                     CanFurnish(std::string* a_why = nullptr);
	std::vector<int>         InCategory(int a_cat);            // catalog indices
	RE::TESBoundObject*      CatalogBase(int a_index);
	bool                     PlaceNew(int a_catalog);          // a new piece from the catalog
	bool                     PlaceGood(RE::TESBoundObject* a_item);  // one of these from the shop's storage, put out for sale
	bool                     MovePiece(RE::FormID a_ref);      // pick up a placed piece
	bool                     MoveShop(int a_shopId);           // pick up a shop (outdoors, within sight of it)
	void                     RemovePiece(RE::FormID a_ref);    // take it away (what's on it goes in your pack)
	RE::FormID               LookedAtWhenOpened();             // the piece under the crosshair when the ledger opened
	void                     NoteLookedAt();                   // (called as the ledger opens)
	std::vector<std::pair<std::string, std::string>> Keys();     // the keys while something is being placed (key, what it does)
	bool                     LayoutBlocked();                  // the last check found no way from the door to the counter
	RE::FormID               HeldRef();                        // the piece in hand being placed (0: none)
	// a good's lowest point as it's drawn now (world z), and how it was found (a_exact: by its model's own points)
	bool                     LowestNow(RE::TESObjectREFR* a_ref, float& a_z, std::string& a_how, bool* a_exact = nullptr);
	// how a good comes to hand the first time: its flips (soul gems on their side, cooked venison on its side, ...)
	void                     GoodRest(const RE::TESBoundObject* a_base, float& a_tilt, float& a_roll);
	// How a catalog piece (furniture, a decoration) is pictured by Hearthshop's own drawing, which looks at its +Y
	// side: stood up as it first comes to hand (a_tilt, a_roll: the Solitude barred door's model lies flat) and turned
	// about the vertical (a_turn, radians) so its front faces that way (a wall shield faces along X). False for
	// anything else (goods: Phantasm's, as the inventory shows them)
	bool                     PicturePose(const RE::TESBoundObject* a_base, float& a_tilt, float& a_roll, float& a_turn);
	// a catalog piece in the Tables group (browsed from any long side, not one front)
	bool                     IsTablePiece(const RE::TESBoundObject* a_base);

	void Tick(float a_dt);
	void OnKey(int a_scan);          // gameplay keys while placing
	void OnMouse(int a_button);      // 0 left, 1 right
	void OnWheel(float a_dir);
	void Nudge(float a_dir);  // further (+) or nearer (-): a step (a controller's triggers)
}
