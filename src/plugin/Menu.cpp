// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The settings page in SKSE Menu Framework (when it's installed): the keys and every other setting, changed live and saved
// to Hearthshop.ini as they change. The same settings as the ledger's Settings page, for when the ledger's key is taken.
#include "Menu.h"
#include "Config.h"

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

		bool KeyCombo(const char* a_label, int& a_key)
		{
			bool changed = false;
			if (UI::BeginCombo(a_label, Config::KeyName(a_key))) {
				for (const auto& [code, name] : Config::AllKeys()) {
					if (UI::Selectable(name, code == a_key)) {
						a_key = code;
						changed = true;
					}
				}
				UI::EndCombo();
			}
			return changed;
		}

		void __stdcall Settings()
		{
			auto& v = Config::Edit();
			bool  c = false;
			UI::SeparatorText("Keys");
			c |= KeyCombo("Open the ledger", v.ledgerKey);
			Hint("The shop ledger: buying, business, furnishing, settings. While placing something it cancels.");
			c |= KeyCombo("Turn left (placing)", v.rotateLeftKey);
			c |= KeyCombo("Turn right (placing)", v.rotateRightKey);
			Hint("The mouse wheel turns things too.");
			UI::SeparatorText("Customers");
			c |= UI::SliderInt("In the shop at once", &v.maxCustomers, 0, 12);
			c |= UI::SliderFloat("How often they come", &v.arrivalScale, 0.0f, 5.0f, "x%.2f");
			c |= UI::SliderFloat("Time at each shelf", &v.browseSeconds, 1.0f, 30.0f, "%.0f s");
			c |= UI::SliderFloat("Town radius", &v.searchRadius, 1000.0f, 30000.0f, "%.0f units");
			c |= UI::Checkbox("Essential people shop too", &v.allowEssential);
			Hint("Anyone on a quest never does.");
			c |= UI::Checkbox("People walk up to stalls", &v.stallWalkers);
			UI::SeparatorText("Trade");
			c |= UI::SliderFloat("Gold from each sale", &v.sellScale, 0.25f, 10.0f, "x%.2f");
			c |= UI::Checkbox("Daily rent and taxes", &v.upkeep);
			c |= UI::Checkbox("A note for every sale", &v.toasts);
			UI::SeparatorText("Placing things");
			c |= UI::SliderFloat("Turn step", &v.rotateStep, 5.0f, 90.0f, "%.0f degrees");
			c |= UI::SliderFloat("Furniture distance", &v.placeDistance, 100.0f, 800.0f, "%.0f");
			c |= UI::SliderFloat("Shop distance", &v.buildDistance, 300.0f, 3000.0f, "%.0f");
			c |= UI::Checkbox("Snap furniture to a grid", &v.snap);
			UI::SeparatorText("The ledger");
			c |= UI::SliderFloat("Ledger size", &v.uiScale, 0.6f, 1.6f, "%.2f");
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
