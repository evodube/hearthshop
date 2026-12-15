// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Cook.h"

#include "Config.h"
#include "EspIds.h"
#include "Lang.h"
#include "Pictures.h"
#include "Shops.h"
#include "Staff.h"
#include "World.h"

#include <unordered_set>

namespace Cook
{
	namespace
	{
		constexpr RE::FormID kJobInnkeeper = 0x0005091B;  // Skyrim.esm: JobInnkeeperFaction (the innkeepers' lines: buy, rumors)
		constexpr RE::FormID kJobMerchant = 0x00051596;   // Skyrim.esm: JobMerchantFaction
		constexpr RE::FormID kKitchenFire = 0xC63;        // the tavern room's kitchen fire (Hearthshop.esp, kept at this ID)
		constexpr RE::FormID kKitchenFire2 = 0xC64;       // (the other log of it: the hearth runs between them)

		float g_checkIn = 0.0f;
		float g_innIn = 0.0f;
		std::unordered_set<RE::FormID> g_inn;  // hands given the innkeeper's lines (taken off them again as they stop being the tavern's)

		int Today() { return static_cast<int>(std::floor(World::Hours() / 24.0)); }

		RE::TESNPC* BaseOf(int a_which)
		{
			if (a_which < 0 || a_which >= static_cast<int>(std::size(EspIds::kCooks)) || !EspIds::kCooks[a_which].npc) {
				return nullptr;
			}
			return RE::TESForm::LookupByID<RE::TESNPC>(World::Ours(EspIds::kCooks[a_which].npc));
		}

		RE::Actor* RefOf(const Shops::Shop& a_s)
		{
			auto* a = a_s.cookRef ? RE::TESForm::LookupByID<RE::Actor>(a_s.cookRef) : nullptr;
			auto* base = BaseOf(a_s.cook);
			if (!a || !base || a->IsDeleted() || a->IsDead() || a->GetActorBase() != base) {
				return nullptr;
			}
			return a;
		}

		RE::TESFaction* Vendor() { return EspIds::kTavernVendor ? RE::TESForm::LookupByID<RE::TESFaction>(World::Ours(EspIds::kTavernVendor)) : nullptr; }

		// The innkeeper's lines (the game's own: "What have you got for sale?", the rumors) and the tavern's wares: on,
		// for the tavern's hand; off again once she isn't
		void Innkeeper(RE::Actor* a_a, bool a_on)
		{
			auto* inn = RE::TESForm::LookupByID<RE::TESFaction>(kJobInnkeeper);
			auto* merchant = RE::TESForm::LookupByID<RE::TESFaction>(kJobMerchant);
			auto* vendor = Vendor();
			if (!a_a || !inn || !merchant || !vendor) {
				return;
			}
			const char* nm = a_a->GetDisplayFullName();
			if (a_on) {
				if (!a_a->IsInFaction(vendor)) {
					a_a->AddToFaction(inn, 0);
					a_a->AddToFaction(merchant, 0);
					a_a->AddToFaction(vendor, 0);
					spdlog::info("Cook: {} ({:08X}), the tavern's hand: the innkeeper's lines (buy food and drink, rumors)", nm ? nm : "?", a_a->GetFormID());
				}
				a_a->GetActorRuntimeData().vendorFaction = vendor;
				g_inn.insert(a_a->GetFormID());
			} else {
				if (a_a->IsInFaction(vendor)) {
					a_a->RemoveFromFaction(inn);
					a_a->RemoveFromFaction(merchant);
					a_a->RemoveFromFaction(vendor);
					spdlog::info("Cook: {} ({:08X}) no longer the tavern's hand: the innkeeper's lines taken off her", nm ? nm : "?", a_a->GetFormID());
				}
				if (a_a->GetActorRuntimeData().vendorFaction == vendor) {
					a_a->GetActorRuntimeData().vendorFaction = nullptr;
				}
				g_inn.erase(a_a->GetFormID());
			}
		}

		bool TavernHand(const RE::Actor* a_a, Shops::Shop** a_shop = nullptr)
		{
			if (!a_a) {
				return false;
			}
			for (auto& s : Shops::All()) {
				if (s.kind != sim::ShopKind::Tavern || s.packed) {
					continue;
				}
				for (const auto& h : s.hires) {
					if (h.actor == a_a->GetFormID()) {
						if (a_shop) {
							*a_shop = &s;
						}
						return true;
					}
				}
			}
			return false;
		}

		void InnkeepersCheck()
		{
			std::unordered_set<RE::FormID> want;
			for (auto& s : Shops::All()) {
				if (s.kind != sim::ShopKind::Tavern || s.packed) {
					continue;
				}
				for (const auto& h : s.hires) {
					if (auto* a = RE::TESForm::LookupByID<RE::Actor>(h.actor); a && !a->IsDead()) {
						Innkeeper(a, true);
						want.insert(h.actor);
					}
				}
			}
			// (no longer the tavern's: those this game gave the lines to, and anyone about with the tavern's wares who
			// isn't a cook or its hand, from a game saved before)
			std::vector<RE::Actor*> off;
			for (const auto id : g_inn) {
				if (!want.contains(id)) {
					if (auto* a = RE::TESForm::LookupByID<RE::Actor>(id)) {
						off.push_back(a);
					}
				}
			}
			if (auto* vendor = Vendor(); vendor && RE::ProcessLists::GetSingleton()) {
				for (auto& h : RE::ProcessLists::GetSingleton()->highActorHandles) {
					auto  ptr = h.get();
					auto* a = ptr.get();
					if (a && !want.contains(a->GetFormID()) && !Is(a) && a->IsInFaction(vendor) && std::find(off.begin(), off.end(), a) == off.end()) {
						off.push_back(a);
					}
				}
			}
			for (auto* a : off) {
				Innkeeper(a, false);
			}
		}

		// Each day's pay, for every tavern with a cook (wherever you are), for each day it was open: from the till.
		// Short, it's owed: paid as soon as there's enough; over a week overdue (Staff::kOverdueDays) they go
		void Wages()
		{
			const int today = Today();
			for (auto& s : Shops::All()) {
				if (s.cook < 0 || s.cook >= static_cast<int>(std::size(EspIds::kCooks))) {
					continue;
				}
				if (s.cookPaidDay < 0 || s.cookPaidDay > today) {
					s.cookPaidDay = today;
					continue;
				}
				const char* name = EspIds::kCooks[s.cook].name;
				auto        take = [&](int a_gold) {
                    if (a_gold > s.till) {
                        return false;
                    }
                    s.till -= a_gold;
                    return true;
				};
				if (s.cookPaidDay < today) {
					Shops::NoteOpen(s);
					const int days = Shops::OpenDays(s, s.cookPaidDay, today);
					const int pay = kWage * days;
					s.cookPaidDay = today;
					if (days == 0) {
						spdlog::info("Cook: {} at {}: shut all day, nothing owed", name, s.name);
					} else if (take(pay)) {
						Shops::AddLog(s, Lang::F("{name}'s pay", fmt::arg("name", name)), -pay);
						spdlog::info("Cook: {} at {} paid {} gold from the till for {} day(s) open", name, s.name, pay, days);
					} else {
						s.cookUnpaid += days;
						s.cookOwed += pay;
						Shops::AddLog(s, Lang::F("{name} went unpaid (the till was short)", fmt::arg("name", name)), 0);
						spdlog::info("Cook: {} at {} unpaid for {} day(s): {} days overdue, {} gold owed", name, s.name, days, s.cookUnpaid, s.cookOwed);
						if (s.cookUnpaid > Staff::kOverdueDays) {
							World::Notify(Lang::F("{name} left {shop}: over a week without pay", fmt::arg("name", name), fmt::arg("shop", s.name)));
							LetGo(s);
							continue;
						}
					}
				}
				if (s.cookOwed > 0 && take(s.cookOwed)) {
					Shops::AddLog(s, Lang::F("{name} paid what was owed", fmt::arg("name", name)), -s.cookOwed);
					World::Notify(Lang::F("{name} paid: {gold} gold", fmt::arg("name", name), fmt::arg("gold", s.cookOwed)));
					spdlog::info("Cook: {} at {} paid {} gold owed, from the till", name, s.name, s.cookOwed);
					s.cookOwed = 0;
					s.cookUnpaid = 0;
				}
			}
		}

		// The kitchen: its fire, and a spot in front of it, a step into the room
		RE::TESObjectREFR* KitchenFire(RE::TESObjectCELL* a_room)
		{
			auto* fire = World::ByID(World::Ours(kKitchenFire));
			return fire && fire->GetParentCell() == a_room ? fire : nullptr;
		}

		// ---- the barter menu: what you pay the cook (or the tavern's hand) for food and drink goes in the till, out
		// of their chest (where the game put it)
		struct Barter
		{
			int        shop = 0;
			RE::FormID with = 0;
			int        purse = 0;
		};
		Barter g_barter;

		class BarterSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_e || a_e->menuName != RE::BarterMenu::MENU_NAME) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const bool opening = a_e->opening;
				const auto handle = RE::BarterMenu::GetTargetRefHandle();
				SKSE::GetTaskInterface()->AddTask([opening, handle] {
					auto* player = RE::PlayerCharacter::GetSingleton();
					if (!player) {
						return;
					}
					if (opening) {
						g_barter = {};
						auto  ref = RE::TESObjectREFR::LookupByHandle(handle);
						auto* a = ref ? ref->As<RE::Actor>() : nullptr;
						Shops::Shop* s = nullptr;
						if (a && Is(a)) {
							for (auto& sh : Shops::All()) {
								if (sh.cook >= 0 && sh.cookRef == a->GetFormID()) {
									s = &sh;
								}
							}
						} else if (a) {
							TavernHand(a, &s);
						}
						if (s) {
							g_barter = { s->id, a->GetFormID(), static_cast<int>(player->GetGoldAmount()) };
							spdlog::info("Cook: buying from {} ({}), you carry {} gold", a->GetDisplayFullName() ? a->GetDisplayFullName() : "?", s->name, g_barter.purse);
						}
						return;
					}
					if (!g_barter.shop) {
						return;
					}
					const Barter b = g_barter;
					g_barter = {};
					auto*      s = Shops::ById(b.shop);
					const int  spent = b.purse - static_cast<int>(player->GetGoldAmount());
					auto*      who = RE::TESForm::LookupByID<RE::Actor>(b.with);
					const char* nm = who && who->GetDisplayFullName() ? who->GetDisplayFullName() : "?";
					if (!s || spent <= 0) {
						spdlog::info("Cook: done buying from {}: {} gold {}", nm, std::abs(spent), spent < 0 ? "made selling to them (their chest's gold)" : "spent");
						return;
					}
					// (from their chest, where the game put it, to the till)
					if (auto* chest = EspIds::kTavernChest ? World::ByID(World::Ours(EspIds::kTavernChest)) : nullptr) {
						chest->RemoveItem(World::Gold(), spent, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					}
					s->till += spent;
					Shops::AddLog(*s, Lang::F("Food and drink from {name}", fmt::arg("name", nm)), spent);
					spdlog::info("Cook: {} gold paid {} for food and drink: in {}'s till", spent, nm, s->name);
				});
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	bool Is(const RE::Actor* a_actor)
	{
		const auto* base = a_actor ? a_actor->GetActorBase() : nullptr;
		if (!base) {
			return false;
		}
		for (int i = 0; i < static_cast<int>(std::size(EspIds::kCooks)); ++i) {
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

	bool Hire(Shops::Shop& a_s, int a_which, std::string& a_why)
	{
		auto* base = BaseOf(a_which);
		if (a_s.kind != sim::ShopKind::Tavern) {
			a_why = Lang::T("Only a tavern has a cook");
			return false;
		}
		if (!base) {
			a_why = Lang::T("That cook isn't in Hearthshop.esp: is it out of date?");
			return false;
		}
		if (const int who = Config::Get().customerSex; who != 0 && (who == 1) != EspIds::kCooks[a_which].female) {
			a_why = who == 1 ? Lang::T("Only women come in (Settings: Who comes in)") : Lang::T("Only men come in (Settings: Who comes in)");
			return false;
		}
		if (a_s.cook == a_which) {
			a_why = Lang::T("They're cooking here already");
			return false;
		}
		auto*     player = RE::PlayerCharacter::GetSingleton();
		const int purse = player ? static_cast<int>(player->GetGoldAmount()) : 0;
		const int fromYou = (std::min)(purse, kWage);
		const int fromTill = kWage - fromYou;
		if (fromTill > a_s.till) {
			a_why = Lang::F("{gold} gold for their first day: not enough in your purse and the till", fmt::arg("gold", kWage));
			return false;
		}
		if (a_s.cook >= 0) {
			LetGo(a_s);  // (one at a time: the other goes)
		}
		a_s.till -= fromTill;
		if (fromYou > 0 && player) {
			player->RemoveItem(World::Gold(), fromYou, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		a_s.cook = a_which;
		a_s.cookRef = 0;
		a_s.cookPaidDay = Today();
		a_s.cookUnpaid = 0;
		a_s.cookOwed = 0;
		const char* name = EspIds::kCooks[a_which].name;
		Shops::AddLog(a_s, Lang::F("{name} hired to cook (the first day's pay)", fmt::arg("name", name)), -kWage);
		World::Notify(Lang::F("{name} will cook at {shop}", fmt::arg("name", name), fmt::arg("shop", a_s.name)));
		spdlog::info("Cook: {} hired at {} ({} gold: {} from your purse, {} from the till); voice {}", name, a_s.name, kWage, fromYou, fromTill, VoiceOf(a_which));
		g_checkIn = 0.0f;
		return true;
	}

	void LetGo(Shops::Shop& a_s)
	{
		if (a_s.cook < 0) {
			return;
		}
		if (auto* a = RefOf(a_s)) {
			World::Remove(a);
		}
		spdlog::info("Cook: {} let go from {}", EspIds::kCooks[a_s.cook].name, a_s.name);
		Shops::AddLog(a_s, Lang::F("{name} let go", fmt::arg("name", EspIds::kCooks[a_s.cook].name)), 0);
		a_s.cook = -1;
		a_s.cookRef = 0;
		a_s.cookUnpaid = 0;
		a_s.cookOwed = 0;
	}

	void Forget()
	{
		g_checkIn = 0.0f;
		g_innIn = 0.0f;
		g_inn.clear();
		g_barter = {};
	}

	void Install()
	{
		static BarterSink s_sink;
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&s_sink);
		}
	}

	void Tick(float a_dt)
	{
		static float s_wagesIn = 0.0f;
		if ((s_wagesIn -= a_dt) <= 0.0f) {
			s_wagesIn = 5.0f;
			Wages();
		}
		if ((g_innIn -= a_dt) <= 0.0f) {
			g_innIn = 2.0f;
			InnkeepersCheck();
		}
		if ((g_checkIn -= a_dt) > 0.0f) {
			return;
		}
		g_checkIn = 1.0f;
		auto*      s = Shops::Current();
		auto*      player = RE::PlayerCharacter::GetSingleton();
		auto*      cell = player ? player->GetParentCell() : nullptr;
		const bool here = s && s->kind == sim::ShopKind::Tavern && s->cook >= 0 && !s->packed && cell && cell->IsInteriorCell();
		if (!here) {
			return;
		}
		auto* fire = KitchenFire(cell);
		if (!fire) {
			static bool s_told = false;
			if (!s_told) {
				s_told = true;
				spdlog::warn("Cook: the tavern's kitchen fire ({:08X}) isn't in its room: the cook can't be put in the kitchen", World::Ours(kKitchenFire));
			}
			return;
		}
		auto* a = RefOf(*s);
		const char* name = EspIds::kCooks[s->cook].name;
		if (!a || a->GetParentCell() != cell) {
			// (in the kitchen: made the first time, else brought in; a step out in front of the hearth (square to the
			// line of its two logs), on the room's side (towards its middle))
			RE::NiPoint3 at = fire->GetPosition();
			auto*        other = World::ByID(World::Ours(kKitchenFire2));
			RE::NiPoint3 along = other ? other->GetPosition() - at : RE::NiPoint3(1.0f, 0.0f, 0.0f);
			along.z = 0.0f;
			const float  alen = std::hypot(along.x, along.y);
			RE::NiPoint3 out = alen > 1.0f ? RE::NiPoint3(-along.y / alen, along.x / alen, 0.0f) : RE::NiPoint3(0.0f, 1.0f, 0.0f);
			if (out.x * -at.x + out.y * -at.y < 0.0f) {
				out = RE::NiPoint3(-out.x, -out.y, 0.0f);
			}
			at.x += out.x * 120.0f;
			at.y += out.y * 120.0f;
			const float yaw = std::atan2(fire->GetPosition().x - at.x, fire->GetPosition().y - at.y);  // (facing the fire)
			if (!a) {
				auto* placed = World::Place(player, BaseOf(s->cook), true);
				a = placed ? placed->As<RE::Actor>() : nullptr;
				if (!a) {
					spdlog::warn("Cook: {} couldn't be placed in {}", name, s->name);
					return;
				}
				s->cookRef = a->GetFormID();
				spdlog::info("Cook: {} ({:08X}) made, in {}", name, a->GetFormID(), s->name);
			} else {
				a->MoveTo(player);
			}
			World::MoveRef(a, at, yaw);
			Pictures::PortraitUrl(a->GetFormID());  // (their portrait, for the ledger)
			spdlog::info("Cook: {} to the kitchen in {} ({:.0f},{:.0f},{:.0f})", name, s->name, at.x, at.y, at.z);
		}
		// (their package's middle: the kitchen fire. The link isn't kept by the save: made again)
		if (a->extraList.GetLinkedRef(nullptr) != fire) {
			a->extraList.SetLinkedRef(fire, nullptr);
			a->EvaluatePackage(true, false);
			spdlog::info("Cook: {} keeps to the kitchen (linked to its fire {:08X}; about it, 450 out)", name, fire->GetFormID());
		}
	}
}
