// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Bard.h"

#include "Customers.h"
#include "EspIds.h"
#include "Lang.h"
#include "Shops.h"
#include "World.h"

namespace Bard
{
	namespace
	{
		constexpr RE::FormID kBardSongs = 0x00074A55;  // Skyrim.esm: BardSongs (BardSongsScript: PlaySong, StopAllSongs)

		int   g_playingShop = 0;    // the shop whose bard was set playing (0: none)
		float g_startIn = 0.0f;     // seconds till they start (once they're stood in their place)
		bool  g_pending = false;    // (to be set playing, once g_startIn's run out)
		float g_checkIn = 0.0f;

		template <class... Args>
		bool CallSongs(const char* a_fn, Args... a_args)
		{
			auto* q = RE::TESForm::LookupByID<RE::TESQuest>(kBardSongs);
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!q || !policy) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, q);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			auto*                                                    args = RE::MakeFunctionArguments(std::move(a_args)...);
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm->DispatchMethodCall2(handle, "BardSongsScript", a_fn, args, none);
		}

		RE::TESNPC* BaseOf(int a_which)
		{
			if (a_which < 0 || a_which >= static_cast<int>(std::size(EspIds::kBards)) || !EspIds::kBards[a_which].npc) {
				return nullptr;
			}
			return RE::TESForm::LookupByID<RE::TESNPC>(World::Ours(EspIds::kBards[a_which].npc));
		}

		RE::Actor* RefOf(const Shops::Shop& a_s)
		{
			auto* a = a_s.bardRef ? RE::TESForm::LookupByID<RE::Actor>(a_s.bardRef) : nullptr;
			auto* base = BaseOf(a_s.bard);
			if (!a || !base || a->IsDeleted() || a->IsDead() || a->GetActorBase() != base) {
				return nullptr;
			}
			return a;
		}

		void Stop()
		{
			if (g_playingShop) {
				CallSongs("StopAllSongs");
				spdlog::info("Bard: stopped playing (you left the tavern, or they were let go)");
			}
			g_playingShop = 0;
			g_pending = false;
		}
	}

	bool Is(const RE::Actor* a_actor)
	{
		const auto* base = a_actor ? a_actor->GetActorBase() : nullptr;
		if (!base) {
			return false;
		}
		for (int i = 0; i < static_cast<int>(std::size(EspIds::kBards)); ++i) {
			if (base == BaseOf(i)) {
				return true;
			}
		}
		return false;
	}

	std::string VoiceOf(int a_which)
	{
		auto*       npc = BaseOf(a_which);
		auto*       vt = npc ? static_cast<RE::TESActorBaseData*>(npc)->voiceType : nullptr;
		const char* id = vt ? vt->GetFormEditorID() : nullptr;
		return id ? id : "";
	}

	std::vector<std::string> SongsOf(int a_which)
	{
		// (as BardSongsScript picks: the young eager voices sing Ragnar the Red in place of the one their voice hasn't;
		// every bard The Tale of the Tongues once Alduin's gone, and the lute, flute and drum tunes)
		const auto v = VoiceOf(a_which);
		std::vector<std::string> out;
		if (v == "FemaleYoungEager") {
			out = { "Ragnar the Red", "The Dragonborn Comes" };
		} else if (v == "MaleYoungEager") {
			out = { "Ragnar the Red", "The Age of Aggression" };
		} else {
			out = { "The Dragonborn Comes", "The Age of Aggression" };
		}
		out.emplace_back("The Tale of the Tongues");
		return out;
	}

	bool Hire(Shops::Shop& a_s, int a_which, std::string& a_why)
	{
		auto* base = BaseOf(a_which);
		if (a_s.kind != sim::ShopKind::Tavern) {
			a_why = Lang::T("Only a tavern has a bard");
			return false;
		}
		if (!base) {
			a_why = Lang::T("That bard isn't in Hearthshop.esp: is it out of date?");
			return false;
		}
		if (a_s.bard == a_which) {
			a_why = Lang::T("They're playing here already");
			return false;
		}
		auto*     player = RE::PlayerCharacter::GetSingleton();
		const int purse = player ? static_cast<int>(player->GetGoldAmount()) : 0;
		const int fromYou = (std::min)(purse, kFee);
		const int fromTill = kFee - fromYou;
		if (fromTill > a_s.till) {
			a_why = Lang::F("{gold} gold to take them on: not enough in your purse and the till", fmt::arg("gold", kFee));
			return false;
		}
		if (a_s.bard >= 0) {
			LetGo(a_s);  // (one at a time: the other goes)
		}
		a_s.till -= fromTill;
		if (fromYou > 0 && player) {
			player->RemoveItem(World::Gold(), fromYou, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		a_s.bard = a_which;
		a_s.bardRef = 0;
		const char* name = EspIds::kBards[a_which].name;
		Shops::AddLog(a_s, Lang::F("{name} hired to play", fmt::arg("name", name)), -kFee);
		World::Notify(Lang::F("{name} will play at {shop}", fmt::arg("name", name), fmt::arg("shop", a_s.name)));
		spdlog::info("Bard: {} hired at {} ({} gold: {} from your purse, {} from the till); voice {}", name, a_s.name, kFee, fromYou, fromTill, VoiceOf(a_which));
		g_playingShop = 0;  // (in now: put in their place and started on the next look)
		return true;
	}

	void LetGo(Shops::Shop& a_s)
	{
		if (a_s.bard < 0) {
			return;
		}
		if (g_playingShop == a_s.id) {
			Stop();
		}
		if (auto* a = RefOf(a_s)) {
			World::Remove(a);
		}
		spdlog::info("Bard: {} let go from {}", EspIds::kBards[a_s.bard].name, a_s.name);
		Shops::AddLog(a_s, Lang::F("{name} let go", fmt::arg("name", EspIds::kBards[a_s.bard].name)), 0);
		a_s.bard = -1;
		a_s.bardRef = 0;
	}

	void Forget()
	{
		g_playingShop = 0;
		g_pending = false;
	}

	void Tick(float a_dt)
	{
		auto* s = Shops::Current();
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cell = player ? player->GetParentCell() : nullptr;
		const bool here = s && s->kind == sim::ShopKind::Tavern && s->bard >= 0 && !s->packed && cell && cell->IsInteriorCell();
		if (!here) {
			if (g_playingShop) {
				Stop();
			}
			return;
		}
		g_startIn -= a_dt;
		if ((g_checkIn -= a_dt) > 0.0f) {
			return;
		}
		g_checkIn = 1.0f;
		auto* a = RefOf(*s);
		if (!a || a->GetParentCell() != cell) {
			// (in the room, where they stand to play: made the first time, else brought in)
			RE::NiPoint3 at;
			float        yaw = 0.0f;
			if (!Customers::StageSpot(*s, at, yaw)) {
				return;  // (the room's floor plan isn't in yet: on the next look)
			}
			if (!a) {
				auto* placed = World::Place(player, BaseOf(s->bard), true);
				a = placed ? placed->As<RE::Actor>() : nullptr;
				if (!a) {
					spdlog::warn("Bard: {} couldn't be placed in {}", EspIds::kBards[s->bard].name, s->name);
					return;
				}
				s->bardRef = a->GetFormID();
				spdlog::info("Bard: {} ({:08X}) made, in {}", EspIds::kBards[s->bard].name, a->GetFormID(), s->name);
			} else {
				a->MoveTo(player);
			}
			World::MoveRef(a, at, yaw);
			g_playingShop = 0;
			spdlog::info("Bard: {} to their place in {} ({:.0f},{:.0f},{:.0f})", EspIds::kBards[s->bard].name, s->name, at.x, at.y, at.z);
		}
		if (g_playingShop != s->id) {
			g_playingShop = s->id;
			g_startIn = 4.0f;  // (a moment to settle in: then the first song)
			g_pending = true;
			return;
		}
		if (g_pending && g_startIn <= 0.0f) {
			g_pending = false;
			// as the game's own bards are set playing (Karita's package: PlaySong(her, "Any", continuous, any song, change
			// settings)): song after song, tune after tune, while you're here
			const bool ok = CallSongs("PlaySong", static_cast<RE::TESObjectREFR*>(a), RE::BSFixedString("Any"), true, static_cast<std::int32_t>(0), true);
			spdlog::info("Bard: {} {} playing in {} (voice {})", EspIds::kBards[s->bard].name, ok ? "set" : "couldn't be set", s->name, VoiceOf(s->bard));
		}
	}
}
