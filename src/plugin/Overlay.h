// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

struct IDXGISwapChain;

// The ImGui layer drawn over the game (Present hook), and the mouse and keys while the ledger is open. The same plumbing
// as Hearthcooking, Hearthsworn and Hearthframe: input arrives as the game's own events, is queued here and handed to
// ImGui. The edit panel and the toasts are drawn too (SetHud) but take no input: the game plays on under them.
namespace Overlay
{
	struct Press
	{
		float x = 0.0f, y = 0.0f;
		int   button = 0;
		bool  down = false;
		bool  onUi = false;  // over an ImGui window when it happened: the ledger ignores it
	};

	void SetOpen(bool a_open);  // the ledger opened or closed: the pointer and the keys are ours
	bool IsOpen();
	void SetHud(bool a_on);     // draw the heads-up panels while the game plays on (no input taken)

	// For the ledger, on the main thread
	void               MousePos(float& a_x, float& a_y);
	std::vector<Press> TakePresses();
	std::vector<int>   TakeKeys();  // DirectInput scan codes pressed
	bool               ButtonHeld(int a_button);
	bool               UsingPad();
	void               SetStickOrbit(bool a_on, float a_cx = 0, float a_cy = 0, float a_r = 0);  // the right stick stirs round this (screen)
	void               ScreenSize(float& a_w, float& a_h);  // the back buffer's size: the mouse's and the drawing's
	inline constexpr int kPadSoundKey = 0x1000;  // the controller's Back: the sound panel

	// An RGBA texture for ImGui (on the render thread, from DrawUi); null if it couldn't be made
	void* CreateTexture(int a_w, int a_h, const void* a_rgba);

	bool InstallInputSink();
	// Building (the workshop bar up, or something being placed): the keyboard's keys go to Hearthshop (a_ours, given
	// every event) and to the game's own controls only (a_keep: a key the game itself is to have), not to other mods.
	// a_on says when. Filtering(): the game's being handed the filtered keys just now (Hearthshop's own sink skips them)
	void SetBuildInput(bool (*a_on)(), void (*a_ours)(RE::InputEvent* const*), bool (*a_keep)(std::uint32_t));
	bool Filtering();
	// The controller's buttons Hearthshop keeps from the game: a_ours(button, building) true. Building, every one it
	// uses; not building, the one held for the ledger (a tap of it given back with ReplayPad)
	void SetPadOurs(bool (*a_ours)(std::uint32_t, bool));
	void ReplayPad(std::uint32_t a_code);  // the game gets a tap of this controller button, next frame (and its let-go after)
	void OnPresent(IDXGISwapChain* a_swapChain);
	void OnMenuDisplay();     // from the ledger menu's turn in the interface's drawing
	bool GameCursorShown();
	bool Away();              // the player is elsewhere: the Steam overlay is up, or the game's window isn't in front
	void WatchSteamOverlay();  // (once, after the game has started Steam)   // the game's own cursor (or a cursor mod's) is up and ours follows it
	int  SehFilter(EXCEPTION_POINTERS* a_info, const char* a_where);
	std::string ToUtf8(const std::wstring& a_w);
}
