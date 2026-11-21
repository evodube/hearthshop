// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The settings page in SKSE Menu Framework (if it's installed): every INI setting, changed live, saved to the INI.
#include "Menu.h"
#include "Config.h"

#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include "SKSEMenuFramework.h"

namespace Menu
{
	namespace
	{
		namespace UI = ImGuiMCP;

		bool g_dirty = false;

		void Hint(const char* a_text)
		{
			UI::TextDisabled("%s", a_text);
			UI::Spacing();
		}
		void Changed(bool a_changed) { g_dirty |= a_changed; }

		void __stdcall Settings()
		{
			auto& v = Config::Edit();
			UI::SeparatorText("Customers");
			Changed(UI::SliderInt("In the shop at once", &v.maxCustomers, 0, 12));
			Changed(UI::SliderFloat("How often they come", &v.arrivalScale, 0.0f, 5.0f, "x%.2f"));
			Hint("On top of the shop's own trade (its kind, reputation, prices and stock).");
			Changed(UI::SliderFloat("Town radius", &v.searchRadius, 1000.0f, 30000.0f, "%.0f units"));
			Hint("How far from the shop's door people are taken from.");
			Changed(UI::Checkbox("Essential NPCs shop too", &v.allowEssential));
			Hint("Anyone on a quest never does.");
			Changed(UI::Checkbox("People walk up to your stalls", &v.stallWalkers));
			Changed(UI::SliderFloat("Time at each shelf", &v.browseSeconds, 1.0f, 30.0f, "%.0f s"));
			UI::SeparatorText("Economy");
			Changed(UI::SliderFloat("Sale gold", &v.sellScale, 0.1f, 10.0f, "x%.2f"));
			Changed(UI::Checkbox("Daily rent and taxes", &v.upkeep));
			UI::SeparatorText("Placing things");
			Changed(UI::SliderFloat("Furniture distance", &v.placeDistance, 100.0f, 800.0f, "%.0f"));
			Changed(UI::SliderFloat("Shop distance", &v.buildDistance, 300.0f, 3000.0f, "%.0f"));
			Changed(UI::SliderFloat("Turn step", &v.rotateStep, 1.0f, 90.0f, "%.0f degrees"));
			Changed(UI::Checkbox("Snap furniture to a grid", &v.snap));
			UI::SeparatorText("Interface");
			Changed(UI::SliderFloat("Ledger size", &v.uiScale, 0.6f, 1.6f, "%.2f"));
			Changed(UI::SliderFloat("Mouse speed", &v.mouseSpeed, 0.2f, 3.0f, "%.2f"));
			Changed(UI::Checkbox("A note for every sale", &v.toasts));
			UI::SeparatorText("Diagnostics");
			Changed(UI::Checkbox("Log customers", &v.logCustomers));
			Changed(UI::Checkbox("Log input", &v.logInput));
			Hint("Keys are set in Hearthshop.ini (DirectInput scan codes).");
			UI::Spacing();
			UI::Separator();
			if (UI::Button("Save to Hearthshop.ini")) {
				Config::Save();
				g_dirty = false;
			}
			UI::SameLine();
			if (UI::Button("Undo changes")) {
				Config::Load();
				g_dirty = false;
			}
			if (g_dirty) {
				UI::SameLine();
				UI::TextDisabled("(not saved yet: changes last until you quit)");
			}
		}
	}

	void Register()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			spdlog::info("SKSE Menu Framework not installed: settings are in Hearthshop.ini");
			return;
		}
		SKSEMenuFramework::SetSection("Hearthshop");
		SKSEMenuFramework::AddSectionItem("Settings", Settings);
		spdlog::info("Settings page added to SKSE Menu Framework");
	}
}
