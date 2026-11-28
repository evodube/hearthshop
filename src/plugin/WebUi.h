// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The ledger and the workshop bar as HTML pages drawn by Magelight UI (an optional SKSE plugin,
// Data\SKSE\Plugins\Magelight.dll). The ledger is Data\Magelight\Hearthshop\views\ledger\index.html: it gets the shops as
// JSON (window.hsState) whenever they change and answers with what the classic ledger does. The workshop bar and the
// placing keys are views\hud\index.html, over the game and taking no input. Without Magelight, or with WebLedger=0 in
// Hearthshop.ini, the classic (ImGui) ledger and bar are drawn as before.
namespace WebUi
{
	void Startup();     // kDataLoaded: finds Magelight, makes the pages (hidden until wanted)
	bool HasHost();     // Magelight is there and the ledger page loaded
	bool Available();   // the ledger opens as the page (HasHost, and WebLedger on)
	bool IsOpen();      // open, or opening
	void Open(int a_shop, const char* a_leaf);  // at that shop (0: as it was) and page ("furnish", or "")
	void Close();
	bool HudShown();    // the page draws the workshop bar and the placing keys (the ImGui ones aren't)
	void Toast(const std::string& a_text, const char* a_kind = "");  // a word on the page, if it's open
	void Tick();        // main thread, every frame (the game paused too): what the pages show, what they asked for
}
