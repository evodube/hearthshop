// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "Shops.h"

// Goods put out for sale by hand. What's in the shop's chests, shelves and cases is its storage; from the workshop
// bar's Goods you take one thing at a time out of it and set it down exactly where you want: on a table, a shelf, in a
// case. It stands still there (it can't be knocked over) and it's what customers buy: sold, it's gone, and a hired
// hand puts another of the same in its place if there's one in storage. Take it back with the bar (back into storage)
// or just pick it up.
namespace Goods
{
	struct Kind
	{
		RE::TESBoundObject* item = nullptr;
		int                 count = 0;
	};

	std::vector<RE::TESObjectREFR*> Storage(const Shops::Shop& a_shop);           // the Shop Chest(s); none yet: every container
	bool                            IsShopChest(const RE::TESObjectREFR* a_ref);  // the Shop Chest: where goods come from
	bool                            HasShopChest(const Shops::Shop& a_shop);
	std::vector<Kind>               InStorage(const Shops::Shop& a_shop);         // what it deals in, in them, by kind
	bool                            IsGood(const RE::TESObjectREFR* a_ref, Shops::Shop** a_shop = nullptr);

	// put one out: taken from storage (the very thing: its enchantment, its tempering) and set down here
	RE::TESObjectREFR* PutOut(Shops::Shop& a_shop, RE::TESBoundObject* a_item, const RE::NiPoint3& a_pos, float a_yaw, float a_tilt = 0.0f, float a_roll = 0.0f);
	void               Placed(Shops::Shop& a_shop, RE::TESObjectREFR* a_ref);    // (moved: where it stands now)
	// how the preview was drawn as it was put down (its 3D's turn, and its first shape's): the next PutOut's good is
	// made to look just so once its 3D is in
	void               PreviewLook(RE::NiAVObject* a_previewRoot);
	void               Activated(RE::FormID a_base);  // (you activated something of this base: picked up, if it comes into your pack)
	bool               PutAway(Shops::Shop& a_shop, RE::FormID a_ref, bool a_toYou = false);  // back into storage (or your pack)
	int                PickUp(Shops::Shop& a_shop, RE::TESBoundObject* a_item, int a_count);  // off the shelves into the Shop Chest: how many
	void               Taken(RE::FormID a_from, RE::FormID a_ref, RE::FormID a_item, int a_count);  // you took it from the shop (not its chest): into the chest
	void               ExpectTaken(RE::FormID a_item, int a_count);  // (Hearthshop's own handing you a thing: not taken back)
	void               TickTaken(float a_dt);
	void               Sold(Shops::Shop& a_shop, RE::FormID a_ref);              // gone; its place kept for restocking
	int                FillGaps(Shops::Shop& a_shop, int a_most);                // where things sold: more of the same, from storage
	RE::TESObjectREFR* GapToFill(const Shops::Shop& a_shop, RE::TESObjectREFR** a_from);  // (a hand's walk: from, then to)

	void Hold(RE::TESObjectREFR* a_ref);  // standing still (keyframed), once its 3D is in
	void InHand(RE::TESObjectREFR* a_ref);  // just put out, and in your hands to place: not held where it was dropped
	void Describe(RE::TESObjectREFR* a_ref, const char* a_when);  // (the log: where it stands, its size, its bottom against what's under it)
	void Tick(float a_dt);                // goods held still as they load; ones picked up forgotten; a hand restocks on arrival
	void Loaded();                        // a game was loaded: every good put back and held again as its 3D comes in
}
