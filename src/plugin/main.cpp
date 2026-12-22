// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube
//
// This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the
// License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
// even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
// General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program (LICENSE.txt).
// If not, see <https://www.gnu.org/licenses/>.

#include "Hub.h"
#include "Chatter.h"
#include "Config.h"
#include "Customers.h"
#include "Flyers.h"
#include "Display.h"
#include "Ledger.h"
#include "Menu.h"
#include "Overlay.h"
#include "Perf.h"
#include "Pictures.h"
#include "Placement.h"
#include "Workshop.h"
#include "Goods.h"
#include "Shops.h"
#include "World.h"
#include "Staff.h"
#include "Bard.h"
#include "Cook.h"
#include "Talk.h"
#include "Terrain.h"
#include "WebUi.h"

// One DLL for every version: CommonLibSSE-NG built for SE and AE, every game address taken from Address Library by
// ID, and the plugin declared version-independent, so it loads on 1.5.97, every 1.6 release and 1.7.x, Steam and GOG.
namespace
{
	void SetupLog()
	{
		auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		*path /= "Hearthshop.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("global log", std::move(sink));
		log->set_level(spdlog::level::info);
		// (written out every second, and at once for a warning or worse: flushed at every line, a busy shop's few
		// lines a second each went to the disk while the frame waited)
		log->flush_on(spdlog::level::warn);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
		spdlog::flush_every(std::chrono::seconds(1));
	}

	void LogEnvironment()
	{
		const auto ver = REL::Module::get().version();
		spdlog::info("Game version {} ({})", ver.string("."sv), REL::Module::IsAE() ? "AE" : (REL::Module::IsSE() ? "SE" : "other"));
	}

	// ------------------------------------------------------------------ Present hook (as in Hearthcooking)
	using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
	PresentFn         g_originalPresent = nullptr;
	std::atomic<bool> g_presentDisabled{ false };

	void SafeOnPresent(IDXGISwapChain* a_sc)
	{
		__try {
			Overlay::OnPresent(a_sc);
		} __except (Overlay::SehFilter(GetExceptionInformation(), "OnPresent")) {
			g_presentDisabled = true;
		}
	}

	// The Magelight pages' turn on the game's thread, once a frame (the game paused under the ledger too: the player's
	// update, below, stops then)
	std::atomic<bool> g_webTickQueued{ false };
	std::atomic<bool> g_webTickDisabled{ false };

	void SafeWebTick()
	{
		__try {
			WebUi::Tick();
		} __except (Overlay::SehFilter(GetExceptionInformation(), "WebUi::Tick")) {
			g_webTickDisabled = true;
		}
	}

	HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* a_sc, UINT a_sync, UINT a_flags)
	{
		if (!g_webTickDisabled && !g_webTickQueued.exchange(true)) {
			SKSE::GetTaskInterface()->AddTask([] {
				g_webTickQueued = false;
				if (!g_webTickDisabled) {
					SafeWebTick();
				}
			});
		}
		if (!g_presentDisabled) {
			SafeOnPresent(a_sc);
		}
		return g_originalPresent(a_sc, a_sync, a_flags);
	}

	bool PatchPresentSlot(IDXGISwapChain* a_sc)
	{
		auto** vtable = *reinterpret_cast<void***>(a_sc);
		if (vtable[8] == reinterpret_cast<void*>(&HookedPresent)) {
			return true;
		}
		DWORD old = 0;
		if (!::VirtualProtect(&vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
			spdlog::error("VirtualProtect failed ({})", ::GetLastError());
			return false;
		}
		g_originalPresent = reinterpret_cast<PresentFn>(vtable[8]);
		vtable[8] = reinterpret_cast<void*>(&HookedPresent);
		::VirtualProtect(&vtable[8], sizeof(void*), old, &old);
		return true;
	}

	bool SafeInstallPresentHook()
	{
		__try {
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			auto* sc = renderer ? reinterpret_cast<IDXGISwapChain*>(renderer->GetRuntimeData().renderWindows[0].swapChain) : nullptr;
			return sc && PatchPresentSlot(sc);
		} __except (Overlay::SehFilter(GetExceptionInformation(), "InstallPresentHook")) {
			return false;
		}
	}

	// ------------------------------------------------------------------ every frame the game runs (the player's update)
	std::atomic<bool> g_tickDisabled{ false };

	void Tick(float a_dt)
	{
		const float dt = std::clamp(a_dt, 0.0f, 0.25f);
		{
			Perf::Timed t("Hearthshop's frame (all of it)");
			{
				Perf::Timed u("shops: travel, map markers, trade away (each frame)");
				Shops::Tick(dt);
			}
			{
				Perf::Timed u("placing (each frame)");
				Placement::Tick(dt);
			}
			{
				Perf::Timed u("workshop bar (each frame)");
				Workshop::Tick(dt);
				Workshop::PoseTick(dt);
			}
			{
				Perf::Timed u("goods (each frame)");
				Goods::Tick(dt);
				Goods::TickTaken(dt);
			}
			Customers::Tick(dt);
			Display::Tick(dt);
			Display::KeepLids();
			Staff::Tick(dt);
			{
				Perf::Timed u("bard (each frame)");
				Bard::Tick(dt);
				Cook::Tick(dt);
			}
			{
				Perf::Timed u("flyers (each frame)");
				Flyers::Tick(dt);
			}
			{
				Perf::Timed u("talk (each frame)");
				Chatter::Tick(dt);
			}
			{
				Perf::Timed u("ground (each frame)");
				Terrain::Tick(dt);
			}
			Overlay::SetHud(Placement::Active() || Workshop::IsOpen());  // (the placing hints, or the workshop bar)
			{
				Perf::Timed u("ledger (each frame)");
				Ledger::Tick();
			}
		}
		// a minute's account in the log: where you were, the game's frames, each piece of Hearthshop's work
		static double        s_since = 0.0, s_frameMs = 0.0, s_worst = 0.0;
		static std::uint32_t s_frames = 0;
		s_since += a_dt;
		s_frameMs += a_dt * 1000.0;
		s_worst = (std::max)(s_worst, static_cast<double>(a_dt) * 1000.0);
		++s_frames;
		if (s_since >= 60.0) {
			std::string where = "in a menu or loading";
			auto*       player = RE::PlayerCharacter::GetSingleton();
			auto*       cell = player ? player->GetParentCell() : nullptr;
			bool        outside = false;
			if (auto* sh = Shops::Furnishing(&outside)) {
				where = outside ? fmt::format("outside, in {}'s yard", sh->name) : fmt::format("in {}", sh->name);
			} else if (cell) {
				where = cell->IsExteriorCell() ? "outside" : "indoors, not in a shop";
				if (cell->IsExteriorCell() && player) {
					float best = FLT_MAX;
					const Shops::Shop* closest = nullptr;
					for (const auto& sh : Shops::All()) {
						if (auto* b = World::ByID(sh.building); b && b->GetWorldspace() == player->GetWorldspace()) {
							if (const float d = b->GetPosition().GetDistance(player->GetPosition()); d < best) {
								best = d;
								closest = &sh;
							}
						}
					}
					if (closest) {
						where += fmt::format(", {:.0f} m from {}", best / 70.0f, closest->name);
					}
				}
			}
			Perf::Report(where, s_since, s_frames, s_frameMs, s_worst, Terrain::Stats());
			s_since = s_frameMs = s_worst = 0.0;
			s_frames = 0;
		}
	}

	void SafeTick(float a_dt)
	{
		__try {
			Tick(a_dt);
		} __except (Overlay::SehFilter(GetExceptionInformation(), "Tick")) {
			g_tickDisabled = true;
		}
	}

	struct PlayerUpdate
	{
		static void thunk(RE::PlayerCharacter* a_this, float a_delta)
		{
			func(a_this, a_delta);
			if (!g_tickDisabled) {
				SafeTick(a_delta);
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void InstallUpdateHook()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdate::func = vtbl.write_vfunc(0xAD, PlayerUpdate::thunk);
		spdlog::info("Update hook installed");
	}

	// ------------------------------------------------------------------ the keys while playing (not in a menu)
	bool InGame()
	{
		auto* ui = RE::UI::GetSingleton();
		return ui && !ui->GameIsPaused() && !ui->IsMenuOpen(RE::Console::MENU_NAME) && !Ledger::IsOpen() && !Overlay::IsOpen();
	}

	bool Building();

	// ------------------------------------------------------------------ a controller (Settings: Controller)
	// Building (the workshop bar up, or something being placed), as the keyboard's keys: the D-pad the bar's arrows
	// (up: open a group, take the piece out, and raise it; down: back, and lower it; left and right: the cards), A
	// pick up the piece aimed at or put down the one in hand, B back or put it back, the bumpers turn it, the triggers
	// bring it nearer or further, Y flip it, the right stick's click flip it on its side, X held free placement, the
	// left stick's click held turn finely, Back put the piece aimed at away (twice). Back held (1 s): the bar shut,
	// or (not building) the ledger; a tap of it not building is the game's own (Wait), given back to it
	namespace Pad
	{
		using Key = RE::BSWin32GamepadDevice::Key;
		constexpr float kHoldFor = 0.8f;
		bool            g_backFired = false;
		std::map<std::uint32_t, float> g_repeatAt;

		// Hearthshop's own: building, all the buttons it uses (Start and the sticks the game's); not building, Back
		bool Ours(std::uint32_t a_code, bool a_building)
		{
			if (!Config::Get().pad) {
				return false;
			}
			if (a_building) {
				return a_code != Key::kStart;
			}
			auto* cm = RE::ControlMap::GetSingleton();
			return a_code == Key::kBack && InGame() && cm && cm->GetMappedKey("Wait", RE::INPUT_DEVICE::kGamepad) == Key::kBack;
		}

		void Press(int a_scan)
		{
			if (a_scan <= 0) {
				return;
			}
			if (!Workshop::OnKey(a_scan) && Placement::Active()) {
				Placement::OnKey(a_scan);
			}
		}

		void Handle(RE::ButtonEvent* a_b)
		{
			if (!Config::Get().pad || !a_b) {
				return;
			}
			const auto  code = a_b->GetIDCode();
			const bool  down = a_b->IsDown(), held = a_b->IsHeld(), up = a_b->IsUp();
			const float dur = a_b->HeldDuration();
			const bool  building = Building();
			const auto& c = Config::Get();
			if (code == Key::kBack) {
				if (down) {
					g_backFired = false;
				}
				if (held && !g_backFired && dur >= kHoldFor) {
					g_backFired = true;
					if (Workshop::IsOpen()) {
						Workshop::Close();
					} else if (Placement::Active()) {
						Placement::Cancel();
					} else {
						Ledger::Toggle();
					}
				}
				if (up && !g_backFired) {
					if (building) {
						Press(c.barRemoveKey);  // (the piece aimed at put away: twice)
					} else if (Ours(code, false)) {
						Overlay::ReplayPad(code);  // (a tap: the game's own, Wait)
					}
				}
				return;
			}
			if (!building) {
				return;
			}
			// a button held: once, then again and again after a moment
			auto repeat = [&](auto&& a_do) {
				if (down) {
					a_do();
					g_repeatAt[code] = 0.4f;
				} else if (held && dur >= g_repeatAt[code]) {
					a_do();
					g_repeatAt[code] = dur + 0.1f;
				}
			};
			auto hold = [&](int a_scan) { Config::PadHold(a_scan, !up && (down || held)); };
			switch (code) {
			case Key::kUp:
				hold(c.raiseKey);
				if (down) {
					Press(c.barOpenKey);
				}
				break;
			case Key::kDown:
				hold(c.lowerKey);
				if (down) {
					Press(c.barBackKey);
				}
				break;
			case Key::kLeft:
				repeat([&] { Press(c.barLeftKey); });
				break;
			case Key::kRight:
				repeat([&] { Press(c.barRightKey); });
				break;
			case Key::kA:
				if (down) {
					if (Workshop::IsOpen() && !Placement::Active() && Workshop::Get().target) {
						auto*     cm = RE::ControlMap::GetSingleton();
						const int pickUp = c.barPickUpKey > 0 ? c.barPickUpKey : cm ? static_cast<int>(cm->GetMappedKey("Activate", RE::INPUT_DEVICE::kKeyboard)) : 0x12;
						Press(pickUp);  // (the piece aimed at: picked up to move)
					} else if (!Workshop::OnMouse(0)) {
						Placement::OnMouse(0);
					}
				}
				break;
			case Key::kB:
				if (down && !Workshop::OnMouse(1) && Placement::Active()) {
					Placement::OnMouse(1);
				}
				break;
			case Key::kLeftShoulder:
				repeat([] { Placement::OnWheel(-1.0f); });
				break;
			case Key::kRightShoulder:
				repeat([] { Placement::OnWheel(1.0f); });
				break;
			case Key::kLeftTrigger:
				repeat([] { Placement::Nudge(-1.0f); });
				break;
			case Key::kRightTrigger:
				repeat([] { Placement::Nudge(1.0f); });
				break;
			case Key::kY:
				if (down) {
					Press(c.flipKey);
				}
				break;
			case Key::kRightThumb:
				if (down) {
					Press(c.sideFlipKey);
				}
				break;
			case Key::kX:
				hold(c.freeKey);
				break;
			case Key::kLeftThumb:
				hold(c.fineKey);
				break;
			default:
				break;
			}
		}
	}

	void HandleKeys(RE::InputEvent* const* a_event)
	{
		if (!a_event || !InGame()) {
			return;
		}
		for (auto* e = *a_event; e; e = e->next) {
			auto* btn = e->AsButtonEvent();
			if (btn && e->GetDevice() == RE::INPUT_DEVICE::kGamepad) {
				Pad::Handle(btn);
				continue;
			}
			if (!btn || !btn->IsDown()) {
				continue;
			}
			const auto code = static_cast<int>(btn->GetIDCode());
			if (e->GetDevice() == RE::INPUT_DEVICE::kKeyboard) {
				if (Workshop::OnKey(code)) {
					// (the workshop bar's)
				} else if (Placement::Active()) {
					Placement::OnKey(code);  // turning it, or the ledger key / Esc to give up
				} else if (Config::Get().workshopKey > 0 && code == Config::Get().workshopKey) {
					Workshop::Open();
				} else if (auto* cm = RE::ControlMap::GetSingleton();
						   cm && code == static_cast<int>(cm->GetMappedKey("Activate", RE::INPUT_DEVICE::kKeyboard))) {
					// a display case of yours, aimed at: its lid up or down (an activator with the game's own "Open"
					// prompt: the game does nothing else with it)
					RE::NiPoint3 cp, cd;
					World::Hit   h;
					if (World::Camera(cp, cd) && World::Ray(cp, cp + cd * 300.0f, h, RE::PlayerCharacter::GetSingleton()) && h.ref) {
						for (const auto& s : Shops::All()) {
							if (std::find(s.furniture.begin(), s.furniture.end(), h.ref->GetFormID()) != s.furniture.end()) {
								Display::ToggleLid(h.ref);
								break;
							}
						}
					}
				} else if (Config::Get().ledgerKey > 0 && code == Config::Get().ledgerKey && Ledger::KeyEnabled()) {
					Ledger::Toggle();  // (not while Hearthhub's launcher has the key: it opens the ledger then)
				}
			} else if (e->GetDevice() == RE::INPUT_DEVICE::kMouse) {
				using MouseKey = RE::BSWin32MouseDevice::Key;
				if (code == MouseKey::kWheelUp || code == MouseKey::kWheelDown) {
					Placement::OnWheel(code == MouseKey::kWheelUp ? 1.0f : -1.0f);
				} else if (code <= 2) {  // left, right, middle
					if (!Workshop::OnMouse(code)) {
						Placement::OnMouse(code);
					}
				}
			}
		}
	}

	class KeySink final : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!Overlay::Filtering()) {  // (building: handed every key already, before the rest were filtered out)
				HandleKeys(a_event);
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ building: other mods' hotkeys held off
	// (the workshop bar up, or something being placed, in the game: not in a menu, which has its keys as ever)
	bool Building() { return InGame() && (Placement::Active() || Workshop::IsOpen()); }

	// a key the game itself has while building: one its own controls are on (walking, jumping, the menus, Esc, the
	// console), and none of Hearthshop's (its key wins: Left Ctrl turning finely didn't sneak as well)
	bool GameKeeps(std::uint32_t a_code)
	{
		if (a_code >= 256) {
			return false;
		}
		const auto& c = Config::Get();
		for (const int k : { c.ledgerKey, c.rotateLeftKey, c.rotateRightKey, c.raiseKey, c.lowerKey, c.lookKey, c.flipKey, c.sideFlipKey, c.placeKey, c.cancelKey,
				 c.nearerKey, c.furtherKey, c.fineKey, c.scaleUpKey, c.scaleDownKey, c.wheelMoveKey, c.freeKey, c.workshopKey, c.barLeftKey, c.barRightKey, c.barOpenKey,
				 c.barBackKey, c.barPickUpKey, c.barRemoveKey, c.barDressKey, c.barPoseKey, 0x0E }) {  // (Backspace: the bar's back too)
			if (k > 0 && static_cast<std::uint32_t>(k) == a_code) {
				return false;
			}
		}
		// the game's controls' keys, looked up afresh every 2 s (the player may rebind them)
		static std::array<bool, 256> s_game{};
		static auto                  s_at = std::chrono::steady_clock::time_point{};
		if (const auto now = std::chrono::steady_clock::now(); now - s_at > std::chrono::seconds(2)) {
			s_at = now;
			s_game.fill(false);
			s_game[0x01] = s_game[0x29] = s_game[0xB7] = true;  // (Esc, the console's key, Print Screen: always)
			if (auto* cm = RE::ControlMap::GetSingleton()) {
				static constexpr const char* kControls[] = { "Forward", "Back", "Strafe Left", "Strafe Right", "Move", "Look", "Activate", "Ready Weapon",
					"Tween Menu", "Toggle POV", "Zoom Out", "Zoom In", "Jump", "Sprint", "Shout", "Sneak", "Run", "Toggle Always Run", "Auto-Move", "Favorites",
					"Hotkey1", "Hotkey2", "Hotkey3", "Hotkey4", "Hotkey5", "Hotkey6", "Hotkey7", "Hotkey8", "Quicksave", "Quickload", "Wait", "Journal", "Pause",
					"Screenshot", "Multi-Screenshot", "Console", "Quick Inventory", "Quick Magic", "Quick Stats", "Quick Map", "Left Attack/Block",
					"Right Attack/Block", "Left Equip", "Right Equip" };
				for (const char* name : kControls) {
					if (const auto k = cm->GetMappedKey(name, RE::INPUT_DEVICE::kKeyboard); k < 256) {
						s_game[k] = true;
					}
				}
			}
		}
		return s_game[a_code];
	}

	// ------------------------------------------------------------------ a shelf's inventory closed: lay it out again
	class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (!a_e || std::string_view(a_e->menuName.c_str()) != RE::ContainerMenu::MENU_NAME) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (a_e->opening) {
				RE::NiPointer<RE::TESObjectREFR> ref;
				RE::LookupReferenceByHandle(RE::ContainerMenu::GetTargetRefHandle(), ref);
				target_ = ref ? ref->GetFormID() : 0;
				if (Display::HasLid(ref.get())) {
					ref->PlayAnimation("Close", "Open");  // a display case: its lid lifts
				}
			} else if (target_) {
				const RE::FormID id = target_;
				target_ = 0;
				if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); Display::HasLid(r)) {
					r->PlayAnimation("Open", "Close");
				}
				SKSE::GetTaskInterface()->AddTask([id]() {
					if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); Workshop::IsMannequin(r)) {
						Workshop::Dressed(id);  // it wears what was put in it
						return;
					}
					if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) {
						for (const auto& s : Shops::All()) {
							if (std::find(s.furniture.begin(), s.furniture.end(), id) != s.furniture.end()) {
								Display::Refresh(r);
								break;
							}
						}
					}
				});
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		RE::FormID target_ = 0;
	};

	// ------------------------------------------------------------------ the co-save
	void SaveCb(SKSE::SerializationInterface* a_i)
	{
		Shops::Save(a_i);
		Display::Save(a_i);
		Customers::Save(a_i);
	}

	void LoadCb(SKSE::SerializationInterface* a_i)
	{
		Shops::Revert(a_i);
		Display::Revert();
		Customers::Revert();
		std::uint32_t type = 0, version = 0, length = 0;
		while (a_i->GetNextRecordInfo(type, version, length)) {
			switch (type) {
			case 'SHPS':
				Shops::LoadRecord(a_i, version);
				break;
			case 'DISP':
				Display::LoadRecord(a_i, version);
				break;
			case 'CUST':
				Customers::LoadRecord(a_i, version);
				break;
			default:
				spdlog::warn("Co-save: unknown record {:08X} skipped", type);
				break;
			}
		}
	}

	void RevertCb(SKSE::SerializationInterface* a_i)
	{
		Workshop::Close();
		Placement::Cancel();
		Staff::Forget();
		Bard::Forget();
		Cook::Forget();
		Shops::Revert(a_i);
		Terrain::Clear();
		Display::Revert();
		Customers::Revert();
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			Menu::Register();
			Hub::Register();  // Hearthhub's launcher, if it's installed (every plugin is loaded by now)
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			Lang::Load();  // (before anything's said, and before the ledger's fonts)
			Ledger::Register();
			WebUi::Startup();  // (Magelight wants its mods registered by kDataLoaded at the latest)
			Shops::OnDataLoaded();
			Display::Install();
			Terrain::Install();
			Overlay::WatchSteamOverlay();
			InstallUpdateHook();
			Customers::InstallServeHooks();  // (talking to a customer waiting at the counter serves them)
			Flyers::Install();               // (a flyer's text, and the line to give one)
			Cook::Install();                 // (what you pay the tavern's cook or hand goes in the till)
			Chatter::Install();              // (the chatter log: each line said, to its subtitle going)
			Talk::Index();                   // (which of the shops' lines each voice has: from the voice archives)
			if (auto* ui = RE::UI::GetSingleton()) {
				static MenuSink s_menus;
				ui->AddEventSink<RE::MenuOpenCloseEvent>(&s_menus);
			}
			if (SafeInstallPresentHook()) {
				spdlog::info("Present hook installed");
			} else {
				spdlog::error("Could not install the Present hook - the ledger will not appear");
			}
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			Goods::Loaded();  // (held again, and none forgotten before the room's in)
			SKSE::GetTaskInterface()->AddTask([]() { Shops::Repair(); });
			[[fallthrough]];
		case SKSE::MessagingInterface::kNewGame:
			Flyers::GameLoaded();
			{
				static bool s_drawn = false;  // (once a session: every catalog piece has its picture, none missing)
				if (!s_drawn) {
					s_drawn = true;
					SKSE::GetTaskInterface()->AddTask([]() { Pictures::DrawCatalog(); });
				}
			}
			Talk::GameLoaded();
			{
				static bool s_input = false;
				if (!s_input) {
					s_input = true;
					if (!Overlay::InstallInputSink()) {
						spdlog::error("Could not register for input events");
					}
					static KeySink s_keys;
					if (auto* mgr = RE::BSInputDeviceManager::GetSingleton()) {
						mgr->AddEventSink<RE::InputEvent*>(&s_keys);
					}
					Overlay::SetBuildInput(&Building, &HandleKeys, &GameKeeps);
					Overlay::SetPadOurs(&Pad::Ours);
				}
			}
			break;
		case SKSE::MessagingInterface::kSaveGame:
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	spdlog::info("Hearthshop {} loaded", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string("."sv));
	LogEnvironment();
	SKSE::AllocTrampoline(128);
	Config::Load();
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID('HSHP');
		ser->SetSaveCallback(SaveCb);
		ser->SetLoadCallback(LoadCb);
		ser->SetRevertCallback(RevertCb);
	}
	if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		spdlog::error("Could not register with the SKSE messaging interface");
		return false;
	}
	return true;
}
