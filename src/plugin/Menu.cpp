// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The settings page in SKSE Menu Framework (when it's installed): the keys and every other setting, changed live and saved
// to Hearthshop.ini as they change: the same settings as the ledger's Settings page, for when the ledger's key is taken.
#include "Menu.h"
#include "Config.h"
#include "Ledger.h"

#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include "SKSEMenuFramework.h"

namespace Menu
{
	namespace
	{
		namespace UI = ImGuiMCP;

		void Hint(const char* a_text)
		{
			UI::TextDisabled("%s", a_text);
			UI::Spacing();
		}

		int* g_binding = nullptr;  // the key waiting for a press

		// A key: its name, Bind (then press the key; Esc gives up) and Unbind
		bool KeyRow(const char* a_label, int& a_key)
		{
			bool       changed = false;
			const bool waiting = g_binding == &a_key;
			UI::PushID(a_label);
			UI::Text("%s:", a_label);
			UI::SameLine();
			if (waiting) {
				UI::TextColored(UI::ImVec4{ 0.87f, 0.75f, 0.47f, 1.0f }, "Press a key... (Esc: never mind)");
				const int k = Config::PollKeyPress();
				if (k == 0x01) {
					g_binding = nullptr;
				} else if (k > 0) {
					a_key = k;
					g_binding = nullptr;
					changed = true;
				}
			} else {
				UI::TextColored(a_key > 0 ? UI::ImVec4{ 1.0f, 1.0f, 1.0f, 1.0f } : UI::ImVec4{ 0.6f, 0.6f, 0.6f, 1.0f }, "%s", Config::KeyName(a_key));
				UI::SameLine();
				if (UI::Button("Bind")) {
					g_binding = &a_key;
					Config::ResetKeyPoll();
				}
				UI::SameLine();
				if (UI::Button("Unbind") && a_key > 0) {
					a_key = 0;
					changed = true;
				}
			}
			UI::PopID();
			return changed;
		}

		void __stdcall Settings()
		{
			auto& v = Config::Edit();
			bool  c = false;
			UI::SeparatorText("Keys");
			c |= KeyRow("Open the ledger", v.ledgerKey);
			Hint("The shop ledger: buying, business, furnishing, settings. While placing something it cancels.");
			if (UI::Button("Open the ledger now")) {
				Ledger::OpenWhenPlaying();  // (once this menu is closed)
			}
			Hint(v.ledgerKey > 0 ? "Opens as soon as you close this menu." : "Unbound: open the ledger from here (it opens when you close this menu).");
			c |= KeyRow("Turn left (placing)", v.rotateLeftKey);
			c |= KeyRow("Turn right (placing)", v.rotateRightKey);
			c |= KeyRow("Raise (placing, held)", v.raiseKey);
			c |= KeyRow("Lower (placing, held)", v.lowerKey);
			c |= KeyRow("Look around (placing)", v.lookKey);
			c |= KeyRow("Flip (placing a good)", v.flipKey);
			c |= KeyRow("Fill the board (placing a good)", v.fillKey);
			c |= KeyRow("Workshop bar (in your shop)", v.workshopKey);
			c |= KeyRow("Bar: left", v.barLeftKey);
			c |= KeyRow("Bar: right", v.barRightKey);
			c |= KeyRow("Bar: open / take out", v.barOpenKey);
			c |= KeyRow("Bar: back", v.barBackKey);
			c |= KeyRow("Bar: pick up (unbound: activate)", v.barPickUpKey);
			c |= KeyRow("Bar: put away (twice)", v.barRemoveKey);
			c |= KeyRow("Bar: dress a mannequin", v.barDressKey);
			Hint("While placing, the mouse wheel turns things (hold Ctrl: a degree at a time); Shift + wheel moves them further or nearer.");
			UI::SeparatorText("Customers");
			c |= UI::SliderInt("In the shop at once", &v.maxCustomers, 0, 12);
			c |= UI::SliderFloat("How often they come", &v.arrivalScale, 0.0f, 5.0f, "x%.2f");
			c |= UI::SliderFloat("Time at each shelf", &v.browseSeconds, 1.0f, 30.0f, "%.0f s");
			c |= UI::SliderFloat("Town radius", &v.searchRadius, 1000.0f, 200000.0f, "%.0f units");
			c |= UI::Checkbox("Essential people shop too", &v.allowEssential);
			Hint("Anyone on a quest never does.");
			c |= UI::Checkbox("People walk up to stalls", &v.stallWalkers);
			{
				const char* whoNames[] = { "Everyone", "Women only", "Men only" };
				c |= UI::Combo("Who comes in", &v.customerSex, whoNames, 3);
			}
			UI::SeparatorText("Trade");
			c |= UI::SliderFloat("Gold from each sale", &v.sellScale, 0.25f, 10.0f, "x%.2f");
			c |= UI::Checkbox("Daily rent and taxes", &v.upkeep);
			c |= UI::Checkbox("A note for every sale", &v.toasts);
			UI::SeparatorText("Placing things");
			c |= UI::SliderFloat("Turn step", &v.rotateStep, 5.0f, 90.0f, "%.0f degrees");
			c |= UI::SliderFloat("Furniture distance", &v.placeDistance, 100.0f, 800.0f, "%.0f");
			c |= UI::SliderFloat("Shop distance", &v.buildDistance, 300.0f, 3000.0f, "%.0f");
			c |= UI::Checkbox("Snap furniture to a grid", &v.snap);
			c |= UI::Checkbox("Shape the ground to shops", &v.shapeGround);
			c |= UI::SliderFloat("Ground blend", &v.groundBlend, 128.0f, 3000.0f, "%.0f");
			c |= UI::Checkbox("Settle the ground right away", &v.settleNow);
			Hint("Under a shop the ground is level with its doorstep, eased into the land around it at least this far (384 is about 5.5 m), further where it's a big step.");
			UI::SeparatorText("The ledger");
			{
				static float s_pending = -1.0f;  // applied on letting go (as the ledger's own slider)
				if (s_pending < 0.0f) {
					s_pending = v.uiScale;
				}
				UI::SliderFloat("Ledger size", &s_pending, 0.6f, 1.6f, "%.2f");
				if (UI::IsItemDeactivatedAfterEdit()) {
					v.uiScale = s_pending;
					c = true;
				} else if (!UI::IsItemActive()) {
					s_pending = v.uiScale;
				}
				Hint("Takes effect when you let go of the slider.");
			}
			c |= UI::SliderFloat("Pointer speed", &v.mouseSpeed, 0.2f, 3.0f, "%.2f");
			c |= UI::Checkbox("Log customers (Hearthshop.log)", &v.logCustomers);
			if (c) {
				Config::Save();
			}
			UI::Spacing();
			Hint("Saved to Hearthshop.ini as you change them.");
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			spdlog::info("SKSE Menu Framework not installed: settings are in the ledger and Hearthshop.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Hearthshop");
		SKSEMenuFramework::AddSectionItem("Settings", Settings);
		spdlog::info("Settings page added to SKSE Menu Framework");
	}
}
