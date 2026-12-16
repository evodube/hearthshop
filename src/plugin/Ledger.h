// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "Config.h"
#include "../sim/Economy.h"

// The shop ledger, the one menu: a parchment book (the game pauses while it's open) to buy a shop, open and
// close for business, set the prices, empty the till, read how trade has gone, furnish the shop (place, move and
// remove pieces) and change the settings and keys. Also draws the keys while something is being placed. With
// Magelight UI installed (and WebLedger on), Open shows its HTML page instead (WebUi.h): this one is the fallback.
namespace Ledger
{
	void Register();  // the menu, with the game's interface
	void Open();
	void Close();
	bool IsOpen();
	void Toggle();
	void OpenFurnish();
	void OpenWhenPlaying();  // as soon as the game is running again (from another mod's menu)
	bool KeyEnabled();       // the ledger key opens the ledger (false while Hearthhub's launcher has it: see Hub.cpp)
	void SetKeyEnabled(bool a_on);  // any thread
	void Tick();             // (from the game's update: a pending open)  // straight to the shop you're in, its Furnish page

	// ---- shared with the Magelight page (WebUi.h): the same text and the same workings
	struct KeyInfo
	{
		const char* id;      // its name in the page and the ini ("ledgerKey")
		const char* label;   // (English: Lang::T for the player's)
		const char* help;
		int Config::Values::*field;
		int         group;   // 0 the ledger and placing, 1 the workshop bar
	};
	const std::vector<KeyInfo>& Keys();  // every key the Controls page binds, in its order

	// The workshop bar and the placing keys, as shown: built each frame from Workshop and Placement
	struct BarCard
	{
		std::string   name;
		int           n = 0;     // how many (goods), or 0
		RE::FormID    base = 0;  // the thing's base form, for its picture
		std::string   mark;      // its silhouette with no picture: "goods", "cat:<ItemCat>", "piece:<EspIds::Cat>"
	};
	struct BarKey
	{
		std::string key, what;
		bool        warn = false;
	};
	struct BarView
	{
		bool                     bar = false;  // the workshop bar's up (else only the placing keys, if placing)
		int                      level = 0;
		std::vector<std::string> crumbs;
		std::string              pos;          // "3 / 12"
		std::vector<BarCard>     cards;
		int                      sel = 0;
		std::string              empty;
		struct Cost
		{
			std::string name;
			int         need = 0, have = 0;
		};
		std::vector<Cost>        cost;         // the picked piece's materials (Settings: Materials): what it needs, what you have
		bool                     hasTarget = false;
		std::string              target;       // the piece you're looking at
		std::vector<BarKey>      targetKeys;
		std::string              keysTitle;
		std::vector<std::pair<std::string, std::string>> keys;  // the panel in the corner: key, what it does
	};
	BarView     Bar();
	const char* Blurb(sim::ShopKind a_kind);     // what a kind of shop is like (Buy a Shop)
	std::string PieceName(RE::TESObjectREFR* a_ref);  // a piece's name: yours, the catalog's or the game's

	void SetupUi(float a_screenH);  // fonts (from the overlay)
	void DrawUi();                  // each frame the overlay draws
	std::vector<std::string> AllNames();  // names the fonts need letters for
}
