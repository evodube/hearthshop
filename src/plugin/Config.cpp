// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Config.h"

namespace Config
{
	namespace
	{
		Values      g_values;
		const char* kPath = "Data\\SKSE\\Plugins\\Hearthshop.ini";

		std::string Str(const char* a_section, const char* a_key, const char* a_def)
		{
			char buf[256]{};
			::GetPrivateProfileStringA(a_section, a_key, a_def, buf, sizeof(buf), kPath);
			std::string s = buf;
			if (const auto c = s.find_first_of(";#"); c != std::string::npos) {
				s.resize(c);
			}
			while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
				s.pop_back();
			}
			return s;
		}
		float Float(const char* a_section, const char* a_key, float a_def)
		{
			const auto s = Str(a_section, a_key, "");
			if (s.empty()) {
				return a_def;
			}
			try {
				return std::stof(s);
			} catch (...) {
				return a_def;
			}
		}
		int Int(const char* a_section, const char* a_key, int a_def)
		{
			const auto s = Str(a_section, a_key, "");
			if (s.empty()) {
				return a_def;
			}
			try {
				return std::stoi(s, nullptr, 0);  // 0x42 or 66
			} catch (...) {
				return a_def;
			}
		}
		bool Bool(const char* a_section, const char* a_key, bool a_def)
		{
			const auto s = Str(a_section, a_key, "");
			if (s.empty()) {
				return a_def;
			}
			return s == "1" || _stricmp(s.c_str(), "true") == 0 || _stricmp(s.c_str(), "on") == 0;
		}
		void Put(const char* a_section, const char* a_key, const std::string& a_v) { ::WritePrivateProfileStringA(a_section, a_key, a_v.c_str(), kPath); }
		void PutF(const char* a_section, const char* a_key, float a_v) { Put(a_section, a_key, fmt::format("{:.2f}", a_v)); }
		void PutI(const char* a_section, const char* a_key, int a_v) { Put(a_section, a_key, std::to_string(a_v)); }
		void PutK(const char* a_section, const char* a_key, int a_v) { Put(a_section, a_key, fmt::format("0x{:02X}", a_v)); }
		void PutB(const char* a_section, const char* a_key, bool a_v) { Put(a_section, a_key, a_v ? "1" : "0"); }
	}

	const Values& Get() { return g_values; }
	Values&       Edit() { return g_values; }

	void Load()
	{
		Values v;
		v.ledgerKey = Int("Keys", "Ledger", v.ledgerKey);
		v.editKey = Int("Keys", "Arrange", v.editKey);
		v.rotateLeftKey = Int("Keys", "TurnLeft", v.rotateLeftKey);
		v.rotateRightKey = Int("Keys", "TurnRight", v.rotateRightKey);
		v.removeKey = Int("Keys", "Remove", v.removeKey);
		v.moveKey = Int("Keys", "Move", v.moveKey);
		v.maxCustomers = std::clamp(Int("Customers", "MaxAtOnce", v.maxCustomers), 0, 12);
		v.arrivalScale = std::clamp(Float("Customers", "ArrivalScale", v.arrivalScale), 0.0f, 5.0f);
		v.searchRadius = std::clamp(Float("Customers", "SearchRadius", v.searchRadius), 1000.0f, 30000.0f);
		v.allowEssential = Bool("Customers", "AllowEssential", v.allowEssential);
		v.stallWalkers = Bool("Customers", "StallWalkers", v.stallWalkers);
		v.browseSeconds = std::clamp(Float("Customers", "BrowseSeconds", v.browseSeconds), 1.0f, 30.0f);
		v.sellScale = std::clamp(Float("Economy", "SellScale", v.sellScale), 0.1f, 10.0f);
		v.upkeep = Bool("Economy", "Upkeep", v.upkeep);
		v.placeDistance = std::clamp(Float("Placement", "FurnitureDistance", v.placeDistance), 100.0f, 800.0f);
		v.buildDistance = std::clamp(Float("Placement", "ShopDistance", v.buildDistance), 300.0f, 3000.0f);
		v.rotateStep = std::clamp(Float("Placement", "TurnStep", v.rotateStep), 1.0f, 90.0f);
		v.snap = Bool("Placement", "Snap", v.snap);
		v.uiScale = std::clamp(Float("Interface", "UiScale", v.uiScale), 0.6f, 1.6f);
		v.mouseSpeed = std::clamp(Float("Interface", "MouseSpeed", v.mouseSpeed), 0.2f, 3.0f);
		v.toasts = Bool("Interface", "SaleToasts", v.toasts);
		v.debugGrid = Bool("Debug", "WalkGrid", v.debugGrid);
		v.logInput = Bool("Debug", "LogInput", v.logInput);
		v.logCustomers = Bool("Debug", "LogCustomers", v.logCustomers);
		g_values = v;
		spdlog::info("Settings loaded: ledger {}, arrange {}, up to {} customers", KeyName(v.ledgerKey), KeyName(v.editKey), v.maxCustomers);
	}

	void Save()
	{
		const auto& v = g_values;
		PutK("Keys", "Ledger", v.ledgerKey);
		PutK("Keys", "Arrange", v.editKey);
		PutK("Keys", "TurnLeft", v.rotateLeftKey);
		PutK("Keys", "TurnRight", v.rotateRightKey);
		PutK("Keys", "Remove", v.removeKey);
		PutK("Keys", "Move", v.moveKey);
		PutI("Customers", "MaxAtOnce", v.maxCustomers);
		PutF("Customers", "ArrivalScale", v.arrivalScale);
		PutF("Customers", "SearchRadius", v.searchRadius);
		PutB("Customers", "AllowEssential", v.allowEssential);
		PutB("Customers", "StallWalkers", v.stallWalkers);
		PutF("Customers", "BrowseSeconds", v.browseSeconds);
		PutF("Economy", "SellScale", v.sellScale);
		PutB("Economy", "Upkeep", v.upkeep);
		PutF("Placement", "FurnitureDistance", v.placeDistance);
		PutF("Placement", "ShopDistance", v.buildDistance);
		PutF("Placement", "TurnStep", v.rotateStep);
		PutB("Placement", "Snap", v.snap);
		PutF("Interface", "UiScale", v.uiScale);
		PutF("Interface", "MouseSpeed", v.mouseSpeed);
		PutB("Interface", "SaleToasts", v.toasts);
		PutB("Debug", "WalkGrid", v.debugGrid);
		PutB("Debug", "LogInput", v.logInput);
		PutB("Debug", "LogCustomers", v.logCustomers);
	}

	const char* KeyName(int a_scan)
	{
		switch (a_scan) {
		case 0x01: return "Esc";
		case 0x0F: return "Tab";
		case 0x10: return "Q";
		case 0x12: return "E";
		case 0x13: return "R";
		case 0x22: return "G";
		case 0x26: return "L";
		case 0x3B: return "F1";
		case 0x3C: return "F2";
		case 0x3D: return "F3";
		case 0x3E: return "F4";
		case 0x3F: return "F5";
		case 0x40: return "F6";
		case 0x41: return "F7";
		case 0x42: return "F8";
		case 0x43: return "F9";
		case 0x44: return "F10";
		case 0x57: return "F11";
		case 0x58: return "F12";
		case 0xC8: return "Up";
		case 0xD0: return "Down";
		case 0xCB: return "Left";
		case 0xCD: return "Right";
		case 0xD3: return "Delete";
		case 0xD2: return "Insert";
		case 0xC7: return "Home";
		case 0xCF: return "End";
		case 0x1C: return "Enter";
		default: return "?";
		}
	}
}
