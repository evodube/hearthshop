// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The workshop bar: furnishing your shop from a strip of cards along the bottom of the screen while the game plays on
// (as Fallout 4's workshop). Left / Right pick, Up opens a group or takes out the piece picked (to place it as ever:
// click to put it down), Down goes back. Aimed at a piece already there: the activate key picks it up, Delete puts it
// away (twice), Enter dresses a mannequin.
namespace Workshop
{
	inline constexpr int kGoods = -1;  // the Goods group: things from the shop's storage, to put out for sale

	struct View
	{
		bool                    open = false;
		int                     level = 0;    // 0 the groups, 1 the pieces in one (Goods: the kinds of thing), 2 Goods' things of a kind
		int                     group = 0;    // index into groups
		int                     piece = 0;    // index into pieces
		std::vector<int>        groups;       // EspIds::Cat values with something in them; kGoods first (what's in storage)
		std::vector<std::pair<RE::TESBoundObject*, int>> goods;  // Goods' things of the kind picked: in storage, how many
		std::vector<int>        kinds;        // Goods' kinds of thing in storage (sim::ItemCat), and how many of each
		std::vector<int>        kindCounts;
		std::vector<RE::TESBoundObject*> kindPics;  // (one of each, for its card's picture)
		int                     kind = 0;
		bool                    subbed = false;   // the open group opens on subgroups first (Goods' kinds, Decor's)
		std::vector<std::string> subNames;        // (a catalog group's subgroups: kinds index into these)
		std::vector<int>        pieces;       // catalog indices in the open group
		RE::FormID              target = 0;   // a piece of yours under the crosshair
		bool                    confirmRemove = false;
		bool                    mannequin = false;  // the target is a mannequin
	};

	bool        IsOpen();
	void        Open();
	void        Close();
	void        Toggle();
	const View& Get();

	bool OnKey(int a_scan);     // true: the bar used it
	bool HasInventory(const RE::TESObjectREFR* a_ref);  // a chest, a barrel, a mannequin: it opens, never picked up
	bool OnMouse(int a_button); // true: the bar used it
	void Tick(float a_dt);

	// mannequins: the game's own (Skyrim.esm), dressed in what's put in them
	bool IsMannequin(const RE::TESObjectREFR* a_ref);
	void Dress(RE::TESObjectREFR* a_mannequin);         // its inventory, to put clothes in
	// A mannequin's place, where its own package keeps it: where it stands now. The game's mannequin stays near its
	// editor location; one put down (or moved) by you had its first one, wherever it was made, and walked back there
	// as soon as its package was looked at again (posed, dressed)
	void Anchor(RE::TESObjectREFR* a_mannequin);
	bool CanPose();                                     // Living Mannequins' pose patch is installed
	// Each loaded mannequin's pose (its rank in the patch's pose faction) copied to Skyrim.esm's DummyFaction, which
	// the patch's animation folders read: the patch's own faction is in a light plugin, and Open Animation Replacer
	// can't find a light plugin's forms on 1.5.97 (Backported ESL Support), so every pose fell back to the game's two
	void PoseTick(float a_dt);
	inline constexpr RE::FormID kPoseMirror = 0x0010E4FE;  // Skyrim.esm: DummyFaction (nothing uses it)
	void Pose(RE::TESObjectREFR* a_mannequin);          // its pose picker (Living Mannequins' OpenPoseMenu)
	void Dressed(RE::FormID a_mannequin);               // (its inventory closed: it wears what's in it)
	void Placed(RE::TESObjectREFR* a_ref);              // (a piece put down: a mannequin stays where it's put)
}
