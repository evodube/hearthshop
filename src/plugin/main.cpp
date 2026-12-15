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

	void HandleKeys(RE::InputEvent* const* a_event)
	{
		if (!a_event || !InGame()) {
			return;
		}
		for (auto* e = *a_event; e; e = e->next) {
			auto* btn = e->AsButtonEvent();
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
