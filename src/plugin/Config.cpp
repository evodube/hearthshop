// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Config.h"
#include "Hub.h"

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
		v.rotateLeftKey = Int("Keys", "TurnLeft", v.rotateLeftKey);
		v.rotateRightKey = Int("Keys", "TurnRight", v.rotateRightKey);
		v.raiseKey = Int("Keys", "Raise", v.raiseKey);
		v.lowerKey = Int("Keys", "Lower", v.lowerKey);
		v.lookKey = Int("Keys", "LookAround", v.lookKey);
		v.flipKey = Int("Keys", "Flip", v.flipKey);
		v.sideFlipKey = Int("Keys", "SideFlip", v.sideFlipKey);
		v.placeKey = Int("Keys", "PutDown", v.placeKey);
		v.cancelKey = Int("Keys", "Cancel", v.cancelKey);
		v.nearerKey = Int("Keys", "Nearer", v.nearerKey);
		v.furtherKey = Int("Keys", "Further", v.furtherKey);
		v.fineKey = Int("Keys", "FineTurn", v.fineKey);
		v.scaleUpKey = Int("Keys", "Bigger", v.scaleUpKey);
		v.scaleDownKey = Int("Keys", "Smaller", v.scaleDownKey);
		v.wheelMoveKey = Int("Keys", "WheelMoves", v.wheelMoveKey);
		v.freeKey = Int("Keys", "NoSnap", v.freeKey);
		v.pad = Bool("Keys", "Controller", v.pad);
		v.workshopKey = Int("Keys", "Workshop", v.workshopKey);
		v.barLeftKey = Int("Keys", "BarLeft", v.barLeftKey);
		v.barRightKey = Int("Keys", "BarRight", v.barRightKey);
		v.barOpenKey = Int("Keys", "BarOpen", v.barOpenKey);
		v.barBackKey = Int("Keys", "BarBack", v.barBackKey);
		v.barPickUpKey = Int("Keys", "BarPickUp", v.barPickUpKey);
		v.barRemoveKey = Int("Keys", "BarPutAway", v.barRemoveKey);
		v.barDressKey = Int("Keys", "BarDress", v.barDressKey);
		v.barPoseKey = Int("Keys", "BarPose", v.barPoseKey);
		v.maxCustomers = std::clamp(Int("Customers", "MaxAtOnce", v.maxCustomers), 0, 12);
		v.maxUpstairs = std::clamp(Int("Customers", "MaxUpstairs", v.maxUpstairs), 0, 12);
		v.arrivalScale = std::clamp(Float("Customers", "ArrivalScale", v.arrivalScale), 0.0f, 5.0f);
		v.searchRadius = std::clamp(Float("Customers", "SearchRadius", v.searchRadius), 1000.0f, 200000.0f);
		v.allowEssential = Bool("Customers", "AllowEssential", v.allowEssential);
		v.browseSeconds = std::clamp(Float("Customers", "BrowseSeconds", v.browseSeconds), 1.0f, 30.0f);
		v.customerChatter = Bool("Customers", "Chatter", v.customerChatter);
		v.serveYourself = Bool("Customers", "ServeYourself", v.serveYourself);
		v.servePatience = std::clamp(Float("Customers", "ServePatience", v.servePatience), 10.0f, 300.0f);
		v.furnitureGap = std::clamp(Float("Customers", "FurnitureGap", v.furnitureGap), 0.0f, 48.0f);
		v.orders = Bool("Customers", "Orders", v.orders);
		v.flyers = Bool("Customers", "Flyers", v.flyers);
		v.flyerPrice = std::clamp(Int("Customers", "FlyerPrice", v.flyerPrice), 0, 100);
		v.customerSex = std::clamp(Int("Customers", "Who", v.customerSex), 0, 2);
		v.sellScale = std::clamp(Float("Economy", "SellScale", v.sellScale), 0.1f, 10.0f);
		v.shopPrice = std::clamp(Int("Economy", "ShopPrice", v.shopPrice), 1, 3);
		v.upkeep = Bool("Economy", "Upkeep", v.upkeep);
		v.placeDistance = std::clamp(Float("Placement", "FurnitureDistance", v.placeDistance), 100.0f, 800.0f);
		v.buildDistance = std::clamp(Float("Placement", "ShopDistance", v.buildDistance), 300.0f, 3000.0f);
		v.rotateStep = std::clamp(Float("Placement", "TurnStep", v.rotateStep), 1.0f, 90.0f);
		v.snap = Bool("Placement", "Snap", v.snap);
		v.materials = Bool("Placement", "Materials", v.materials);
		v.yardSize = std::clamp(Float("Placement", "YardSize", v.yardSize), 600.0f, 5000.0f);
		v.showYard = Bool("Placement", "ShowYard", v.showYard);
		v.shapeGround = Bool("Placement", "ShapeGround", v.shapeGround);
		v.groundBlend = std::clamp(Float("Placement", "GroundBlend", v.groundBlend), 128.0f, 3000.0f);
		v.doorYard = std::clamp(Float("Placement", "DoorYard", v.doorYard), 0.0f, 1024.0f);
		v.settleNow = Bool("Placement", "SettleNow", v.settleNow);
		v.uiScale = std::clamp(Float("Interface", "UiScale", v.uiScale), 0.6f, 1.6f);
		v.barScale = std::clamp(Float("Interface", "BarScale", v.barScale), 0.6f, 1.6f);
		v.mouseSpeed = std::clamp(Float("Interface", "MouseSpeed", v.mouseSpeed), 0.2f, 3.0f);
		v.toasts = Bool("Interface", "SaleToasts", v.toasts);
		v.webLedger = Bool("Interface", "WebLedger", v.webLedger);
		v.pictures = Bool("Interface", "Pictures", v.pictures);
		v.motion = Bool("Interface", "Animations", v.motion);
		v.webStyle = std::clamp(Int("Interface", "Look", v.webStyle), 0, 1);
		v.debugGrid = Bool("Debug", "WalkGrid", v.debugGrid);
		v.logInput = Bool("Debug", "LogInput", v.logInput);
		v.logCustomers = Bool("Debug", "LogCustomers", v.logCustomers);
		v.logChatter = Bool("Debug", "LogChatter", v.logChatter);
		g_values = v;
		spdlog::info("Settings loaded: ledger {}, up to {} customers", KeyName(v.ledgerKey), v.maxCustomers);
	}

	void Save()
	{
		const auto& v = g_values;
		Hub::KeyChanged();  // (Hearthhub's settings show the ledger key)
		PutK("Keys", "Ledger", v.ledgerKey);
		PutK("Keys", "TurnLeft", v.rotateLeftKey);
		PutK("Keys", "TurnRight", v.rotateRightKey);
		PutK("Keys", "Raise", v.raiseKey);
		PutK("Keys", "Lower", v.lowerKey);
		PutK("Keys", "LookAround", v.lookKey);
		PutK("Keys", "Flip", v.flipKey);
		PutK("Keys", "SideFlip", v.sideFlipKey);
		PutK("Keys", "PutDown", v.placeKey);
		PutK("Keys", "Cancel", v.cancelKey);
		PutK("Keys", "Nearer", v.nearerKey);
		PutK("Keys", "Further", v.furtherKey);
		PutK("Keys", "FineTurn", v.fineKey);
		PutK("Keys", "Bigger", v.scaleUpKey);
		PutK("Keys", "Smaller", v.scaleDownKey);
		PutK("Keys", "WheelMoves", v.wheelMoveKey);
		PutK("Keys", "NoSnap", v.freeKey);
		PutB("Keys", "Controller", v.pad);
		PutK("Keys", "Workshop", v.workshopKey);
		PutK("Keys", "BarLeft", v.barLeftKey);
		PutK("Keys", "BarRight", v.barRightKey);
		PutK("Keys", "BarOpen", v.barOpenKey);
		PutK("Keys", "BarBack", v.barBackKey);
		PutK("Keys", "BarPickUp", v.barPickUpKey);
		PutK("Keys", "BarPutAway", v.barRemoveKey);
		PutK("Keys", "BarDress", v.barDressKey);
		PutK("Keys", "BarPose", v.barPoseKey);
		PutI("Customers", "MaxAtOnce", v.maxCustomers);
		PutI("Customers", "MaxUpstairs", v.maxUpstairs);
		PutF("Customers", "ArrivalScale", v.arrivalScale);
		PutF("Customers", "SearchRadius", v.searchRadius);
		PutB("Customers", "AllowEssential", v.allowEssential);
		PutF("Customers", "BrowseSeconds", v.browseSeconds);
		PutB("Customers", "Chatter", v.customerChatter);
		PutB("Customers", "ServeYourself", v.serveYourself);
		PutF("Customers", "ServePatience", v.servePatience);
		PutF("Customers", "FurnitureGap", v.furnitureGap);
		PutB("Customers", "Orders", v.orders);
		PutB("Customers", "Flyers", v.flyers);
		PutI("Customers", "FlyerPrice", v.flyerPrice);
		PutI("Customers", "Who", v.customerSex);
		PutF("Economy", "SellScale", v.sellScale);
		PutI("Economy", "ShopPrice", v.shopPrice);
		PutB("Economy", "Upkeep", v.upkeep);
		PutF("Placement", "FurnitureDistance", v.placeDistance);
		PutF("Placement", "ShopDistance", v.buildDistance);
		PutF("Placement", "TurnStep", v.rotateStep);
		PutB("Placement", "Snap", v.snap);
		PutB("Placement", "Materials", v.materials);
		PutF("Placement", "YardSize", v.yardSize);
		PutB("Placement", "ShowYard", v.showYard);
		PutB("Placement", "ShapeGround", v.shapeGround);
		PutB("Placement", "SettleNow", v.settleNow);
		PutF("Interface", "UiScale", v.uiScale);
		PutF("Interface", "BarScale", v.barScale);
		PutF("Interface", "MouseSpeed", v.mouseSpeed);
		PutB("Interface", "SaleToasts", v.toasts);
		PutB("Interface", "WebLedger", v.webLedger);
		PutB("Interface", "Pictures", v.pictures);
		PutB("Interface", "Animations", v.motion);
		PutI("Interface", "Look", v.webStyle);
		PutB("Debug", "WalkGrid", v.debugGrid);
		PutB("Debug", "LogInput", v.logInput);
		PutB("Debug", "LogCustomers", v.logCustomers);
		PutB("Debug", "LogChatter", v.logChatter);
	}

	namespace
	{
		// DirectInput scan codes, as a keyboard has them
		const std::map<int, const char*>& KeyTable()
		{
			static const std::map<int, const char*> s_names = { { 0x01, Lang::N("Esc") }, { 0x02, "1" }, { 0x03, "2" }, { 0x04, "3" }, { 0x05, "4" },
			{ 0x06, "5" }, { 0x07, "6" }, { 0x08, "7" }, { 0x09, "8" }, { 0x0A, "9" }, { 0x0B, "0" }, { 0x0C, "-" }, { 0x0D, "=" },
			{ 0x0E, Lang::N("Backspace") }, { 0x0F, Lang::N("Tab") }, { 0x10, "Q" }, { 0x11, "W" }, { 0x12, "E" }, { 0x13, "R" }, { 0x14, "T" }, { 0x15, "Y" },
			{ 0x16, "U" }, { 0x17, "I" }, { 0x18, "O" }, { 0x19, "P" }, { 0x1A, "[" }, { 0x1B, "]" }, { 0x1C, Lang::N("Enter") }, { 0x1D, Lang::N("Left Ctrl") },
			{ 0x1E, "A" }, { 0x1F, "S" }, { 0x20, "D" }, { 0x21, "F" }, { 0x22, "G" }, { 0x23, "H" }, { 0x24, "J" }, { 0x25, "K" }, { 0x26, "L" },
			{ 0x27, ";" }, { 0x28, "'" }, { 0x29, "`" }, { 0x2A, Lang::N("Left Shift") }, { 0x2B, "\\" }, { 0x2C, "Z" }, { 0x2D, "X" }, { 0x2E, "C" },
			{ 0x2F, "V" }, { 0x30, "B" }, { 0x31, "N" }, { 0x32, "M" }, { 0x33, "," }, { 0x34, "." }, { 0x35, "/" }, { 0x36, Lang::N("Right Shift") },
			{ 0x37, Lang::N("Num *") }, { 0x38, Lang::N("Left Alt") }, { 0x39, Lang::N("Space") }, { 0x3A, Lang::N("Caps Lock") }, { 0x3B, "F1" }, { 0x3C, "F2" }, { 0x3D, "F3" },
			{ 0x3E, "F4" }, { 0x3F, "F5" }, { 0x40, "F6" }, { 0x41, "F7" }, { 0x42, "F8" }, { 0x43, "F9" }, { 0x44, "F10" }, { 0x45, Lang::N("Num Lock") },
			{ 0x46, Lang::N("Scroll Lock") }, { 0x47, Lang::N("Num 7") }, { 0x48, Lang::N("Num 8") }, { 0x49, Lang::N("Num 9") }, { 0x4A, Lang::N("Num -") }, { 0x4B, Lang::N("Num 4") }, { 0x4C, Lang::N("Num 5") },
			{ 0x4D, Lang::N("Num 6") }, { 0x4E, Lang::N("Num +") }, { 0x4F, Lang::N("Num 1") }, { 0x50, Lang::N("Num 2") }, { 0x51, Lang::N("Num 3") }, { 0x52, Lang::N("Num 0") }, { 0x53, Lang::N("Num .") },
			{ 0x57, "F11" }, { 0x58, "F12" }, { 0x9C, Lang::N("Num Enter") }, { 0x9D, Lang::N("Right Ctrl") }, { 0xB5, Lang::N("Num /") }, { 0xB8, Lang::N("Right Alt") },
			{ 0xC7, Lang::N("Home") }, { 0xC8, Lang::N("Up") }, { 0xC9, Lang::N("Page Up") }, { 0xCB, Lang::N("Left") }, { 0xCD, Lang::N("Right") }, { 0xCF, Lang::N("End") }, { 0xD0, Lang::N("Down") },
			{ 0xD1, Lang::N("Page Down") }, { 0xD2, Lang::N("Insert") }, { 0xD3, Lang::N("Delete") } };
			return s_names;
		}
	}

	const char* KeyName(int a_scan)
	{
		if (a_scan <= 0) {
			return Lang::T("Unbound");
		}
		const auto& t = KeyTable();
		const auto  it = t.find(a_scan);
		return it != t.end() ? Lang::T(it->second) : "?";
	}

	std::vector<std::pair<int, const char*>> AllKeys()
	{
		std::vector<std::pair<int, const char*>> out;
		for (const auto& [code, name] : KeyTable()) {
			if (code != 0x01) {  // not Esc
				out.emplace_back(code, Lang::T(name));
			}
		}
		return out;
	}

	namespace
	{
		bool g_wasDown[256]{};
	}

	void ResetKeyPoll()
	{
		for (int vk = 0; vk < 256; ++vk) {
			g_wasDown[vk] = (::GetAsyncKeyState(vk) & 0x8000) != 0;
		}
	}

	int PollKeyPress()
	{
		int found = -1;
		for (int vk = 0x08; vk < 0xFF; ++vk) {
			if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2 || vk == VK_SHIFT ||
				vk == VK_CONTROL || vk == VK_MENU) {
				continue;  // the mouse, and the either-side modifiers (their left / right keys are read instead)
			}
			const bool down = (::GetAsyncKeyState(vk) & 0x8000) != 0;
			const bool pressed = down && !g_wasDown[vk];
			g_wasDown[vk] = down;
			if (!pressed || found >= 0) {
				continue;
			}
			// the key's scan code, as DirectInput numbers it (extended keys have 0x80 added)
			const UINT sc = ::MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC_EX);
			if (!sc) {
				continue;
			}
			int code = static_cast<int>(sc & 0xFF);
			if ((sc & 0xFF00) == 0xE000) {
				code |= 0x80;
			}
			// the arrows, Insert, Delete, Home, End, Page Up and Down share scan codes with the number pad: Windows
			// tells them apart only by the virtual key
			switch (vk) {
			case VK_UP: code = 0xC8; break;
			case VK_DOWN: code = 0xD0; break;
			case VK_LEFT: code = 0xCB; break;
			case VK_RIGHT: code = 0xCD; break;
			case VK_INSERT: code = 0xD2; break;
			case VK_DELETE: code = 0xD3; break;
			case VK_HOME: code = 0xC7; break;
			case VK_END: code = 0xCF; break;
			case VK_PRIOR: code = 0xC9; break;
			case VK_NEXT: code = 0xD1; break;
			case VK_DIVIDE: code = 0xB5; break;
			case VK_RCONTROL: code = 0x9D; break;
			case VK_RMENU: code = 0xB8; break;
			default: break;
			}
			found = code;
		}
		return found;
	}

	namespace
	{
		std::array<std::atomic<bool>, 256> g_padHeld{};
	}

	void PadHold(int a_scan, bool a_on)
	{
		if (a_scan > 0 && a_scan < 256) {
			g_padHeld[a_scan] = a_on;
		}
	}

	bool IsHeld(int a_scan)
	{
		if (a_scan <= 0) {
			return false;
		}
		if (a_scan < 256 && g_padHeld[a_scan].load()) {
			return true;
		}
		UINT vk = 0;
		switch (a_scan) {  // the keys that share scan codes with the number pad
		case 0xC8: vk = VK_UP; break;
		case 0xD0: vk = VK_DOWN; break;
		case 0xCB: vk = VK_LEFT; break;
		case 0xCD: vk = VK_RIGHT; break;
		case 0xD2: vk = VK_INSERT; break;
		case 0xD3: vk = VK_DELETE; break;
		case 0xC7: vk = VK_HOME; break;
		case 0xCF: vk = VK_END; break;
		case 0xC9: vk = VK_PRIOR; break;
		case 0xD1: vk = VK_NEXT; break;
		default:
			vk = ::MapVirtualKeyA(static_cast<UINT>((a_scan & 0x7F) | ((a_scan & 0x80) ? 0xE000 : 0)), MAPVK_VSC_TO_VK_EX);
			break;
		}
		return vk && (::GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
	}
}
