// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Hearthhub (evodube/hearthhub): one key opens a launcher listing the mods that joined. With it installed, the ledger
// joins, and the ledger key stops opening the ledger (it still closes it and cancels placing) while Hearthshop is ticked
// in Hearthhub's settings. Memory only: Hearthshop.ini keeps the key. Without Hearthhub nothing changes.
namespace Hub
{
	void Register();    // SKSE kPostLoad (every plugin is loaded by then)
	void KeyChanged();  // the keys were saved: Hearthhub's settings show the ledger key's name
}
