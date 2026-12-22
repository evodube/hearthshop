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
				UI::TextColored(UI::ImVec4{ 0.87f, 0.75f, 0.47f, 1.0f }, Lang::T("Press a key... (Esc: never mind)"));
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
				if (UI::Button(Lang::T("Bind"))) {
					g_binding = &a_key;
					Config::ResetKeyPoll();
				}
				UI::SameLine();
				if (UI::Button(Lang::T("Unbind")) && a_key > 0) {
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
			UI::SeparatorText(Lang::T("Keys"));
			c |= KeyRow(Lang::T("Open the ledger"), v.ledgerKey);
			Hint(Lang::T("The shop ledger: buying, business, furnishing, settings. While placing something it cancels."));
			if (UI::Button(Lang::T("Open the ledger now"))) {
				Ledger::OpenWhenPlaying();  // (once this menu is closed)
			}
			Hint(v.ledgerKey > 0 ? Lang::T("Opens as soon as you close this menu.") : Lang::T("Unbound: open the ledger from here (it opens when you close this menu)."));
			c |= KeyRow(Lang::T("Turn left (placing)"), v.rotateLeftKey);
			c |= KeyRow(Lang::T("Turn right (placing)"), v.rotateRightKey);
			c |= KeyRow(Lang::T("Raise (placing, held)"), v.raiseKey);
			c |= KeyRow(Lang::T("Lower (placing, held)"), v.lowerKey);
			c |= KeyRow(Lang::T("Look around (placing)"), v.lookKey);
			c |= KeyRow(Lang::T("Flip (placing)"), v.flipKey);
			c |= KeyRow(Lang::T("Flip on its side (placing)"), v.sideFlipKey);
			c |= KeyRow(Lang::T("Workshop bar (in your shop)"), v.workshopKey);
			c |= KeyRow(Lang::T("Bar: left"), v.barLeftKey);
			c |= KeyRow(Lang::T("Bar: right"), v.barRightKey);
			c |= KeyRow(Lang::T("Bar: open / take out"), v.barOpenKey);
			c |= KeyRow(Lang::T("Bar: back"), v.barBackKey);
			c |= KeyRow(Lang::T("Bar: pick up (unbound: activate)"), v.barPickUpKey);
			c |= KeyRow(Lang::T("Bar: put away (twice)"), v.barRemoveKey);
			c |= KeyRow(Lang::T("Bar: dress a mannequin"), v.barDressKey);
			c |= KeyRow(Lang::T("Bar: pose a mannequin"), v.barPoseKey);
			Hint(Lang::T("While placing, the mouse wheel turns things (hold Ctrl: a degree at a time); Shift + wheel moves them further or nearer."));
			UI::SeparatorText(Lang::T("Customers"));
			Hint(Lang::T("How many people in a shop at once: each shop's own, on its Business page in the ledger."));
			c |= UI::SliderFloat(Lang::T("How often they come"), &v.arrivalScale, 0.0f, 5.0f, "x%.2f");
			c |= UI::SliderFloat(Lang::T("Time at each shelf"), &v.browseSeconds, 1.0f, 30.0f, "%.0f s");
			c |= UI::Checkbox(Lang::T("Chatter"), &v.customerChatter);
			c |= UI::Checkbox(Lang::T("Serve them yourself"), &v.serveYourself);
			c |= UI::Checkbox(Lang::T("Orders"), &v.orders);
			c |= UI::SliderFloat(Lang::T("Town radius"), &v.searchRadius, 1000.0f, 200000.0f, Lang::T("%.0f units"));
			c |= UI::Checkbox(Lang::T("Essential people shop too"), &v.allowEssential);
			Hint(Lang::T("Anyone on a quest never does."));
			{
				const char* whoNames[] = { Lang::T("Everyone"), Lang::T("Women only"), Lang::T("Men only") };
				c |= UI::Combo(Lang::T("Who comes in"), &v.customerSex, whoNames, 3);
			}
			UI::SeparatorText(Lang::T("Trade"));
			c |= UI::SliderFloat(Lang::T("Gold from each sale"), &v.sellScale, 0.25f, 10.0f, "x%.2f");
			{
				const char* xNames[] = { "x1", "x2", "x3" };
				int         x = std::clamp(v.shopPrice, 1, 3) - 1;
				if (UI::Combo(Lang::T("What shops cost"), &x, xNames, 3)) {
					v.shopPrice = x + 1;
					c = true;
				}
			}
			c |= UI::Checkbox(Lang::T("Daily rent and taxes"), &v.upkeep);
			c |= UI::Checkbox(Lang::T("A note for every sale"), &v.toasts);
			UI::SeparatorText(Lang::T("Placing things"));
			c |= UI::SliderFloat(Lang::T("Turn step"), &v.rotateStep, 5.0f, 90.0f, Lang::T("%.0f degrees"));
			c |= UI::SliderFloat(Lang::T("Furniture distance"), &v.placeDistance, 100.0f, 800.0f, "%.0f");
			c |= UI::SliderFloat(Lang::T("Shop distance"), &v.buildDistance, 300.0f, 3000.0f, "%.0f");
			c |= UI::Checkbox(Lang::T("Snap furniture to a grid"), &v.snap);
			c |= UI::Checkbox(Lang::T("Furniture costs materials"), &v.materials);
			c |= UI::Checkbox(Lang::T("Controller"), &v.pad);
			c |= UI::Checkbox(Lang::T("Shape the ground to shops"), &v.shapeGround);
			c |= UI::Checkbox(Lang::T("Settle the ground right away"), &v.settleNow);
			Hint(Lang::T("Under a shop the ground is level with its door, blended into the land around it as far as its Business page says (5 m at most)."));
			UI::SeparatorText(Lang::T("The ledger"));
			{
				static float s_pending = -1.0f;  // applied on letting go (as the ledger's own slider)
				if (s_pending < 0.0f) {
					s_pending = v.uiScale;
				}
				UI::SliderFloat(Lang::T("Ledger size"), &s_pending, 0.6f, 1.6f, "%.2f");
				if (UI::IsItemDeactivatedAfterEdit()) {
					v.uiScale = s_pending;
					c = true;
				} else if (!UI::IsItemActive()) {
					s_pending = v.uiScale;
				}
				Hint(Lang::T("Takes effect when you let go of the slider."));
			}
			c |= UI::SliderFloat(Lang::T("Pointer speed"), &v.mouseSpeed, 0.2f, 3.0f, "%.2f");
			c |= UI::Checkbox(Lang::T("The ledger as a Magelight UI page"), &v.webLedger);
			Hint(Lang::T("With Magelight UI installed. Off: the classic ledger and workshop bar."));
			c |= UI::Checkbox(Lang::T("Pictures of things and people"), &v.pictures);
			Hint(Lang::T("The ledger's goods and furniture drawn from their own models; with Phantasm, portraits of your hands too."));
			c |= UI::Checkbox(Lang::T("Log customers (Hearthshop.log)"), &v.logCustomers);
			if (c) {
				Config::Save();
			}
			UI::Spacing();
			Hint(Lang::T("Saved to Hearthshop.ini as you change them."));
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
