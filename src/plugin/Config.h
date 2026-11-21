// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Data\SKSE\Plugins\Hearthshop.ini
namespace Config
{
	struct Values
	{
		// Keys (DirectInput scan codes)
		int ledgerKey = 0x42;     // F8: the shop ledger, anywhere (and, while placing something, never mind)
		int rotateLeftKey = 0xCB;  // Left arrow (while placing): turn; the mouse wheel turns too
		int rotateRightKey = 0xCD; // Right arrow

		// Customers
		int   maxCustomers = 4;          // in the shop at once
		float arrivalScale = 1.0f;       // x the economy's arrivals while you're there
		float searchRadius = 6000.0f;    // how far around the shop's door people are picked from (game units)
		bool  allowEssential = true;     // essential NPCs can shop (those in a quest never are)
		bool  stallWalkers = true;       // people walk up to your market stalls
		float browseSeconds = 6.0f;      // at each shelf

		// Economy
		float sellScale = 1.0f;          // x the gold each sale makes
		bool  upkeep = true;             // daily rent and taxes

		// Placement
		float placeDistance = 260.0f;    // furniture, in front of you
		float buildDistance = 900.0f;    // shops and stalls
		float rotateStep = 15.0f;        // degrees a turn (the wheel and the arrow keys)
		bool  snap = true;               // furniture snaps to 15 degrees and 8 units

		// Interface
		float uiScale = 1.0f;
		float mouseSpeed = 1.0f;
		bool  toasts = true;             // "Ulfberth bought 2 Iron Daggers"

		// Diagnostics
		bool debugGrid = false;          // show the customers' walk grid on the Furnish page
		bool logInput = false;
		bool logCustomers = false;
	};

	const Values& Get();
	Values&       Edit();
	void          Load();
	void          Save();
	const char*   KeyName(int a_scan);
	std::vector<std::pair<int, const char*>> AllKeys();  // every key with a name, in scan-code order
}
