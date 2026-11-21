// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The shop ledger, the one menu: a parchment book (the game pauses while it's open) to buy a shop or a stall, open and
// close for business, set the prices, empty the till, read how trade has gone, furnish the shop (place, move and
// remove pieces) and change the settings and keys. Also draws the keys while something is being placed.
namespace Ledger
{
	void Register();  // the menu, with the game's interface
	void Open();
	void Close();
	bool IsOpen();
	void Toggle();
	void OpenFurnish();
	void OpenWhenPlaying();  // as soon as the game is running again (from another mod's menu)
	void Tick();             // (from the game's update: a pending open)  // straight to the shop you're in, its Furnish page

	void SetupUi(float a_screenH);  // fonts (from the overlay)
	void DrawUi();                  // each frame the overlay draws
	std::vector<std::string> AllNames();  // names the fonts need letters for
}
