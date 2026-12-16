// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Shops.h"

#include "Config.h"
#include "Customers.h"
#include "Display.h"
#include "Goods.h"
#include "Placement.h"
#include "Staff.h"
#include "Terrain.h"
#include "Perf.h"
#include "World.h"
#include "Workshop.h"

namespace Shops
{
	// the 'SHPS' record's version: the one written, and the newest read (one number, so the two never part again: 0.30.0
	// wrote 18 while still reading up to 17, and a game saved since lost its shops as it loaded)
	constexpr std::uint32_t kShopsVersion = 27;

	namespace
	{
		std::vector<Shop> g_shops;
		int               g_nextId = 1;
		std::mt19937      g_rng{ std::random_device{}() };
		float             g_tickAcc = 0.0f;
		Shop*             g_current = nullptr;

		int InteriorIndex(sim::ShopKind a_k)
		{
			const int i = static_cast<int>(a_k);
			return i >= 0 && i < 6 ? i : -1;
		}

		// A point on a building, given in the building's own axes
		RE::NiPoint3 Offset(const RE::NiPoint3& a_pos, float a_yaw, float a_x, float a_y, float a_z)
		{
			const float s = std::sin(a_yaw), c = std::cos(a_yaw);
			return RE::NiPoint3(a_pos.x + a_x * c + a_y * s, a_pos.y - a_x * s + a_y * c, a_pos.z + a_z);
		}

		std::string PlayerName()
		{
			auto* p = RE::PlayerCharacter::GetSingleton();
			const char* n = p ? p->GetName() : nullptr;
			return n && *n ? n : Lang::T("Your");
		}

		int Day(double a_hours) { return static_cast<int>(std::floor(a_hours / 24.0)); }

		void RollDay(Shop& a_s, double a_now)
		{
			const int d = Day(a_now);
			if (a_s.dayOfToday != d) {
				a_s.dayOfToday = d;
				a_s.soldToday = 0;
				a_s.goldToday = 0;
			}
		}

		void ChargeUpkeep(Shop& a_s, double a_now)
		{
			const int d = Day(a_now);
			if (a_s.lastUpkeepDay < 0) {
				a_s.lastUpkeepDay = d;
				return;
			}
			if (d <= a_s.lastUpkeepDay) {
				return;
			}
			NoteOpen(a_s);
			const int days = OpenDays(a_s, (std::max)(a_s.lastUpkeepDay, d - 60), d);  // (shut all day: no rent)
			a_s.lastUpkeepDay = d;
			if (!Config::Get().upkeep || days == 0) {
				return;
			}
			const int owed = days * sim::Profile(a_s.kind).upkeepPerDay;
			const int paid = (std::min)(owed, a_s.till);
			a_s.till -= paid;
			if (paid < owed) {
				// short: the tax man takes it out of the shop's good name
				a_s.state.reputation = sim::ClampRep(a_s.state.reputation - 2.0f * days);
				AddLog(a_s, Lang::F("Rent and taxes: {paid} of {owed} gold paid; the collector was not pleased", fmt::arg("paid", paid), fmt::arg("owed", owed)), -paid);
			} else {
				AddLog(a_s, days == 1 ? std::string(Lang::T("Rent and taxes for 1 day")) : Lang::F("Rent and taxes for {days} days", fmt::arg("days", days)), -paid);
			}
		}

		bool IsPresent(const Shop& a_s)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || a_s.packed) {
				return false;
			}
			const auto* f = Forms(a_s.kind);
			auto*       cell = player->GetParentCell();
			return f && cell && cell->GetFormID() == World::Ours(f->cell);
		}

		// the town a shop stands in, for its customers' purses: by the worldspace's hold and the town's name
		float WealthAt(const RE::NiPoint3& a_pos, RE::TESWorldSpace* a_ws)
		{
			(void)a_pos;
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* loc = player ? player->GetCurrentLocation() : nullptr;
			std::string name = loc && loc->GetName() ? loc->GetName() : "";
			const std::pair<const char*, float> kTowns[] = { { Lang::N("Solitude"), 1.4f }, { Lang::N("Whiterun"), 1.15f }, { Lang::N("Markarth"), 1.2f }, { Lang::N("Windhelm"), 1.05f },
				{ Lang::N("Riften"), 0.95f }, { Lang::N("Falkreath"), 0.85f }, { Lang::N("Morthal"), 0.8f }, { Lang::N("Dawnstar"), 0.8f }, { Lang::N("Winterhold"), 0.65f },
				{ Lang::N("Riverwood"), 0.8f }, { Lang::N("Rorikstead"), 0.75f }, { Lang::N("Ivarstead"), 0.75f }, { Lang::N("Dragon Bridge"), 0.7f }, { Lang::N("Raven Rock"), 0.75f } };
			for (const auto& [t, w] : kTowns) {
				if (name.find(t) != std::string::npos || name.find(Lang::T(t)) != std::string::npos) {  // (as the game names it, in its language)
					return w;
				}
			}
			return a_ws && a_ws->GetFormID() == 0x0000003C ? 0.7f : 0.8f;  // Tamriel's wilds, or somewhere else
		}

		// what a sale is called in the ledger: "2 Iron Daggers"
		std::string Named(const RE::TESBoundObject* a_item, int a_n)
		{
			const char* n = a_item ? a_item->GetName() : nullptr;
			std::string s = n && *n ? n : Lang::T("goods");
			return a_n > 1 ? Lang::F("{count} {item}", fmt::arg("count", a_n), fmt::arg("item", s)) : s;
		}

		void ShutDoorsSoon(int a_shopId);

		// ---- the door: the player goes through when they use it
		class ActivateSink final : public RE::BSTEventSink<RE::TESActivateEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESActivateEvent* a_e, RE::BSTEventSource<RE::TESActivateEvent>*) override
			{
				Perf::Timed t("an activation");
				if (!a_e || !a_e->objectActivated || !a_e->actionRef) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* who = a_e->actionRef->As<RE::Actor>();
				if (!who || !who->IsPlayerRef()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* ref = a_e->objectActivated.get();
				auto* base = ref->GetBaseObject();
				if (base) {
					Goods::Activated(base->GetFormID());  // (picked up in the shop: into its Shop Chest)
				}
				if (Workshop::IsMannequin(ref)) {
					return RE::BSEventNotifyControl::kContinue;  // (its own script: dress it or change its pose)
				}
				Shop* s = nullptr;
				bool  inside = false;
				bool  ours = IsShopDoor(ref, &s, inside);
				if (!ours && base && base->Is(RE::FormType::Door)) {
					// a door where one of our shops' doors stands (an older save's, or one the game swapped): that one
					for (auto& shop : g_shops) {
						auto* d = World::ByID(shop.door);
						auto* ws = ref->GetWorldspace();
						if (d && ws && ws->GetFormID() == shop.worldspace && d->GetPosition().GetDistance(ref->GetPosition()) < 250.0f) {
							s = &shop;
							inside = false;
							ours = true;
							break;
						}
					}
				}
				if (base && base->Is(RE::FormType::Door)) {
					spdlog::info("Door {:08X} (base {:08X}) used: {}", ref->GetFormID(), base->GetFormID(),
						ours && s ? fmt::format("{}'s {} door", s->name, inside ? "inside" : "front") : std::string("not a shop's"));
				}
				if (ours && s && ref->extraList.GetByType<RE::ExtraTeleport>()) {
					// a linked door: the game takes you through itself; the doors are shut behind you
					ShutDoorsSoon(s->id);
					return RE::BSEventNotifyControl::kContinue;
				}
				if (ours && s) {
					const int        id = s->id;
					const RE::FormID by = ref->GetFormID();
					// next frame: the activation finishes first (the door's swing)
					SKSE::GetTaskInterface()->AddTask([id, inside, by]() {
						auto* shop = ById(id);
						auto* player = RE::PlayerCharacter::GetSingleton();
						if (shop && player) {
							if (inside) {
								GoOutside(*shop, player, by);
							} else {
								GoInside(*shop, player, by);
							}
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// ---- the co-save
		template <class T>
		bool W(SKSE::SerializationInterface* a_i, const T& a_v)
		{
			return a_i->WriteRecordData(&a_v, sizeof(T));
		}
		template <class T>
		bool R(SKSE::SerializationInterface* a_i, T& a_v)
		{
			return a_i->ReadRecordData(&a_v, sizeof(T)) == sizeof(T);
		}
		bool WS(SKSE::SerializationInterface* a_i, const std::string& a_s)
		{
			const std::uint32_t n = static_cast<std::uint32_t>(a_s.size());
			return W(a_i, n) && (n == 0 || a_i->WriteRecordData(a_s.data(), n));
		}
		bool RS(SKSE::SerializationInterface* a_i, std::string& a_s)
		{
			std::uint32_t n = 0;
			if (!R(a_i, n) || n > 4096) {
				return false;
			}
			a_s.resize(n);
			return n == 0 || a_i->ReadRecordData(a_s.data(), n) == n;
		}
		bool RF(SKSE::SerializationInterface* a_i, RE::FormID& a_id)
		{
			RE::FormID old = 0;
			if (!R(a_i, old)) {
				return false;
			}
			RE::FormID now = 0;
			a_id = old && a_i->ResolveFormID(old, now) ? now : 0;
			return true;
		}
	}

	std::vector<Shop>& All() { return g_shops; }

	Shop* ById(int a_id)
	{
		for (auto& s : g_shops) {
			if (s.id == a_id) {
				return &s;
			}
		}
		return nullptr;
	}

	Shop* Current() { return g_current; }

	const EspIds::ShopForms* Forms(sim::ShopKind a_kind)
	{
		const int i = InteriorIndex(a_kind);
		return i >= 0 && EspIds::kShops[i].cell ? &EspIds::kShops[i] : nullptr;
	}

	float DoorSill(sim::ShopKind a_kind)
	{
		const auto* f = Forms(a_kind);
		if (!f) {
			return 0.0f;
		}
		const auto* door = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->door));
		return f->doorZ + (door ? static_cast<float>(door->boundData.boundMin.z) : 0.0f);
	}

	float GroundLevel(sim::ShopKind a_kind)
	{
		// level with the door, every shop. (Highmoon Hall's ground had been set at the road below its raised door, at
		// the foot of a flight of stairs; but the shop is placed with its door on the ground you pick, so that dug the
		// land out round it. The generator's kShopGround is still honoured if it names one)
		const int i = InteriorIndex(a_kind);
		if (i >= 0 && i < static_cast<int>(std::size(EspIds::kShopGround)) && EspIds::kShopGround[i] > -1e8f) {
			return EspIds::kShopGround[i];
		}
		return DoorSill(a_kind);
	}

	Shop* ByCell(const RE::TESObjectCELL* a_cell)
	{
		if (!a_cell) {
			return nullptr;
		}
		for (auto& s : g_shops) {
			const auto* f = Forms(s.kind);
			if (f && a_cell->GetFormID() == World::Ours(f->cell)) {
				return &s;
			}
		}
		return nullptr;
	}

	// one of each
	bool InteriorTaken(sim::ShopKind a_kind)
	{
		return std::any_of(g_shops.begin(), g_shops.end(), [&](const Shop& s) { return s.kind == a_kind; });
	}

	int Price(sim::ShopKind a_kind) { return sim::Profile(a_kind).price * std::clamp(Config::Get().shopPrice, 1, 3); }  // (Settings: x1, x2 or x3)

	bool StartBuying(sim::ShopKind a_kind, std::string& a_why)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return false;
		}
		if (!EspIds::kGenerated) {
			a_why = Lang::T("Hearthshop.esp hasn't been built for this version yet");
			return false;
		}
		if (InteriorTaken(a_kind)) {
			a_why = Lang::T("You already own this kind of shop");
			return false;
		}
		auto* cell = player->GetParentCell();
		if (!cell || !cell->IsExteriorCell()) {
			a_why = Lang::T("A shop has to be built outdoors");
			return false;
		}
		if (player->GetGoldAmount() < Price(a_kind)) {
			a_why = Lang::F("You need {gold} gold", fmt::arg("gold", Price(a_kind)));
			return false;
		}
		RE::TESBoundObject* base = nullptr;
		if (const auto* f = Forms(a_kind)) {
			base = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->building));
		}
		if (!base) {
			a_why = Lang::T("Hearthshop.esp is missing or out of date (see Hearthshop.log)");
			spdlog::error("Buying {}: its building ({:08X}) isn't in the game", sim::KindName(a_kind),
				Forms(a_kind) ? World::Ours(Forms(a_kind)->building) : 0);
			return false;
		}
		return Placement::Begin(Placement::Purpose::Building, base, a_kind);
	}

	namespace
	{
		void PlaceMoreDoors(Shop& a_s, RE::TESObjectREFR* a_building);
		void PlaceExtras(Shop& a_s, RE::TESObjectREFR* a_building);
		std::vector<const EspIds::MoreExit*> MoreExitsOf(sim::ShopKind a_kind);
	}

	void Founded(sim::ShopKind a_kind, RE::TESObjectREFR* a_building)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_building) {
			return;
		}
		const int price = Price(a_kind);
		if (player->GetGoldAmount() < price) {
			World::Notify(Lang::T("You can't afford it after all"));
			World::Remove(a_building);
			return;
		}
		player->RemoveItem(World::Gold(), price, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		Shop s;
		s.id = g_nextId++;
		s.kind = a_kind;
		s.maxAtOnce = (std::min)(Config::Get().maxCustomers, RecommendedAtOnce(s.kind));  // (the ini's MaxAtOnce: a new shop's to start with)
		s.serveYourself = Config::Get().serveYourself;  // (and its ServeYourself and Orders)
		s.takeOrders = Config::Get().orders;
		s.name = Lang::F("{player}'s {kind}", fmt::arg("player", PlayerName()), fmt::arg("kind", Lang::T(sim::KindName(a_kind))));
		s.building = a_building->GetFormID();
		s.pos = a_building->GetPosition();
		s.yaw = a_building->GetAngleZ();
		auto* ws = a_building->GetWorldspace();
		s.worldspace = ws ? ws->GetFormID() : 0;
		s.state.kind = a_kind;
		s.state.markup = sim::Profile(a_kind).suggestedMarkup;
		s.state.reputation = 0.0f;  // (unknown: word of it, flyers and sales, makes its name)
		s.state.wealth = WealthAt(s.pos, ws);
		s.state.open = false;
		const double now = World::Hours();
		s.lastSim = now;
		s.lastUpkeepDay = Day(now);
		if (const auto* f = Forms(a_kind)) {
			auto* doorBase = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->door));
			if (!doorBase) {
				spdlog::error("{}: its door's base ({:08X}) isn't in the game", sim::KindName(a_kind), World::Ours(f->door));
			}
			if (auto* door = World::Place(a_building, doorBase)) {
				const float dyaw = s.yaw + f->doorYaw;
				World::MoveRef(door, Offset(s.pos, s.yaw, f->doorX, f->doorY, f->doorZ), dyaw);
				World::Settle(door);
				s.door = door->GetFormID();
				PlaceMoreDoors(s, a_building);
				PlaceExtras(s, a_building);
				NameDoor(s);
				spdlog::info("{}: front door {:08X} at {:.0f},{:.0f},{:.0f}", sim::KindName(a_kind), s.door, door->GetPosition().x, door->GetPosition().y,
					door->GetPosition().z);
				// the street in front of the door, facing out: where you come out
				if (auto* out = World::Place(door, World::XMarker())) {
					const auto  dp = door->GetPosition();
					const float oyaw = s.yaw + f->outYaw;
					World::MoveRef(out, RE::NiPoint3(dp.x + std::sin(oyaw) * 110.0f, dp.y + std::cos(oyaw) * 110.0f, dp.z + DoorSill(a_kind) - f->doorZ + 4.0f), oyaw);
					s.outside = out->GetFormID();
				}
			}
		}
		g_shops.push_back(std::move(s));
		LinkDoors(g_shops.back());
		auto& sref = g_shops.back();
		AddLog(sref, Lang::F("Bought for {gold} gold", fmt::arg("gold", price)), -price);
		spdlog::info("Founded shop {} ({}) at {:.0f},{:.0f},{:.0f}", sref.id, sim::KindName(a_kind), sref.pos.x, sref.pos.y, sref.pos.z);
		World::Notify(Lang::F("{shop} is yours. Open it for business in the ledger.", fmt::arg("shop", sref.name)), "UIQuestComplete");
	}

	void NameDoor(const Shop& a_s)
	{
		if (a_s.name.empty()) {
			return;
		}
		const RE::BSFixedString name(a_s.name.c_str());
		if (auto* door = World::ByID(a_s.door)) {
			door->SetDisplayName(name, true);
		}
		for (const auto id : a_s.moreDoors) {
			if (auto* d = World::ByID(id)) {
				d->SetDisplayName(name, true);
			}
		}
	}

	namespace
	{
		// The building's other doorways (from the plugin), in order
		std::vector<const EspIds::MoreDoor*> MoreDoorsOf(sim::ShopKind a_kind)
		{
			std::vector<const EspIds::MoreDoor*> out;
			const int i = InteriorIndex(a_kind);
			for (const auto& d : EspIds::kMoreDoors) {
				if (i >= 0 && d.shop == i) {
					out.push_back(&d);
				}
			}
			return out;
		}

		// The working furniture round a building of this kind, in order
		std::vector<const EspIds::ShopExtra*> ExtrasOf(sim::ShopKind a_kind)
		{
			std::vector<const EspIds::ShopExtra*> out;
			const int i = InteriorIndex(a_kind);
			for (const auto& e : EspIds::kShopExtras) {
				if (i >= 0 && e.base && e.shop == i) {
					out.push_back(&e);
				}
			}
			return out;
		}

		// ...made if missing (a new shop, an older save's) and put where it belongs, on the shop's ground
		void PlaceExtras(Shop& a_s, RE::TESObjectREFR* a_building)
		{
			if (!a_building) {
				return;
			}
			const auto spots = ExtrasOf(a_s.kind);
			// what an older version put here that isn't wanted now, or isn't what goes in its place: gone (made again below)
			for (std::size_t k = 0; k < a_s.extras.size(); ++k) {
				auto* r = World::ByID(a_s.extras[k]);
				auto* b = r ? r->GetBaseObject() : nullptr;
				if (r && (k >= spots.size() || !b || b->GetFormID() != spots[k]->base)) {
					World::Remove(r);
					a_s.extras[k] = 0;
				}
			}
			if (a_s.extras.size() > spots.size()) {
				a_s.extras.resize(spots.size());
			}
			for (std::size_t k = 0; k < a_s.extras.size(); ++k) {
				if (!a_s.extras[k]) {
					auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(spots[k]->base);
					auto* r = base ? World::Place(a_building, base) : nullptr;
					a_s.extras[k] = r ? r->GetFormID() : 0;
				}
			}
			while (a_s.extras.size() < spots.size()) {
				auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(spots[a_s.extras.size()]->base);
				auto* r = base ? World::Place(a_building, base) : nullptr;
				a_s.extras.push_back(r ? r->GetFormID() : 0);
			}
			const float ground = DoorSill(a_s.kind) - 3.0f;  // (on the shop's ground: the game's own forge stands lower, by the street)
			for (std::size_t k = 0; k < spots.size(); ++k) {
				auto* r = World::ByID(a_s.extras[k]);
				if (!r) {
					continue;
				}
				if (r->IsDisabled()) {
					r->Enable(false);
				}
				if (r->GetParentCell() != a_building->GetParentCell() || r->GetWorldspace() != a_building->GetWorldspace()) {
					r->MoveTo(a_building);
				}
				World::MoveRef(r, Offset(a_s.pos, a_s.yaw, spots[k]->x, spots[k]->y, ground + spots[k]->z), a_s.yaw + spots[k]->yaw);
				World::Reload(r);  // (a real reload where it stands: the forge's trough water is registered here, not where it appeared)
			}
		}

		// A door in each of them: put where it belongs on the building (made if it's missing: a new shop, or an
		// older save's that only had the front one)
		void PlaceMoreDoors(Shop& a_s, RE::TESObjectREFR* a_building)
		{
			const auto* f = Forms(a_s.kind);
			if (!f || !a_building) {
				return;
			}
			auto*       base = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->door));
			const auto  spots = MoreDoorsOf(a_s.kind);
			// a building with fewer doorways than it had (its building changed): the extra doors go
			while (a_s.moreDoors.size() > spots.size()) {
				World::Remove(World::ByID(a_s.moreDoors.back()));
				a_s.moreDoors.pop_back();
			}
			while (a_s.moreOutside.size() > spots.size()) {
				World::Remove(World::ByID(a_s.moreOutside.back()));
				a_s.moreOutside.pop_back();
			}
			while (base && a_s.moreDoors.size() < spots.size()) {
				auto* d = World::Place(a_building, base);
				if (!d) {
					break;
				}
				a_s.moreDoors.push_back(d->GetFormID());
			}
			for (std::size_t k = 0; k < spots.size() && k < a_s.moreDoors.size(); ++k) {
				auto* d = World::ByID(a_s.moreDoors[k]);
				if (!d) {
					continue;
				}
				if (d->IsDisabled()) {
					d->Enable(false);
				}
				if (d->GetParentCell() != a_building->GetParentCell() || d->GetWorldspace() != a_building->GetWorldspace()) {
					d->MoveTo(a_building);
				}
				World::MoveRef(d, Offset(a_s.pos, a_s.yaw, spots[k]->x, spots[k]->y, spots[k]->z), a_s.yaw + spots[k]->yaw);
				World::Settle(d);
				// the street in front of it, facing out, on the doorstep
				while (a_s.moreOutside.size() <= k) {
					auto* m = World::Place(d, World::XMarker());
					a_s.moreOutside.push_back(m ? m->GetFormID() : 0);
				}
				if (auto* m = World::ByID(a_s.moreOutside[k])) {
					if (m->GetParentCell() != d->GetParentCell() || m->GetWorldspace() != d->GetWorldspace()) {
						m->MoveTo(d);
					}
					const auto  dp = d->GetPosition();
					const float oyaw = a_s.yaw + spots[k]->outYaw;
					World::MoveRef(m, RE::NiPoint3(dp.x + std::sin(oyaw) * 110.0f, dp.y + std::cos(oyaw) * 110.0f,
										  dp.z + DoorSill(a_s.kind) - f->doorZ + 4.0f),
						oyaw);
				}
			}
		}
	}

	namespace
	{
		// a door's way through: to a_to's side, arriving at a_at (where, and facing which way)
		void SetTeleport(RE::TESObjectREFR* a_door, RE::TESObjectREFR* a_to, RE::TESObjectREFR* a_at)
		{
			if (!a_door || !a_to || !a_at) {
				return;
			}
			auto* x = a_door->extraList.GetByType<RE::ExtraTeleport>();
			if (!x) {
				x = RE::BSExtraData::Create<RE::ExtraTeleport>();
				if (!x) {
					return;
				}
				x->teleportData = nullptr;
				a_door->extraList.Add(x);
			}
			if (!x->teleportData) {
				x->teleportData = RE::malloc<RE::DoorTeleportData>();
				if (!x->teleportData) {
					return;
				}
				std::memset(x->teleportData, 0, sizeof(RE::DoorTeleportData));
			}
			x->teleportData->linkedDoor = a_to->CreateRefHandle();
			x->teleportData->position = a_at->GetPosition();
			x->teleportData->rotation = RE::NiPoint3(0.0f, 0.0f, a_at->GetAngleZ());
			x->teleportData->flags = 0;
		}
	}

	void LinkDoors(Shop& a_s)
	{
		const auto* f = Forms(a_s.kind);
		auto*       outDoor = World::ByID(a_s.door);
		auto*       inDoor = f ? World::ByID(World::Ours(f->exitDoor)) : nullptr;
		auto*       inAt = f ? World::ByID(World::Ours(f->entry)) : nullptr;
		auto*       outAt = World::ByID(a_s.outside);
		if (!f || !outDoor || !inDoor || !inAt || !outAt || a_s.packed) {
			return;
		}
		SetTeleport(outDoor, inDoor, inAt);
		SetTeleport(inDoor, outDoor, outAt);
		const auto exits = MoreExitsOf(a_s.kind);
		for (std::size_t k = 0; k < a_s.moreDoors.size(); ++k) {
			auto* d = World::ByID(a_s.moreDoors[k]);
			if (!d) {
				continue;
			}
			auto* e = k < exits.size() ? World::ByID(World::Ours(exits[k]->door)) : nullptr;
			auto* eAt = k < exits.size() && exits[k]->entry ? World::ByID(World::Ours(exits[k]->entry)) : nullptr;
			auto* mOut = k < a_s.moreOutside.size() ? World::ByID(a_s.moreOutside[k]) : nullptr;
			if (e && eAt) {
				SetTeleport(d, e, eAt);  // in by the room's matching door
				if (mOut) {
					SetTeleport(e, d, mOut);
				}
			} else {
				SetTeleport(d, inDoor, inAt);  // (no matching door inside: in by the front one)
			}
		}
		spdlog::info("{}: doors linked to the room ({} way(s) in)", a_s.name, 1 + a_s.moreDoors.size());
	}

	void PreviewParts(Shop& a_s, const RE::NiPoint3& a_pos, float a_yaw, bool a_show)
	{
		auto put = [&](RE::FormID a_id, float a_x, float a_y, float a_z, float a_dyaw) {
			auto* r = World::ByID(a_id);
			if (!r) {
				return;
			}
			if (r->IsDisabled()) {
				if (!a_show) {
					return;
				}
				r->Enable(false);
			}
			World::MoveRef(r, Offset(a_pos, a_yaw, a_x, a_y, a_z), a_yaw + a_dyaw);
		};
		if (const auto* f = Forms(a_s.kind)) {
			put(a_s.door, f->doorX, f->doorY, f->doorZ, f->doorYaw);
			const auto spots = MoreDoorsOf(a_s.kind);
			for (std::size_t k = 0; k < spots.size() && k < a_s.moreDoors.size(); ++k) {
				put(a_s.moreDoors[k], spots[k]->x, spots[k]->y, spots[k]->z, spots[k]->yaw);
			}
			const auto ex = ExtrasOf(a_s.kind);
			for (std::size_t k = 0; k < ex.size() && k < a_s.extras.size(); ++k) {
				put(a_s.extras[k], ex[k]->x, ex[k]->y, DoorSill(a_s.kind) - 3.0f + ex[k]->z, ex[k]->yaw);
			}
		}
	}

	void HideParts(Shop& a_s)
	{
		if (auto* r = World::ByID(a_s.door)) {
			r->Disable();
		}
		for (const auto id : a_s.extras) {
			if (auto* r = World::ByID(id)) {
				r->Disable();
			}
		}
		for (const auto id : a_s.moreDoors) {
			if (auto* r = World::ByID(id)) {
				r->Disable();
			}
		}
	}

	void Moved(Shop& a_s)
	{
		auto* b = World::ByID(a_s.building);
		if (!b) {
			return;
		}
		a_s.pos = b->GetPosition();
		a_s.yaw = b->GetAngleZ();
		if (auto* ws = b->GetWorldspace()) {
			a_s.worldspace = ws->GetFormID();
		}
		// its pieces brought over to the building first (it may have been set up somewhere else entirely)
		for (const auto id : { a_s.door, a_s.outside }) {
			if (auto* r = World::ByID(id)) {
				if (r->IsDisabled()) {
					r->Enable(false);
				}
				if (r->GetParentCell() != b->GetParentCell() || r->GetWorldspace() != b->GetWorldspace()) {
					r->MoveTo(b);
				}
			}
		}
		if (const auto* f = Forms(a_s.kind)) {
			const float dyaw = a_s.yaw + f->doorYaw;
			if (auto* door = World::ByID(a_s.door)) {
				World::MoveRef(door, Offset(a_s.pos, a_s.yaw, f->doorX, f->doorY, f->doorZ), dyaw);
				World::Settle(door);
				PlaceMoreDoors(a_s, b);
				PlaceExtras(a_s, b);
				NameDoor(a_s);
				if (auto* out = World::ByID(a_s.outside)) {
					const auto  dp = door->GetPosition();
					const float oyaw = a_s.yaw + f->outYaw;
					World::MoveRef(out, RE::NiPoint3(dp.x + std::sin(oyaw) * 110.0f, dp.y + std::cos(oyaw) * 110.0f, dp.z + DoorSill(a_s.kind) - f->doorZ + 4.0f), oyaw);
				}
			}
		}
		LinkDoors(a_s);
		spdlog::info("{} moved to {:.0f},{:.0f},{:.0f}", a_s.name, a_s.pos.x, a_s.pos.y, a_s.pos.z);
	}

	bool Pack(Shop& a_s, std::string& a_why)
	{
		if (a_s.packed) {
			return true;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (const auto* f = Forms(a_s.kind); f && player && player->GetParentCell() && player->GetParentCell()->GetFormID() == World::Ours(f->cell)) {
			a_why = Lang::T("Step outside first");
			return false;
		}
		if (a_s.state.open) {
			SetOpen(a_s, false);
		}
		if (Current() == &a_s) {
			Customers::SendAllHome();
		}
		for (const auto id : { a_s.building, a_s.door, a_s.outside }) {
			if (auto* r = World::ByID(id)) {
				r->Disable();
			}
		}
		for (const auto id : a_s.moreDoors) {
			if (auto* r = World::ByID(id)) {
				r->Disable();
			}
		}
		for (const auto id : a_s.extras) {
			if (auto* r = World::ByID(id)) {
				r->Disable();
			}
		}
		a_s.packed = true;
		a_s.present = false;
		AddLog(a_s, Lang::T("Picked up and put away"), 0);
		Terrain::AfterChange(Terrain::Refresh());  // the ground as it was
		World::Notify(Lang::F("{shop} is packed away. Set it up again from the ledger.", fmt::arg("shop", a_s.name)));
		spdlog::info("{} packed away", a_s.name);
		return true;
	}

	void Unpacked(Shop& a_s)
	{
		a_s.packed = false;
		a_s.lastSim = World::Hours();
		a_s.lastUpkeepDay = static_cast<int>(std::floor(a_s.lastSim / 24.0));
		Moved(a_s);
		AddLog(a_s, Lang::T("Set up again"), 0);
		spdlog::info("{} set up again", a_s.name);
	}

	namespace
	{
		// The building flat, and its doors and working pieces where they belong on it (as Moved puts them)
		bool InPlace(const Shop& a_s, RE::TESObjectREFR* a_b)
		{
			const auto* f = Forms(a_s.kind);
			if (!f || std::fabs(a_b->GetAngleX()) > 0.001f || std::fabs(a_b->GetAngleY()) > 0.001f) {
				return false;
			}
			const RE::NiPoint3 bp = a_b->GetPosition();
			const float        byaw = a_b->GetAngleZ();
			if (bp.GetDistance(a_s.pos) > 1.0f || std::fabs(byaw - a_s.yaw) > 0.001f) {
				return false;
			}
			auto at = [&](RE::FormID a_id, float a_x, float a_y, float a_z) {
				auto* r = World::ByID(a_id);
				return !r || (!r->IsDisabled() && r->GetParentCell() == a_b->GetParentCell() && r->GetPosition().GetDistance(Offset(a_s.pos, a_s.yaw, a_x, a_y, a_z)) < 2.0f);
			};
			if (!at(a_s.door, f->doorX, f->doorY, f->doorZ)) {
				return false;
			}
			const auto more = MoreDoorsOf(a_s.kind);
			if (more.size() != a_s.moreDoors.size()) {
				return false;
			}
			for (std::size_t k = 0; k < more.size(); ++k) {
				if (!at(a_s.moreDoors[k], more[k]->x, more[k]->y, more[k]->z)) {
					return false;
				}
			}
			const auto ex = ExtrasOf(a_s.kind);
			if (ex.size() != a_s.extras.size()) {
				return false;
			}
			for (std::size_t k = 0; k < ex.size(); ++k) {
				if (!at(a_s.extras[k], ex[k]->x, ex[k]->y, DoorSill(a_s.kind) - 3.0f + ex[k]->z)) {
					return false;
				}
			}
			return true;
		}
	}

	void Repair()
	{
		for (auto& s : g_shops) {
			auto* b = World::ByID(s.building);
			if (!b || s.packed) {
				continue;
			}
			// Put right only if something's out of place: done on every load, the building and its doors were taken
			// out of the game and put back (Settle) each time, and faded in a moment after the save was in
			if (!InPlace(s, b)) {
				spdlog::info("{}: its building or doors out of place: put right", s.name);
				World::MoveRef(b, b->GetPosition(), b->GetAngleZ());  // flat
				World::Settle(b);
				Moved(s);
			} else {
				NameDoor(s);
				LinkDoors(s);  // (where they lead, as ever: nothing moved, nothing taken out and put back)
			}
			// Seats put down before 0.35.26 as the catalog had them, swapped for the ones it has now: Chair 1 was the
			// game's writing chair, nameless (nobody, you or a customer, could sit in it), Fine Chair 1 and the Orcish
			// one in from their right only, the Fine Benches with no way in at all (ours now, given theirs)
			static const std::pair<RE::FormID, RE::FormID> kSwaps[] = { { 0x00105829, 0x0002EC1C }, { 0x0003B4B5, 0x00021375 }, { 0x00042D2F, 0x00042B7F },
				{ 0x00021374, World::Ours(0xF11) }, { 0x00077078, World::Ours(0xF12) } };
			for (auto* list : { &s.furniture, &s.yard }) {
				for (auto& id : *list) {
					auto* r = World::ByID(id);
					auto* base = r ? r->GetBaseObject() : nullptr;
					if (!base) {
						continue;
					}
					for (const auto& [from, to] : kSwaps) {
						auto* nb = base->GetFormID() == from ? RE::TESForm::LookupByID<RE::TESBoundObject>(to) : nullptr;
						if (!nb) {
							continue;
						}
						if (auto* n = World::Place(r, nb, true)) {
							World::MoveRefAngled(n, r->GetPosition(), r->GetAngle());
							spdlog::info("Shops: {} chair {:08X} ({:08X}) swapped for {:08X} ({:08X}), where it stood", s.name, id, from, n->GetFormID(), to);
							World::Remove(r);
							id = n->GetFormID();
						}
						break;
					}
				}
			}
			for (const auto id : s.furniture) {
				if (auto* r = World::ByID(id); Workshop::IsMannequin(r)) {
					Workshop::Anchor(r);  // (one put down before 0.24: its place where it stands)
				}
			}
		}
		Terrain::Refresh();  // the ground under them (it was read before the shops were)
	}

	sim::ItemCat CatOf(const RE::TESBoundObject* a_item)
	{
		using C = sim::ItemCat;
		if (!a_item) {
			return C::Misc;
		}
		auto kw = [&](std::string_view a_k) {
			const auto* f = a_item->As<RE::BGSKeywordForm>();
			return f && f->HasKeywordString(a_k);
		};
		switch (a_item->GetFormType()) {
		case RE::FormType::Weapon:
		case RE::FormType::Ammo:
			return C::Weapon;
		case RE::FormType::Armor:
			{
				// Jewelry: so marked, else worn on a finger, the neck or as a circlet, and not armour. A helmet takes the
				// circlet's place as well as the head's (so nobody wears both): the Leather Helmet was put with the rings
				const auto* a = a_item->As<RE::TESObjectARMO>();
				using S = RE::BGSBipedObjectForm::BipedObjectSlot;
				const bool armour = kw("VendorItemArmor") || (a && (a->IsLightArmor() || a->IsHeavyArmor() || a->HasPartOf(S::kHead) || a->HasPartOf(S::kHair)));
				if (kw("VendorItemJewelry") || (a && !armour && (a->HasPartOf(S::kRing) || a->HasPartOf(S::kAmulet) || a->HasPartOf(S::kCirclet)))) {
					return C::Jewelry;
				}
				if (kw("VendorItemClothing") || (a && a->IsClothing())) {
					return C::Clothing;
				}
				return C::Armor;
			}
		case RE::FormType::AlchemyItem:
			{
				const auto* al = a_item->As<RE::AlchemyItem>();
				if (al && al->IsPoison()) {
					return C::Poison;
				}
				if (al && al->IsFood()) {
					// drink: the game has no flag for it, but its keywords and names say so
					std::string n = a_item->GetName() ? a_item->GetName() : "";
					for (auto& ch : n) {
						ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
					}
					for (const char* d : { "mead", "ale", "wine", "brandy", "sujamma", "flin", "shein", "mazte", "matze", "milk", "tea", "juice", "rum", "skooma" }) {
						if (n.find(d) != std::string::npos) {
							return C::Drink;
						}
					}
					return C::Food;
				}
				return C::Potion;
			}
		case RE::FormType::Ingredient:
			return C::Ingredient;
		case RE::FormType::Book:
			{
				const auto* b = a_item->As<RE::TESObjectBOOK>();
				return b && b->TeachesSpell() ? C::SpellTome : C::Book;
			}
		case RE::FormType::Scroll:
			return C::Scroll;
		case RE::FormType::SoulGem:
			return C::SoulGem;
		case RE::FormType::Misc:
			if (kw("VendorItemOreIngot")) {
				return C::OreIngot;
			}
			if (kw("VendorItemGem") || kw("VendorItemJewelry")) {
				return C::Jewelry;
			}
			if (kw("VendorItemFood") || kw("VendorItemFoodRaw")) {
				return C::Food;
			}
			if (kw("VendorItemTool")) {
				return C::Tool;
			}
			{
				std::string n = a_item->GetName() ? a_item->GetName() : "";
				for (auto& ch : n) {
					ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
				}
				if (kw("VendorItemAnimalHide") || n.find("leather") != std::string::npos || n.find("pelt") != std::string::npos ||
					n.find("hide") != std::string::npos) {
					return C::Hide;
				}
			}
			return C::Misc;
		default:
			return C::Misc;
		}
	}

	bool ForSale(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base || !(base->Is(RE::FormType::Container) || base->Is(RE::FormType::Activator))) {  // (a glass case: an activator)
			return false;
		}
		for (const auto& e : EspIds::kCatalog) {
			const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
			if (e.id && id == base->GetFormID()) {
				return e.cat != EspIds::Cat::Storage;
			}
		}
		return true;
	}

	// a barrel, a chest, a crate: the catalog's Storage (not decor's urns and sacks, clutter however much is in them)
	bool StoragePiece(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base) {
			return false;
		}
		for (const auto& e : EspIds::kCatalog) {
			if (e.id && e.cat == EspIds::Cat::Storage && (e.vanilla ? e.id : World::Ours(e.id)) == base->GetFormID()) {
				return true;
			}
		}
		return false;
	}

	// decor (crates, sacks, urns), a light, a seat: for show, nothing on them for sale, nobody shops at them
	bool ShowPiece(RE::FormID a_id)
	{
		const auto* r = a_id ? World::ByID(a_id) : nullptr;
		const auto* base = r ? r->GetBaseObject() : nullptr;
		if (!base) {
			return false;
		}
		for (const auto& e : EspIds::kCatalog) {
			if (e.id && (e.vanilla ? e.id : World::Ours(e.id)) == base->GetFormID()) {
				return e.cat == EspIds::Cat::Decor || e.cat == EspIds::Cat::Outdoor || e.cat == EspIds::Cat::Light || e.cat == EspIds::Cat::Seat;
			}
		}
		return false;
	}

	bool StaffPiece(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base) {
			return false;
		}
		for (const auto& e : EspIds::kCatalog) {
			if (e.id && e.cat == EspIds::Cat::Staff && (e.vanilla ? e.id : World::Ours(e.id)) == base->GetFormID()) {
				return true;
			}
		}
		return false;
	}

	bool StaffDoor(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		return base && base->Is(RE::FormType::Door) && StaffPiece(a_ref);
	}

	bool Private(const Shop& a_shop, RE::FormID a_ref)
	{
		if (!a_ref) {
			return false;
		}
		if (std::find(a_shop.closedOff.begin(), a_shop.closedOff.end(), a_ref) != a_shop.closedOff.end()) {
			return true;
		}
		return StaffPiece(World::ByID(a_ref));
	}

	std::vector<sim::StockItem> Stock(const Shop& a_shop, std::vector<Stack>& a_stacks)
	{
		a_stacks.clear();
		std::vector<sim::StockItem> out;
		// what's for sale: the goods put out by hand (the chests, shelves and cases are storage)
		for (const auto& g : a_shop.goods) {
			if (g.soldAway) {
				continue;  // (sold while you were away: off the shelf when the room loads)
			}
			if (Private(a_shop, g.ref) || Private(a_shop, g.on)) {
				continue;  // (the hands' own: in their room, on their dresser)
			}
			if (ShowPiece(g.on)) {
				continue;  // (on a crate or other decor, a light, a seat: for show. Customers went looking at crates)
			}
			auto* ref = World::ByID(g.ref);
			auto* item = ref ? (!ref->IsDisabled() ? ref->GetBaseObject() : nullptr) :
			                   (g.base ? RE::TESForm::LookupByID<RE::TESBoundObject>(g.base) : nullptr);  // (not loaded: what it is)
			if (!item || !sim::Sells(a_shop.kind, CatOf(item))) {
				continue;
			}
			// the same thing on the same furniture: one lot (a customer may take a few, from the top of the piles)
			const RE::FormID at = g.on ? g.on : g.ref;
			auto it = std::find_if(a_stacks.begin(), a_stacks.end(), [&](const Stack& a_s) { return a_s.good && a_s.item == item && a_s.shelf == at; });
			if (it != a_stacks.end()) {
				++it->count;
				it->goods.push_back(g.ref);
				++out[static_cast<std::size_t>(it - a_stacks.begin())].count;
				continue;
			}
			sim::StockItem s;
			s.key = static_cast<std::uint32_t>(a_stacks.size());
			s.cat = CatOf(item);
			s.value = (std::max)(1, item->GetGoldValue());
			s.count = 1;
			out.push_back(s);
			Stack st{ at, item, 1, g.ref };
			st.goods.push_back(g.ref);
			a_stacks.push_back(std::move(st));
		}
		// and what's in the shop's barrels and chests, but its Shop Chest (where goods come from: the hand's, and at
		// the tavern what's asked for at the counter). Customers come to them, look in, and take what they buy
		if (a_shop.kind != sim::ShopKind::Tavern) {
			auto* gold = World::Gold();
			for (const auto id : a_shop.furniture) {
				auto*       ref = World::ByID(id);
				auto*       base = ref ? ref->GetBaseObject() : nullptr;
				const char* nm = base ? base->GetName() : nullptr;
				if (!base || !base->Is(RE::FormType::Container) || ref->IsDisabled() || !nm || !*nm || Goods::IsShopChest(ref) ||
					Private(a_shop, id) || !StoragePiece(ref)) {
					continue;  // (only storage: decor's clutter that's a container, an urn, a sack, isn't for sale)
				}
				for (auto& [item, data] : ref->GetInventory()) {
					const auto count = data.first;
					if (!item || item == gold || count <= 0 || (data.second && data.second->IsQuestObject()) || !item->GetPlayable() ||
						!sim::Sells(a_shop.kind, CatOf(item))) {
						continue;
					}
					sim::StockItem s;
					s.key = static_cast<std::uint32_t>(a_stacks.size());
					s.cat = CatOf(item);
					s.value = (std::max)(1, item->GetGoldValue());
					s.count = count;
					out.push_back(s);
					a_stacks.push_back({ id, item, count });
				}
			}
		}
		if (!Display::kLayout) {
			return out;
		}
		std::vector<RE::FormID>     shelves;
		for (const auto id : a_shop.furniture) {
			shelves.push_back(id);
		}
		auto* gold = World::Gold();
		for (const auto id : shelves) {
			auto* ref = World::ByID(id);
			auto* base = ref ? ref->GetBaseObject() : nullptr;
			if (!base || !base->Is(RE::FormType::Container) || ref->IsDisabled() || !ForSale(ref) || Private(a_shop, id)) {
				continue;
			}
			for (auto& [item, data] : ref->GetInventory()) {
				const auto count = data.first;
				if (!item || item == gold || count <= 0 || (data.second && data.second->IsQuestObject()) || !sim::Sells(a_shop.kind, CatOf(item))) {
					continue;
				}
				sim::StockItem s;
				s.key = static_cast<std::uint32_t>(a_stacks.size());
				s.cat = CatOf(item);
				s.value = (std::max)(1, item->GetGoldValue());
				s.count = count;
				out.push_back(s);
				a_stacks.push_back({ id, item, count });
			}
		}
		return out;
	}

	std::vector<sim::StockItem> StorageStock(const Shop& a_shop, std::vector<Stack>& a_stacks)
	{
		a_stacks.clear();
		std::vector<sim::StockItem> out;
		auto*                       gold = World::Gold();
		for (auto* c : Goods::Storage(a_shop)) {
			for (auto& [item, data] : c->GetInventory()) {
				const auto count = data.first;
				if (!item || item == gold || count <= 0 || (data.second && data.second->IsQuestObject()) || !sim::Sells(a_shop.kind, CatOf(item))) {
					continue;
				}
				sim::StockItem s;
				s.key = static_cast<std::uint32_t>(a_stacks.size());
				s.cat = CatOf(item);
				s.value = (std::max)(1, item->GetGoldValue());
				s.count = count;
				out.push_back(s);
				a_stacks.push_back({ c->GetFormID(), item, count });
			}
		}
		return out;
	}

	void YardBox(const Shop& a_shop, float& a_x0, float& a_y0, float& a_x1, float& a_y1)
	{
		const float half = Config::Get().yardSize;
		a_x0 = a_y0 = -half;
		a_x1 = a_y1 = half;
		auto* b = World::ByID(a_shop.building);
		auto* base = b ? b->GetBaseObject() : nullptr;
		if (base) {
			// (Highmoon Hall's longhouse is 2200 long: a 25 m yard ended inside it)
			constexpr float kPast = 300.0f;
			const auto&     bd = base->boundData;
			const float     sc = b->GetScale();
			a_x0 = (std::min)(a_x0, bd.boundMin.x * sc - kPast);
			a_y0 = (std::min)(a_y0, bd.boundMin.y * sc - kPast);
			a_x1 = (std::max)(a_x1, bd.boundMax.x * sc + kPast);
			a_y1 = (std::max)(a_y1, bd.boundMax.y * sc + kPast);
		}
	}

	Shop* YardAt(const RE::NiPoint3& a_pos, RE::FormID a_worldspace)
	{
		Shop*       best = nullptr;
		float       bestD = 1e30f;
		for (auto& s : g_shops) {
			if (s.packed || s.worldspace != a_worldspace || !World::ByID(s.building)) {
				continue;
			}
			const float dx = a_pos.x - s.pos.x, dy = a_pos.y - s.pos.y;
			const float c = std::cos(s.yaw), sn = std::sin(s.yaw);
			const float lx = dx * c - dy * sn, ly = dx * sn + dy * c;  // (into the building's own axes)
			float       x0, y0, x1, y1;
			YardBox(s, x0, y0, x1, y1);
			if (lx >= x0 && lx <= x1 && ly >= y0 && ly <= y1 && std::fabs(a_pos.z - s.pos.z) < 2000.0f) {
				const float d = dx * dx + dy * dy;
				if (d < bestD) {
					bestD = d;
					best = &s;
				}
			}
		}
		return best;
	}

	bool InYard(const Shop& a_shop, const RE::NiPoint3& a_pos, std::string* a_why)
	{
		auto fail = [&](const char* a_s) {
			if (a_why) {
				*a_why = a_s;
			}
			return false;
		};
		auto* b = World::ByID(a_shop.building);
		auto* base = b ? b->GetBaseObject() : nullptr;
		if (!base) {
			return fail(Lang::T("Its building isn't here"));
		}
		const float dx = a_pos.x - a_shop.pos.x, dy = a_pos.y - a_shop.pos.y;
		const float c = std::cos(a_shop.yaw), sn = std::sin(a_shop.yaw);
		const float lx = dx * c - dy * sn, ly = dx * sn + dy * c;
		float x0, y0, x1, y1;
		YardBox(a_shop, x0, y0, x1, y1);
		if (lx < x0 || lx > x1 || ly < y0 || ly > y1) {
			return fail(Lang::T("Keep it in the yard: inside the square round the shop"));
		}
		return true;  // (right up to its walls and onto them: banners, signs, lanterns on the house itself)
	}

	Shop* Furnishing(bool* a_outside)
	{
		if (a_outside) {
			*a_outside = false;
		}
		if (auto* s = Current()) {
			return s;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cell = player ? player->GetParentCell() : nullptr;
		auto* ws = player ? player->GetWorldspace() : nullptr;
		if (!cell || cell->IsInteriorCell() || !ws) {
			return nullptr;
		}
		auto* s = YardAt(player->GetPosition(), ws->GetFormID());
		if (s && a_outside) {
			*a_outside = true;
		}
		return s;
	}

	bool SomethingToSell(const Shop& a_shop)
	{
		if (!NothingOut(a_shop)) {
			return true;
		}
		std::vector<Stack> st;
		return !a_shop.present && !StorageStock(a_shop, st).empty();  // (away: what's in the chests sells too)
	}

	void AddLog(Shop& a_shop, std::string a_text, int a_gold)
	{
		a_shop.log.push_front({ World::Hours(), std::move(a_text), a_gold });
		while (a_shop.log.size() > 60) {
			a_shop.log.pop_back();
		}
	}

	void Tip(Shop& a_shop, int a_gold, const char* a_who)
	{
		if (a_gold <= 0) {
			return;
		}
		a_shop.till += a_gold;
		a_shop.goldToday += a_gold;
		a_shop.goldTotal += a_gold;
		AddLog(a_shop, Lang::F("{who} left a tip for quick service", fmt::arg("who", a_who && *a_who ? a_who : Lang::T("Someone"))), a_gold);
	}

	namespace
	{
		std::string OrderWhat(const Shop::Order& a_o)
		{
			auto*       item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_o.item);
			const char* n = item ? item->GetName() : nullptr;
			const std::string name = n && *n ? n : Lang::T("something");
			return a_o.count > 1 ? fmt::format("{} {}", a_o.count, name) : name;
		}

		// orders let go past their day: the one who asked goes elsewhere, and says so
		void LapseOrders(Shop& a_s, double a_now)
		{
			for (auto it = a_s.orders.begin(); it != a_s.orders.end();) {
				if (a_now < it->due) {
					++it;
					continue;
				}
				AddLog(a_s, Lang::F("{who} gave up waiting for {what}", fmt::arg("who", it->who), fmt::arg("what", OrderWhat(*it))), 0);
				World::Notify(Lang::F("{shop}: {who} gave up waiting for {what}", fmt::arg("shop", a_s.name), fmt::arg("who", it->who), fmt::arg("what", OrderWhat(*it))));
				a_s.state.reputation = sim::ClampRep(a_s.state.reputation - 1.0f);
				it = a_s.orders.erase(it);
			}
		}
	}

	bool Reached(const Shop::Reach& a_r) { return World::Hours() - a_r.last < kReachDays * 24.0; }

	float WordOfMouth(const Shop& a_shop)
	{
		int places = 0;
		for (const auto& r : a_shop.reach) {
			places += Reached(r) ? 1 : 0;
		}
		return std::clamp(1.0f + 0.07f * static_cast<float>(places) + 0.0015f * static_cast<float>(a_shop.known.size()), 1.0f, 1.6f);
	}

	std::string PlaceName(RE::FormID a_loc)
	{
		auto*       l = RE::TESForm::LookupByID<RE::BGSLocation>(a_loc);
		const char* n = l ? l->GetName() : nullptr;
		return n && *n ? n : Lang::T("the wilds");
	}

	bool AddOrder(Shop& a_shop, const RE::TESBoundObject* a_item, int a_count, int a_pay, const char* a_who, RE::FormID a_actor)
	{
		if (!a_item || a_count <= 0 || static_cast<int>(a_shop.orders.size()) >= kMaxOrders ||
			std::any_of(a_shop.orders.begin(), a_shop.orders.end(), [&](const Shop::Order& o) { return o.item == a_item->GetFormID() || (a_actor && o.actor == a_actor); })) {
			return false;
		}
		Shop::Order o;
		o.id = 1;
		for (const auto& x : a_shop.orders) {
			o.id = (std::max)(o.id, x.id + 1);
		}
		o.item = a_item->GetFormID();
		o.count = a_count;
		o.pay = (std::max)(1, a_pay);
		o.due = World::Hours() + kOrderHours;
		o.who = a_who && *a_who ? a_who : Lang::T("Someone");
		o.actor = a_actor;
		a_shop.orders.push_back(o);
		AddLog(a_shop, Lang::F("{who} ordered {what}, for {gold} gold", fmt::arg("who", o.who), fmt::arg("what", OrderWhat(o)), fmt::arg("gold", o.pay)), 0);
		return true;
	}

	bool FillOrder(Shop& a_shop, int a_id, std::string& a_why)
	{
		auto it = std::find_if(a_shop.orders.begin(), a_shop.orders.end(), [&](const Shop::Order& o) { return o.id == a_id; });
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* item = it != a_shop.orders.end() ? RE::TESForm::LookupByID<RE::TESBoundObject>(it->item) : nullptr;
		if (!player || !item) {
			a_why = Lang::T("That order isn't there any more");
			return false;
		}
		int have = 0;
		for (const auto& [obj, data] : player->GetInventory([&](RE::TESBoundObject& a_o) { return &a_o == item; })) {
			have += data.first;
		}
		if (have < it->count) {
			a_why = Lang::F("You need {count} of them in your pack ({have} now)", fmt::arg("count", it->count), fmt::arg("have", have));
			return false;
		}
		player->RemoveItem(item, it->count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		a_shop.till += it->pay;
		a_shop.goldToday += it->pay;
		a_shop.goldTotal += it->pay;
		a_shop.soldToday += it->count;
		a_shop.soldTotal += it->count;
		a_shop.state.reputation = sim::ClampRep(a_shop.state.reputation + 2.0f);
		AddLog(a_shop, Lang::F("{who}'s order: {what}, brought", fmt::arg("who", it->who), fmt::arg("what", OrderWhat(*it))), it->pay);
		a_shop.orders.erase(it);
		return true;
	}

	void DropOrder(Shop& a_shop, int a_id)
	{
		auto it = std::find_if(a_shop.orders.begin(), a_shop.orders.end(), [&](const Shop::Order& o) { return o.id == a_id; });
		if (it == a_shop.orders.end()) {
			return;
		}
		AddLog(a_shop, Lang::F("Turned down {who}'s order for {what}", fmt::arg("who", it->who), fmt::arg("what", OrderWhat(*it))), 0);
		a_shop.state.reputation = sim::ClampRep(a_shop.state.reputation - 0.5f);
		a_shop.orders.erase(it);
	}

	void Sold(Shop& a_shop, const Stack& a_stack, int a_count, int a_gold, sim::CustomerKind a_who, const char* a_buyer, bool a_toast)
	{
		const int n = TakeOff(a_shop, a_stack, a_count);
		if (n > 0) {
			Paid(a_shop, a_stack.item, n, a_gold, a_who, a_buyer, a_toast);
		}
	}

	int TakeOff(Shop& a_shop, const Stack& a_stack, int a_count)
	{
		auto* shelf = World::ByID(a_stack.shelf);
		if (!a_stack.item || a_count <= 0) {
			return 0;
		}
		if (a_stack.good) {
			// the things themselves go (each from the top of its pile; their places kept for a hand to fill)
			int sold = 0;
			for (const auto id : a_stack.goods) {
				if (sold >= a_count) {
					break;
				}
				auto g = std::find_if(a_shop.goods.begin(), a_shop.goods.end(), [&](const Shop::Good& a_g) { return a_g.ref == id; });
				if (g == a_shop.goods.end() || g->soldAway) {
					continue;
				}
				if (World::ByID(id)) {
					Goods::Sold(a_shop, id);
				} else {
					g->soldAway = true;  // (away, the room unloaded: off the shelf the next time it loads)
				}
				++sold;
			}
			a_count = (std::max)(sold, 1);
		} else if (!shelf) {
			return 0;
		} else {
			shelf->RemoveItem(a_stack.item, a_count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		if (shelf && !a_stack.good) {
			Display::Refresh(shelf);
		}
		return a_count;
	}

	void Paid(Shop& a_shop, const RE::TESBoundObject* a_item, int a_count, int a_gold, sim::CustomerKind a_who, const char* a_buyer, bool a_toast)
	{
		if (!a_item || a_count <= 0) {
			return;
		}
		const int gold = (std::max)(1, static_cast<int>(std::round(a_gold * Config::Get().sellScale)));
		a_shop.till += gold;
		if (!a_shop.hires.empty()) {
			a_shop.wageTakings += gold;  // (the hands' tenth of it, at the day's end)
		}
		RollDay(a_shop, World::Hours());
		a_shop.soldToday += a_count;
		a_shop.goldToday += gold;
		a_shop.soldTotal += a_count;
		a_shop.goldTotal += gold;
		const char* iname = a_item->GetName();
		a_shop.bestSellers[iname && *iname ? iname : "goods"] += a_count;
		const std::string who = a_buyer && *a_buyer ? std::string(a_buyer) : Lang::F("A {customer}", fmt::arg("customer", Lang::T(sim::CustomerName(a_who))));
		AddLog(a_shop, Lang::F("{who} bought {what}", fmt::arg("who", who), fmt::arg("what", Named(a_item, a_count))), gold);
		if (a_toast && Config::Get().toasts) {
			World::Notify(Lang::F("{who} bought {what} ({gold} gold)", fmt::arg("who", who), fmt::arg("what", Named(a_item, a_count)), fmt::arg("gold", gold)), "ITMGoldUp");
		}
	}

	void CatchUp(Shop& a_shop, bool a_report)
	{
		const double now = World::Hours();
		if (a_shop.packed) {  // put away: no trade, no rent
			a_shop.lastSim = now;
			a_shop.lastUpkeepDay = Day(now);
			return;
		}
		ChargeUpkeep(a_shop, now);
		if (a_shop.lastSim <= 0.0 || now < a_shop.lastSim) {
			a_shop.lastSim = now;
			return;
		}
		if (now - a_shop.lastSim < 0.25) {
			return;
		}
		if (a_shop.present) {
			a_shop.lastSim = now;  // the real customers are the trade while you're here
			return;
		}
		// The time away, an hour or so at a time: customers buy what's out on the shelves, and once nothing's left out,
		// what's in the chests and barrels (only while you're away: in the shop, only what's out)
		const double span = now - a_shop.lastSim;
		const double step = (std::max)(1.0, span / 72.0);
		a_shop.state.flyers = Config::Get().flyers;
		int          gold = 0, visitors = 0;
		for (double t = a_shop.lastSim; t < now;) {
			const double t2 = (std::min)(now, t + step);
			std::vector<Stack> stacks;
			auto               stock = Stock(a_shop, stacks);
			if (stock.empty()) {
				stock = StorageStock(a_shop, stacks);
			}
			if (!stock.empty()) {
				auto r = sim::SimulateAway(a_shop.state, stock, t, t2, g_rng);
				for (const auto& sale : r.sales) {
					if (sale.key < stacks.size()) {
						Sold(a_shop, stacks[sale.key], sale.count, sale.gold, sale.who, nullptr, false);
						gold += sale.gold;
					}
				}
				a_shop.state.reputation = sim::ClampRep(a_shop.state.reputation + r.repDelta);
				visitors += r.visitors;
			}
			t = t2;
		}
		a_shop.lastSim = now;
		a_shop.visitorsTotal += visitors;
		a_shop.awayVisitors += visitors;
		a_shop.awayGold += gold;
		if (a_report && a_shop.awayVisitors > 0) {
			World::Notify(Lang::F("{shop}: {count} customers while you were away, {gold} gold in the till", fmt::arg("shop", a_shop.name),
			fmt::arg("count", a_shop.awayVisitors), fmt::arg("gold", a_shop.till)));
			a_shop.awayVisitors = 0;
			a_shop.awayGold = 0;
		}
	}

	void Collect(Shop& a_shop, int a_amount, bool a_notify)
	{
		auto*     player = RE::PlayerCharacter::GetSingleton();
		const int take = a_amount < 0 ? a_shop.till : (std::min)(a_amount, a_shop.till);
		if (!player || take <= 0) {
			return;
		}
		player->AddObjectToContainer(World::Gold(), nullptr, take, nullptr);
		a_shop.till -= take;
		AddLog(a_shop, a_shop.till > 0 ? Lang::F("You took {gold} gold from the till ({left} left in it)", fmt::arg("gold", take), fmt::arg("left", a_shop.till)) :
		                                 Lang::F("You took {gold} gold from the till", fmt::arg("gold", take)), 0);
		if (a_notify) {
			World::Notify(Lang::F("{gold} gold collected", fmt::arg("gold", take)), "ITMGoldUp");
		}
	}

	int PutIn(Shop& a_shop, int a_amount)
	{
		auto*     player = RE::PlayerCharacter::GetSingleton();
		const int put = player ? (std::min)(a_amount, static_cast<int>(player->GetGoldAmount())) : 0;
		if (put <= 0) {
			return 0;
		}
		player->RemoveItem(World::Gold(), put, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		a_shop.till += put;
		AddLog(a_shop, Lang::F("You put {gold} gold in the till ({left} in it now)", fmt::arg("gold", put), fmt::arg("left", a_shop.till)), 0);
		spdlog::info("{}: you put {} gold in the till ({} in it now)", a_shop.name, put, a_shop.till);
		return put;
	}

	bool ServesFromChest(const Shop& a_shop)
	{
		std::vector<Stack> st;
		return a_shop.kind == sim::ShopKind::Tavern && (!a_shop.hires.empty() || a_shop.serveYourself) && !StorageStock(a_shop, st).empty();
	}

	// (the tavern, a hand at its counter or you serving: what's in its Shop Chest is asked for there, out or not)
	bool NothingOut(const Shop& a_shop)
	{
		if (!a_shop.goods.empty() || ServesFromChest(a_shop)) {
			return false;
		}
		std::vector<Stack> st;
		return Stock(a_shop, st).empty();  // (none put out: something in its barrels and chests, then)
	}

	void NoteOpen(Shop& a_shop)
	{
		const int today = Day(World::Hours());
		auto&     v = a_shop.openDays;
		if (a_shop.state.open && !a_shop.packed) {
			// open all along since openFrom (it was seen open then, and not shut since): each of those days
			const int from = a_shop.openFrom >= 0 && a_shop.openFrom <= today ? (std::max)(a_shop.openFrom, today - 120) : today;
			for (int d = from; d <= today; ++d) {
				if (std::find(v.begin(), v.end(), d) == v.end()) {
					v.push_back(d);
				}
			}
			a_shop.openFrom = today;
		} else {
			a_shop.openFrom = -1;
		}
		// (kept no longer than they can be asked about: a quarter's)
		std::erase_if(v, [&](int d) { return d < today - 120 || d > today; });
	}

	int OpenDays(const Shop& a_shop, int a_from, int a_to)
	{
		return static_cast<int>(std::count_if(a_shop.openDays.begin(), a_shop.openDays.end(), [&](int d) { return d >= a_from && d < a_to; }));
	}

	bool NeedsHand(const Shop& a_shop) { return a_shop.kind == sim::ShopKind::Tavern && a_shop.hires.empty(); }

	void SetOpen(Shop& a_shop, bool a_open)
	{
		if (a_shop.state.open == a_open) {
			return;
		}
		if (a_open && NeedsHand(a_shop)) {
			World::Notify(Lang::F("{shop} needs a hired hand to open: a tavern has someone to pour", fmt::arg("shop", a_shop.name)));
			return;
		}
		if (a_open && NothingOut(a_shop)) {
			World::Notify(Lang::F("{shop} has nothing out to sell: put goods out first", fmt::arg("shop", a_shop.name)));
			return;
		}
		CatchUp(a_shop, false);  // the time before counts as it was
		NoteOpen(a_shop);
		a_shop.state.open = a_open;
		NoteOpen(a_shop);
		AddLog(a_shop, a_open ? Lang::T("Opened for business") : Lang::T("Closed up"), 0);
		World::Notify(a_open ? Lang::F("{shop} is open", fmt::arg("shop", a_shop.name)) : Lang::F("{shop} is closed", fmt::arg("shop", a_shop.name)));
	}

	namespace
	{
		// The room's other doors to the street, in order (the n-th matches the building's n-th other doorway)
		std::vector<const EspIds::MoreExit*> MoreExitsOf(sim::ShopKind a_kind)
		{
			std::vector<const EspIds::MoreExit*> out;
			const int i = InteriorIndex(a_kind);
			for (const auto& e : EspIds::kMoreExits) {
				if (i >= 0 && e.door && e.shop == i) {
					out.push_back(&e);
				}
			}
			return out;
		}
	}

	namespace
	{
		// Every door of the shop's, outside and in, shut (the one you used swung open, and nobody's left to close it)
		void ShutDoors(const Shop& a_s)
		{
			std::vector<RE::FormID> doors{ a_s.door };
			doors.insert(doors.end(), a_s.moreDoors.begin(), a_s.moreDoors.end());
			if (const auto* f = Forms(a_s.kind)) {
				doors.push_back(World::Ours(f->exitDoor));
				for (const auto& e : EspIds::kMoreExits) {
					if (e.door && e.shop == InteriorIndex(a_s.kind)) {
						doors.push_back(World::Ours(e.door));
					}
				}
			}
			for (const auto id : doors) {
				if (auto* d = World::ByID(id); d && d->Is3DLoaded()) {
					RE::BGSOpenCloseForm::SetOpenState(d, false, true);  // (at once)
				}
			}
		}

		void ShutDoorsSoon(int a_shopId)
		{
			// Once you're through: never as you use it. Shut at once as it was used, a door sometimes didn't take you
			// through (shut under the game as it opened it: 0.16.3's log, the front door used five times in five
			// seconds before it went). Then a few times more, as the side you arrive at may take a while to load
			std::thread([a_shopId]() {
				for (const int ms : { 1500, 2500, 4000, 7000 }) {
					std::this_thread::sleep_for(std::chrono::milliseconds(ms));
					SKSE::GetTaskInterface()->AddTask([a_shopId]() {
						if (auto* s = ById(a_shopId)) {
							ShutDoors(*s);
						}
					});
				}
			}).detach();
		}
	}

	namespace
	{
		// Your followers (and your summons) with you as you go through a shop's door: the shop's doors aren't the
		// game's load doors (you're moved by Hearthshop), so the game never brought them through: they turned up later
		// wherever it put them, in a wall across the room. Those following you (not told to wait), near you
		std::vector<RE::FormID> FollowersOf(RE::Actor* a_player)
		{
			std::vector<RE::FormID> out;
			auto*                   pl = RE::ProcessLists::GetSingleton();
			static auto*            s_current = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // Skyrim.esm: CurrentFollowerFaction
			if (!pl || !a_player) {
				return out;
			}
			for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles }) {
				for (auto& h : *list) {
					auto  ptr = h.get();
					auto* a = ptr.get();
					if (!a || a->IsDead() || a->IsPlayerRef() || a->IsOnMount()) {
						continue;
					}
					const bool mine = a->IsPlayerTeammate() || (s_current && a->IsInFaction(s_current)) ||
					                  (a->IsCommandedActor() && a->GetCommandingActor().get() == a_player);
					if (!mine || a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWaitingForPlayer) > 0.0f) {
						continue;  // (told to wait: left where they are)
					}
					if (a->GetParentCell() != a_player->GetParentCell() && a->GetPosition().GetDistance(a_player->GetPosition()) > 4000.0f) {
						continue;
					}
					out.push_back(a->GetFormID());
				}
			}
			return out;
		}

		void BringFollowers(const std::vector<RE::FormID>& a_ids, RE::TESObjectREFR* a_to, const char* a_shop)
		{
			if (a_ids.empty() || !a_to) {
				return;
			}
			for (const auto id : a_ids) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(id)) {
					a->MoveTo(a_to);
					spdlog::info("{}: {} ({:08X}) brought through the door with you", a_shop, a->GetDisplayFullName() ? a->GetDisplayFullName() : "?", id);
				}
			}
			// (and once you're through: anyone not by you then (put elsewhere by the game as the room loaded), to you)
			std::thread([a_ids]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(2500));
				SKSE::GetTaskInterface()->AddTask([a_ids]() {
					auto* player = RE::PlayerCharacter::GetSingleton();
					for (const auto id : a_ids) {
						auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
						if (!a || !player || a->IsDead() || a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWaitingForPlayer) > 0.0f) {
							continue;
						}
						if (a->GetParentCell() != player->GetParentCell() || a->GetPosition().GetDistance(player->GetPosition()) > 600.0f) {
							spdlog::info("{} ({:08X}) not by you after the door: put by you", a->GetDisplayFullName() ? a->GetDisplayFullName() : "?", id);
							a->MoveTo(player);
						}
					}
				});
			}).detach();
		}
	}

	void GoInside(Shop& a_shop, RE::Actor* a_who, RE::FormID a_by)
	{
		Perf::Timed t("going in");
		const auto* f = Forms(a_shop.kind);
		auto*       entry = f ? World::ByID(World::Ours(f->entry)) : nullptr;
		// by one of the building's other doors: in by the room's matching one, if it has one
		if (const auto it = std::find(a_shop.moreDoors.begin(), a_shop.moreDoors.end(), a_by); a_by && it != a_shop.moreDoors.end()) {
			const auto k = static_cast<std::size_t>(it - a_shop.moreDoors.begin());
			const auto exits = MoreExitsOf(a_shop.kind);
			if (k < exits.size() && exits[k]->entry) {
				if (auto* e = World::ByID(World::Ours(exits[k]->entry))) {
					entry = e;
				}
			}
		}
		if (!entry || !a_who) {
			if (a_who && a_who->IsPlayerRef()) {
				spdlog::error("{}: no way in: the arrival marker {:08X} isn't in the game", a_shop.name, f ? World::Ours(f->entry) : 0);
				World::Notify(Lang::T("The door is stuck (Hearthshop.esp is missing or out of date)"));
			}
			return;
		}
		std::vector<RE::FormID> with;
		if (a_who->IsPlayerRef()) {
			spdlog::info("{}: going in (to {:08X})", a_shop.name, entry->GetFormID());
			with = FollowersOf(a_who);
		}
		a_who->MoveTo(entry);
		if (a_who->IsPlayerRef()) {
			BringFollowers(with, entry, a_shop.name.c_str());
			ShutDoorsSoon(a_shop.id);
		}
	}

	void GoOutside(Shop& a_shop, RE::Actor* a_who, RE::FormID a_by)
	{
		Perf::Timed t("going out");
		auto* out = World::ByID(a_shop.outside);
		// by one of the room's other doors: out by the building's matching one, if it has one
		const auto exits = MoreExitsOf(a_shop.kind);
		for (std::size_t k = 0; a_by && k < exits.size(); ++k) {
			if (World::Ours(exits[k]->door) == a_by && k < a_shop.moreOutside.size()) {
				if (auto* m = World::ByID(a_shop.moreOutside[k])) {
					out = m;
				}
			}
		}
		if (!out) {
			out = World::ByID(a_shop.door);
		}
		if (!out || !a_who) {
			spdlog::error("{}: no way out: its front door and the marker outside are gone", a_shop.name);
			return;
		}
		std::vector<RE::FormID> with;
		if (a_who->IsPlayerRef()) {
			spdlog::info("{}: going out (to {:08X})", a_shop.name, out->GetFormID());
			with = FollowersOf(a_who);
			Customers::SendAllHome();
		}
		a_who->MoveTo(out);
		if (a_who->IsPlayerRef()) {
			BringFollowers(with, out, a_shop.name.c_str());
			ShutDoorsSoon(a_shop.id);
		}
	}

	bool IsShopDoor(const RE::TESObjectREFR* a_ref, Shop** a_shop, bool& a_inside)
	{
		if (!a_ref) {
			return false;
		}
		const auto id = a_ref->GetFormID();
		for (auto& s : g_shops) {
			if ((s.door && id == s.door) || std::find(s.moreDoors.begin(), s.moreDoors.end(), id) != s.moreDoors.end()) {
				*a_shop = &s;
				a_inside = false;
				return true;
			}
			const auto* f = Forms(s.kind);
			bool        out = f && f->exitDoor && id == World::Ours(f->exitDoor);
			for (const auto& e : EspIds::kMoreExits) {
				out = out || (e.door && e.shop == InteriorIndex(s.kind) && id == World::Ours(e.door));
			}
			if (out) {
				*a_shop = &s;
				a_inside = true;
				return true;
			}
		}
		return false;
	}

	void OnDataLoaded()
	{
		if (auto* src = RE::ScriptEventSourceHolder::GetSingleton()) {
			static ActivateSink s_sink;
			src->AddEventSink<RE::TESActivateEvent>(&s_sink);
		}
		if (!EspIds::kGenerated) {
			spdlog::warn("Hearthshop.esp's forms aren't built into this DLL yet (tools/make_esp.py): buying shops is off");
		} else {
			// finds where the game put our forms (logged), and checks each shop's are there
			for (int k = 0; k < 6; ++k) {
				const auto& f = EspIds::kShops[k];
				const bool  ok = RE::TESForm::LookupByID(World::Ours(f.building)) && RE::TESForm::LookupByID(World::Ours(f.door)) &&
				                RE::TESForm::LookupByID(World::Ours(f.cell)) && RE::TESForm::LookupByID(World::Ours(f.entry)) &&
				                RE::TESForm::LookupByID(World::Ours(f.exitDoor));
				if (!ok) {
					spdlog::error("{}: some of its forms are missing from {} (building {:08X})", sim::KindName(static_cast<sim::ShopKind>(k)),
						EspIds::kPlugin, World::Ours(f.building));
				}
			}
		}
	}

	namespace
	{
		// Inside, the doors to the street go by where they lead (the worldspace: "Skyrim", "Whiterun"), as the game's do
		// Once a visit, a shop's room put right: the doors between its rooms taken out (the ways out stay: the front door
		// and the other one), and a fire pit with no fire in it lit (the Clothier's: its fire sat on a spit that went
		// with the clutter), with the flames and firelight the catalog's Fire Pit brings
		void TidyRoom(Shop* a_cur)
		{
			static RE::FormID s_done = 0;
			auto*             player = RE::PlayerCharacter::GetSingleton();
			auto*             cell = player ? player->GetParentCell() : nullptr;
			const auto*       f = a_cur ? Forms(a_cur->kind) : nullptr;
			if (!f || !cell || cell->GetFormID() != World::Ours(f->cell) || !cell->IsAttached()) {
				s_done = 0;
				return;
			}
			if (s_done == cell->GetFormID()) {
				return;
			}
			s_done = cell->GetFormID();
			std::set<RE::FormID> keep{ World::Ours(f->exitDoor) };
			for (const auto& e : EspIds::kMoreExits) {
				if (e.door && e.shop == InteriorIndex(a_cur->kind)) {
					keep.insert(World::Ours(e.door));
				}
			}
			// (the room's own references: none you placed). From the room's ID: Ours(0) is 0, and no door matched
			const RE::FormID ours = World::Ours(f->cell) & 0xFFFFF000;
			auto modelOf = [](RE::TESBoundObject* a_b) {
				auto*       m = a_b ? a_b->As<RE::TESModel>() : nullptr;
				std::string s = m && m->GetModel() ? m->GetModel() : "";
				std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return s;
			};
			std::vector<RE::TESObjectREFR*> doors, pits, fires;
			cell->ForEachReference([&](RE::TESObjectREFR* a_r) {
				auto* b = a_r ? a_r->GetBaseObject() : nullptr;
				if (!b || a_r->IsDisabled()) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				if (b->Is(RE::FormType::Door) && (a_r->GetFormID() & 0xFFFFF000) == ours && !keep.count(a_r->GetFormID())) {
					doors.push_back(a_r);
				}
				const auto m = modelOf(b);
				if (m.find("firepit") != std::string::npos) {
					pits.push_back(a_r);
				} else if (m.find("fxfire") != std::string::npos || m.find("embers") != std::string::npos || m.find("burning") != std::string::npos) {
					fires.push_back(a_r);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			for (auto* d : doors) {
				d->Disable();
			}
			int lit = 0;
			auto* flames = RE::TESForm::LookupByID<RE::TESBoundObject>(0x00033DA4);  // FXfireWithEmbersHeavy (the Fire Pit's)
			auto* glow = RE::TESForm::LookupByID<RE::TESBoundObject>(0x00059B71);    // FarmInteriorFireLight01
			for (auto* pit : pits) {
				const auto& bd = pit->GetBaseObject()->boundData;  // (the pit's box, in its own frame)
				const float cx = (bd.boundMin.x + bd.boundMax.x) * 0.5f, cy = (bd.boundMin.y + bd.boundMax.y) * 0.5f;
				const float sx = static_cast<float>(bd.boundMax.x - bd.boundMin.x), sy = static_cast<float>(bd.boundMax.y - bd.boundMin.y);
				const float yaw = pit->GetAngleZ(), c = std::cos(yaw), s = std::sin(yaw), sc = pit->GetScale();
				auto at = [&](float a_x, float a_y, float a_z) {  // (the game turns local (x, y) to (x c + y s, -x s + y c))
					return pit->GetPosition() + RE::NiPoint3((a_x * c + a_y * s) * sc, (-a_x * s + a_y * c) * sc, a_z * sc);
				};
				const bool burning = std::any_of(fires.begin(), fires.end(), [&](RE::TESObjectREFR* a_f) {
					return World::Dist2D(a_f->GetPosition(), at(cx, cy, 0.0f)) < 0.5f * (std::max)(sx, sy) * sc + 20.0f;
				});
				if (burning || !flames || !glow) {
					continue;
				}
				// a long pit: two fires along it, as the catalog's Long Fire Pit
				std::vector<RE::NiPoint3> spots;
				if ((std::max)(sx, sy) > 220.0f) {
					const float k = (std::max)(sx, sy) * 0.25f;
					spots = sx >= sy ? std::vector<RE::NiPoint3>{ at(cx - k, cy, 4.0f), at(cx + k, cy, 4.0f) } :
					                   std::vector<RE::NiPoint3>{ at(cx, cy - k, 4.0f), at(cx, cy + k, 4.0f) };
				} else {
					spots = { at(cx, cy, 4.0f) };
				}
				for (const auto& p : spots) {
					if (auto* r = World::Place(pit, flames)) {
						World::MoveRef(r, p, yaw);
					}
				}
				if (auto* r = World::Place(pit, glow)) {
					World::MoveRef(r, at(cx, cy, 70.0f), yaw);
				}
				++lit;
			}
			spdlog::info("{}: {} door(s) between its rooms taken out; {} fire pit(s), {} lit", a_cur->name, doors.size(), pits.size(), lit);
		}

		// A piece placed while aiming touches nothing (its collision on the layer nothing hits); putting it down loads it
		// again from its model, which gives it back. When that reload didn't take, a counter or shelf was left with no
		// collision (walked through, things fell through it), and the save kept it. Looked at now and then while you're
		// at the shop: any left so, back on the static layer
		void Unghost(Shop& a_s, float a_dt)
		{
			static float s_t = 0.0f;
			if ((s_t += a_dt) < 1.0f || Placement::Active()) {
				return;
			}
			s_t = 0.0f;
			auto ghosted = [](RE::NiAVObject* a_root) {
				bool g = false;
				RE::BSVisit::TraverseScenegraphCollision(a_root, [&](RE::bhkNiCollisionObject* a_c) {
					auto* rb = a_c && a_c->body ? ::netimmerse_cast<RE::bhkRigidBody*>(a_c->body.get()) : nullptr;
					auto* hk = rb ? rb->GetRigidBody() : nullptr;
					auto* col = hk ? hk->GetCollidable() : nullptr;
					if (col && col->GetCollisionLayer() == RE::COL_LAYER::kNonCollidable) {
						g = true;
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				return g;
			};
			int fixed = 0;
			for (const auto* list : { &a_s.furniture, &a_s.yard }) {
				for (const auto id : *list) {
					auto* r = World::ByID(id);
					auto* root = r && !r->IsDisabled() && !r->As<RE::Actor>() ? r->Get3D() : nullptr;
					if (root && ghosted(root)) {
						r->SetCollision(true);
						root->SetCollisionLayer(RE::COL_LAYER::kStatic);
						++fixed;
					}
				}
			}
			if (fixed) {
				spdlog::info("{}: {} piece(s) had no collision (left from placing): given it back", a_s.name, fixed);
				Customers::LayoutChanged();
			}
		}

		void NameWaysOut(Shop* a_cur)
		{
			static RE::FormID s_named = 0;  // the room last named (once per visit)
			auto*             player = RE::PlayerCharacter::GetSingleton();
			auto*             cell = player ? player->GetParentCell() : nullptr;
			const auto*       f = a_cur ? Forms(a_cur->kind) : nullptr;
			if (!f || !cell || cell->GetFormID() != World::Ours(f->cell)) {
				s_named = 0;
				return;
			}
			if (s_named == cell->GetFormID()) {
				return;
			}
			auto*       ws = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_cur->worldspace);
			const char* where = ws && ws->GetName() && *ws->GetName() ? ws->GetName() : Lang::T("Outside");
			std::vector<RE::FormID> doors{ World::Ours(f->exitDoor) };
			for (const auto& e : EspIds::kMoreExits) {
				if (e.door && e.shop == InteriorIndex(a_cur->kind)) {
					doors.push_back(World::Ours(e.door));
				}
			}
			int named = 0;
			for (const auto id : doors) {
				if (auto* d = World::ByID(id); d && d->Is3DLoaded()) {
					d->SetDisplayName(RE::BSFixedString(where), true);
					++named;
				}
			}
			if (named == static_cast<int>(doors.size())) {
				s_named = cell->GetFormID();
			}
		}
	}

	namespace
	{
		// ---- the map markers: one for each kind of shop (Hearthshop.esp's, in Skyrim's worldspace), put in front of
		// your shop of that kind, named for it, shown and travelled to; hidden while you have none (or it's packed)
		constexpr RE::FormID kTamriel = 0x3C;

		RE::TESObjectREFR* MapMarkerOf(sim::ShopKind a_k)
		{
			const int k = static_cast<int>(a_k);
			if (k < 0 || k >= static_cast<int>(std::size(EspIds::kMapMarkers)) || !EspIds::kMapMarkers[k]) {
				return nullptr;
			}
			return World::ByID(World::Ours(EspIds::kMapMarkers[k]));
		}

		RE::MapMarkerData* MarkerData(RE::TESObjectREFR* a_m)
		{
			auto* x = a_m ? a_m->extraList.GetByType<RE::ExtraMapMarker>() : nullptr;
			return x ? x->mapData : nullptr;
		}

		// on Skyrim's own map: in Skyrim, or in a walled city in it (Whiterun &c. share Skyrim's ground plan)
		bool OnSkyrimsMap(RE::FormID a_ws)
		{
			for (auto* ws = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_ws); ws; ws = ws->parentWorld) {
				if (ws->GetFormID() == kTamriel) {
					return true;
				}
			}
			return false;
		}

		// where you arrive: the street in front of its door (no marker there: in front of the building)
		bool ArrivalOf(const Shop& a_s, RE::NiPoint3& a_pos)
		{
			if (auto* o = World::ByID(a_s.outside)) {
				a_pos = o->GetPosition();
				return true;
			}
			const RE::NiPoint3 dir(std::sin(a_s.yaw), std::cos(a_s.yaw), 0.0f);
			a_pos = a_s.pos + dir * 170.0f;
			return true;
		}

		void UpdateMapMarkers()
		{
			for (int k = 0; k < sim::kShopKinds; ++k) {
				auto* m = MapMarkerOf(static_cast<sim::ShopKind>(k));
				auto* d = MarkerData(m);
				if (!d) {
					continue;
				}
				const Shop* s = nullptr;
				for (const auto& x : g_shops) {
					if (static_cast<int>(x.kind) == k && !x.packed && OnSkyrimsMap(x.worldspace)) {
						s = &x;
					}
				}
				RE::NiPoint3 at;
				if (!s || !ArrivalOf(*s, at)) {
					// none (or packed): off the map, and off the compass: disabled (only hidden, it was found again and
					// again as you went by, a note each time)
					d->flags.reset(RE::MapMarkerData::Flag::kVisible, RE::MapMarkerData::Flag::kCanTravelTo);
					if (!m->IsDisabled()) {
						m->Disable();
					}
					continue;
				}
				if (m->IsDisabled()) {
					m->Enable(false);
				}
				if (m->GetPosition().GetDistance(at) > 5.0f) {
					m->SetPosition(at);
					m->SetAngle(RE::NiPoint3(0.0f, 0.0f, s->yaw));
				}
				d->flags.set(RE::MapMarkerData::Flag::kVisible, RE::MapMarkerData::Flag::kCanTravelTo);
				const char* now = d->locationName.fullName.c_str();
				if (!now || s->name != now) {
					d->locationName.fullName = s->name;
				}
			}
		}

		// Travelled (from the map) to a shop's marker whose shop is in a walled city: the marker stands in Skyrim, over
		// the city, so on through to the street in front of the shop.
		struct Onward
		{
			int          shop = 0;
			RE::NiPoint3 to;
			float        age = 0.0f;
		};
		std::optional<Onward> g_onward;

		void WatchTravel(float a_dt)
		{
			static auto         s_mapAt = std::chrono::steady_clock::time_point{};
			static RE::FormID   s_lastWs = 0;
			static RE::NiPoint3 s_lastPos;
			auto*               player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (auto* ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(RE::MapMenu::MENU_NAME)) {
				s_mapAt = now;
			}
			auto*            ws = player->GetWorldspace();
			const RE::FormID wsId = ws ? ws->GetFormID() : 0;
			const auto       pos = player->GetPosition();
			const bool       jumped = wsId != s_lastWs || pos.GetDistance(s_lastPos) > 3000.0f;
			s_lastWs = wsId;
			s_lastPos = pos;
			if (g_onward) {
				// (arrived in the city: on to the shop's front)
				g_onward->age += a_dt;
				const Shop* s = nullptr;
				for (const auto& x : g_shops) {
					if (x.id == g_onward->shop) {
						s = &x;
					}
				}
				if (!s || g_onward->age > 30.0f) {
					g_onward.reset();
				} else if (wsId == s->worldspace && player->Is3DLoaded() && World::Dist2D(pos, s->pos) < 1500.0f) {
					if (World::Dist2D(pos, g_onward->to) > 60.0f) {
						player->SetPosition(g_onward->to, true);
					}
					g_onward.reset();
				}
				return;
			}
			if (!jumped || wsId != kTamriel || now - s_mapAt > std::chrono::seconds(60)) {
				return;
			}
			for (const auto& s : g_shops) {
				if (s.packed || s.worldspace == kTamriel || !OnSkyrimsMap(s.worldspace)) {
					continue;
				}
				auto* m = MapMarkerOf(s.kind);
				if (!m || World::Dist2D(pos, m->GetPosition()) > 700.0f) {
					continue;
				}
				s_mapAt = {};
				auto* to = World::ByID(s.outside);
				to = to ? to : World::ByID(s.building);
				if (!to) {
					break;
				}
				spdlog::info("Travelled to {}'s marker: on into the city, to its door", s.name);
				if (!s.outside) {
					Onward o;
					o.shop = s.id;
					ArrivalOf(s, o.to);
					g_onward = o;
				}
				const RE::FormID tid = to->GetFormID();
				SKSE::GetTaskInterface()->AddTask([tid]() {
					auto* p = RE::PlayerCharacter::GetSingleton();
					if (auto* t = World::ByID(tid); p && t) {
						p->MoveTo(t);
					}
				});
				break;
			}
		}
	}

	void Tick(float a_dt)
	{
		WatchTravel(a_dt);
		g_tickAcc += a_dt;
		if (g_tickAcc < 1.0f) {
			return;
		}
		g_tickAcc = 0.0f;
		UpdateMapMarkers();
		Perf::Timed  t("shops (each second: trade while you're away)");
		const double now = World::Hours();
		Shop*        cur = nullptr;
		for (auto& s : g_shops) {
			RollDay(s, now);
			LapseOrders(s, now);
			std::erase_if(s.reach, [](const Shop::Reach& r) { return !Reached(r); });  // (talked of no more: forgotten)
			s.state.word = WordOfMouth(s);
			// a tavern whose hand's gone (quit, let go): it shuts
			if (s.state.open && !s.packed && NeedsHand(s)) {
				CatchUp(s, false);
				NoteOpen(s);
				s.state.open = false;
				NoteOpen(s);
				AddLog(s, Lang::T("Closed: no hand to pour"), 0);
				World::Notify(Lang::F("{shop} closed: a tavern needs a hired hand", fmt::arg("shop", s.name)));
			}
			// nothing out to sell (the last sold, or all put away): it shuts
			if (s.state.open && !s.packed && !SomethingToSell(s)) {
				CatchUp(s, false);
				NoteOpen(s);
				s.state.open = false;
				NoteOpen(s);
				AddLog(s, Lang::T("Closed: nothing left out to sell"), 0);
				World::Notify(Lang::F("{shop} closed: nothing left out to sell", fmt::arg("shop", s.name)));
			}
			const bool here = IsPresent(s);
			if (here && !s.present) {
				// coming back: what happened while you were away, then the shelves laid out
				s.present = false;
				CatchUp(s, true);
				s.present = true;
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					Display::RefreshCell(player->GetParentCell());
				}
			} else if (!here && s.present) {
				s.present = false;
				s.lastSim = now;
			}
			if (here) {
				cur = &s;
				ChargeUpkeep(s, now);
				s.lastSim = now;
			} else if (now - s.lastSim >= 1.0) {
				CatchUp(s, false);
			}
		}
		g_current = cur;
		NameWaysOut(cur);
		TidyRoom(cur);
		if (auto* f = Furnishing()) {
			Unghost(*f, a_dt);  // (in the room or its yard)
		}
	}

	// ---- the co-save: 'SHPS' version 7 (2: packed; 3: the other doors; 4: their markers outside; 5: hires; 6: the forge &c.;
	// 7: goods put out by hand, and where some sold; ... 11: pieces' parts; 12: each shop's customers at once;
	// 13: where each good was put, and turned; 14: how far round each the ground is blended; 15: customers' orders;
	// 16: flyers; 17: what's past a Staff Door)
	void Save(SKSE::SerializationInterface* a_i)
	{
		if (!a_i->OpenRecord('SHPS', kShopsVersion)) {
			return;
		}
		W(a_i, g_nextId);
		W(a_i, static_cast<std::uint32_t>(g_shops.size()));
		for (const auto& s : g_shops) {
			W(a_i, s.id);
			W(a_i, static_cast<std::uint8_t>(s.kind));
			WS(a_i, s.name);
			W(a_i, s.building);
			W(a_i, s.door);
			W(a_i, s.outside);
			W(a_i, s.worldspace);
			W(a_i, s.pos.x);
			W(a_i, s.pos.y);
			W(a_i, s.pos.z);
			W(a_i, s.yaw);
			W(a_i, static_cast<std::uint32_t>(s.furniture.size()));
			for (const auto f : s.furniture) {
				W(a_i, f);
			}
			W(a_i, s.state.markup);
			W(a_i, s.state.reputation);
			W(a_i, s.state.wealth);
			W(a_i, static_cast<std::uint8_t>((s.state.open ? 1 : 0) | (s.packed ? 2 : 0) | (s.heldShut ? 4 : 0) | (s.counterRoom ? 8 : 0)));
			W(a_i, s.till);
			W(a_i, s.lastSim);
			W(a_i, s.lastUpkeepDay);
			W(a_i, s.soldToday);
			W(a_i, s.goldToday);
			W(a_i, s.dayOfToday);
			W(a_i, s.soldTotal);
			W(a_i, s.goldTotal);
			W(a_i, s.visitorsTotal);
			W(a_i, static_cast<std::uint32_t>(s.bestSellers.size()));
			for (const auto& [n, c] : s.bestSellers) {
				WS(a_i, n);
				W(a_i, c);
			}
			W(a_i, static_cast<std::uint32_t>(s.log.size()));
			for (const auto& l : s.log) {
				W(a_i, l.hours);
				WS(a_i, l.text);
				W(a_i, l.gold);
			}
			// version 3
			W(a_i, static_cast<std::uint32_t>(s.moreDoors.size()));
			for (const auto d : s.moreDoors) {
				W(a_i, d);
			}
			// version 4
			W(a_i, static_cast<std::uint32_t>(s.moreOutside.size()));
			for (const auto m : s.moreOutside) {
				W(a_i, m);
			}
			// version 5
			W(a_i, static_cast<std::uint32_t>(s.hires.size()));
			for (const auto& h : s.hires) {
				W(a_i, h.actor);
				W(a_i, h.wage);
				W(a_i, h.lastPaidDay);
				W(a_i, h.unpaid);
			}
			// version 6
			W(a_i, static_cast<std::uint32_t>(s.extras.size()));
			for (const auto e : s.extras) {
				W(a_i, e);
			}
			// version 7
			W(a_i, static_cast<std::uint32_t>(s.goods.size()));
			for (const auto& g : s.goods) {
				W(a_i, g.ref);
				W(a_i, g.on);
			}
			// version 13: where each good was put, and turned; what it is; sold while you were away
			for (const auto& g : s.goods) {
				W(a_i, static_cast<std::uint8_t>((g.placed ? 1 : 0) | (g.soldAway ? 2 : 0)));
				for (const float v : { g.pos.x, g.pos.y, g.pos.z, g.rot.x, g.rot.y, g.rot.z }) {
					W(a_i, v);
				}
				W(a_i, g.base);
			}
			W(a_i, static_cast<std::uint32_t>(s.gaps.size()));
			for (const auto& g : s.gaps) {
				W(a_i, g.base);
				W(a_i, g.pos.x);
				W(a_i, g.pos.y);
				W(a_i, g.pos.z);
				W(a_i, g.yaw);
				W(a_i, g.on);
				W(a_i, g.tilt);  // (version 8)
			}
			// version 9: furniture's names
			W(a_i, static_cast<std::uint32_t>(s.names.size()));
			for (const auto& [id, nm] : s.names) {
				W(a_i, id);
				WS(a_i, nm);
			}
			// version 10: the yard
			W(a_i, static_cast<std::uint32_t>(s.yard.size()));
			for (const auto id : s.yard) {
				W(a_i, id);
			}
			// version 11: pieces' parts
			W(a_i, static_cast<std::uint32_t>(s.parts.size()));
			for (const auto& [piece, list] : s.parts) {
				W(a_i, piece);
				W(a_i, static_cast<std::uint32_t>(list.size()));
				for (const auto id : list) {
					W(a_i, id);
				}
			}
			// version 12: how many customers at once
			W(a_i, static_cast<std::uint8_t>(std::clamp(s.maxAtOnce, 0, 12)));
			// version 14: how far round it the ground is blended
			W(a_i, static_cast<std::uint16_t>(std::clamp(s.groundReach, 0.0f, kMaxGroundReach)));
			// version 15: customers' orders
			W(a_i, static_cast<std::uint32_t>(s.orders.size()));
			for (const auto& o : s.orders) {
				W(a_i, o.id);
				W(a_i, o.item);
				W(a_i, o.count);
				W(a_i, o.pay);
				W(a_i, o.due);
				WS(a_i, o.who);
				W(a_i, o.actor);
			}
			// version 16: where flyers went, who has one
			W(a_i, static_cast<std::uint32_t>(s.reach.size()));
			for (const auto& r : s.reach) {
				W(a_i, r.loc);
				W(a_i, r.world);
				W(a_i, r.given);
				W(a_i, r.last);
			}
			W(a_i, static_cast<std::uint32_t>(s.known.size()));
			for (const auto id : s.known) {
				W(a_i, id);
			}
			// version 17: what's past a Staff Door
			W(a_i, static_cast<std::uint32_t>(s.closedOff.size()));
			for (const auto id : s.closedOff) {
				W(a_i, id);
			}
			// version 18: each hand's lean marker (as the hires go)
			W(a_i, static_cast<std::uint32_t>(s.hires.size()));
			for (const auto& h : s.hires) {
				W(a_i, h.lean);
			}
			// version 19: serve them yourself, take orders (each shop its own)
			W(a_i, static_cast<std::uint8_t>((s.serveYourself ? 1 : 0) | (s.takeOrders ? 2 : 0)));
			// version 20: the takings since the hands were paid, each hand's gold owed (as the hires go)
			W(a_i, static_cast<std::int32_t>(s.wageTakings));
			W(a_i, static_cast<std::uint32_t>(s.hires.size()));
			for (const auto& h : s.hires) {
				W(a_i, static_cast<std::int32_t>(h.owed));
			}
			// version 21: the tavern's bard, and where they are
			W(a_i, static_cast<std::int32_t>(s.bard));
			W(a_i, s.bardRef);
			W(a_i, static_cast<std::int32_t>(s.bardPaidDay));  // (version 22)
			W(a_i, static_cast<std::int32_t>(s.bardUnpaid));   // (version 24)
			W(a_i, static_cast<std::int32_t>(s.bardOwed));
			// version 25: the days it was open (what's paid for)
			W(a_i, static_cast<std::int32_t>(s.openFrom));
			W(a_i, static_cast<std::uint32_t>(s.openDays.size()));
			for (const int d : s.openDays) {
				W(a_i, static_cast<std::int32_t>(d));
			}
			// version 26: the tavern's cook, where they are, their pay
			W(a_i, static_cast<std::int32_t>(s.cook));
			W(a_i, s.cookRef);
			W(a_i, static_cast<std::int32_t>(s.cookPaidDay));
			W(a_i, static_cast<std::int32_t>(s.cookUnpaid));
			W(a_i, static_cast<std::int32_t>(s.cookOwed));
			// version 27: the pieces paid for in materials
			W(a_i, static_cast<std::uint32_t>(s.built.size()));
			for (const auto id : s.built) {
				W(a_i, id);
			}
		}
	}

	void LoadRecord(SKSE::SerializationInterface* a_i, std::uint32_t a_version)
	{
		g_shops.clear();
		g_nextId = 1;
		g_current = nullptr;
		{
			if (a_version < 1 || a_version > kShopsVersion) {
				spdlog::warn("Shops: record version {} isn't one this DLL reads; your shops are skipped", a_version);
				return;
			}
			std::uint32_t n = 0;
			if (!R(a_i, g_nextId) || !R(a_i, n) || n > 1000) {
				return;
			}
			for (std::uint32_t k = 0; k < n; ++k) {
				Shop         s;
				std::uint8_t kind = 0, open = 0;
				std::uint32_t nf = 0, nb = 0, nl = 0;
				RE::FormID oldChest = 0;  // (before version 23: a market stall's chest; stalls are no more)
				bool ok = R(a_i, s.id) && R(a_i, kind) && RS(a_i, s.name) && RF(a_i, s.building) && RF(a_i, s.door) && RF(a_i, s.outside) &&
				          (a_version >= 23 || RF(a_i, oldChest)) && RF(a_i, s.worldspace) && R(a_i, s.pos.x) && R(a_i, s.pos.y) && R(a_i, s.pos.z) && R(a_i, s.yaw) && R(a_i, nf) &&
				          nf < 4096;
				for (std::uint32_t j = 0; ok && j < nf; ++j) {
					RE::FormID f = 0;
					ok = RF(a_i, f);
					if (ok && f) {
						s.furniture.push_back(f);
					}
				}
				ok = ok && R(a_i, s.state.markup) && R(a_i, s.state.reputation) && R(a_i, s.state.wealth) && R(a_i, open) && R(a_i, s.till) &&
				     R(a_i, s.lastSim) && R(a_i, s.lastUpkeepDay) && R(a_i, s.soldToday) && R(a_i, s.goldToday) && R(a_i, s.dayOfToday) &&
				     R(a_i, s.soldTotal) && R(a_i, s.goldTotal) && R(a_i, s.visitorsTotal) && R(a_i, nb) && nb < 100000;
				for (std::uint32_t j = 0; ok && j < nb; ++j) {
					std::string name;
					int         c = 0;
					ok = RS(a_i, name) && R(a_i, c);
					if (ok) {
						s.bestSellers[name] = c;
					}
				}
				ok = ok && R(a_i, nl) && nl <= 1000;
				for (std::uint32_t j = 0; ok && j < nl; ++j) {
					LogLine l;
					ok = R(a_i, l.hours) && RS(a_i, l.text) && R(a_i, l.gold);
					if (ok) {
						s.log.push_back(std::move(l));
					}
				}
				std::uint32_t nd = 0;
				if (ok && a_version >= 3 && (ok = R(a_i, nd) && nd < 16)) {
					for (std::uint32_t j = 0; ok && j < nd; ++j) {
						RE::FormID d = 0;
						ok = RF(a_i, d);
						if (ok && d) {
							s.moreDoors.push_back(d);
						}
					}
				}
				std::uint32_t nm = 0;
				if (ok && a_version >= 4 && (ok = R(a_i, nm) && nm < 16)) {
					for (std::uint32_t j = 0; ok && j < nm; ++j) {
						RE::FormID m = 0;
						ok = RF(a_i, m);
						if (ok) {
							s.moreOutside.push_back(m);  // (0 kept: the order matches the doors)
						}
					}
				}
				std::uint32_t nh = 0;
				if (ok && a_version >= 5 && (ok = R(a_i, nh) && nh <= 2)) {
					for (std::uint32_t j = 0; ok && j < nh; ++j) {
						Shop::Hire h;
						ok = RF(a_i, h.actor) && R(a_i, h.wage) && R(a_i, h.lastPaidDay) && R(a_i, h.unpaid);
						if (ok && h.actor) {
							s.hires.push_back(h);
						}
					}
				}
				std::uint32_t ne = 0;
				if (ok && a_version >= 6 && (ok = R(a_i, ne) && ne < 32)) {
					for (std::uint32_t j = 0; ok && j < ne; ++j) {
						RE::FormID e = 0;
						ok = RF(a_i, e);
						if (ok) {
							s.extras.push_back(e);  // (0 kept: the order matches the furniture)
						}
					}
				}
				std::uint32_t ng = 0, np = 0;
				std::vector<int> goodAt;  // (each saved good: its place in s.goods, or -1 if it's gone)
				if (ok && a_version >= 7 && (ok = R(a_i, ng) && ng < 100000)) {
					for (std::uint32_t j = 0; ok && j < ng; ++j) {
						Shop::Good g;
						RE::FormID on = 0;
						ok = RF(a_i, g.ref) && R(a_i, on);
						goodAt.push_back(-1);
						if (ok) {
							RE::FormID now = 0;
							g.on = on && a_i->ResolveFormID(on, now) ? now : 0;
							if (g.ref) {
								goodAt.back() = static_cast<int>(s.goods.size());
								s.goods.push_back(g);
							}
						}
					}
				}
				if (ok && a_version >= 13) {
					for (std::uint32_t j = 0; ok && j < ng; ++j) {
						std::uint8_t placed = 0;
						float        v[6]{};
						RE::FormID   base = 0;
						ok = R(a_i, placed);
						for (int q = 0; ok && q < 6; ++q) {
							ok = R(a_i, v[q]);
						}
						ok = ok && RF(a_i, base);
						if (ok && j < goodAt.size() && goodAt[j] >= 0) {
							auto& g = s.goods[static_cast<std::size_t>(goodAt[j])];
							g.placed = (placed & 1) != 0;
							g.soldAway = (placed & 2) != 0;
							g.pos = RE::NiPoint3(v[0], v[1], v[2]);
							g.rot = RE::NiPoint3(v[3], v[4], v[5]);
							g.base = base;
						}
					}
				}
				if (ok && a_version >= 7 && (ok = R(a_i, np) && np < 100000)) {
					for (std::uint32_t j = 0; ok && j < np; ++j) {
						Shop::Gap g;
						RE::FormID base = 0, on = 0;
						ok = R(a_i, base) && R(a_i, g.pos.x) && R(a_i, g.pos.y) && R(a_i, g.pos.z) && R(a_i, g.yaw) && R(a_i, on) &&
						     (a_version < 8 || R(a_i, g.tilt));
						if (ok) {
							RE::FormID now = 0;
							g.base = base && a_i->ResolveFormID(base, now) ? now : 0;
							now = 0;
							g.on = on && a_i->ResolveFormID(on, now) ? now : 0;
							if (g.base) {
								s.gaps.push_back(g);
							}
						}
					}
				}
				if (std::uint32_t nn = 0; ok && a_version >= 9 && (ok = R(a_i, nn) && nn < 10000)) {
					for (std::uint32_t j = 0; ok && j < nn; ++j) {
						RE::FormID  id = 0, now = 0;
						std::string nm;
						ok = R(a_i, id) && RS(a_i, nm);
						if (ok && id && a_i->ResolveFormID(id, now) && !nm.empty()) {
							s.names[now] = nm;
						}
					}
				}
				if (std::uint32_t ny = 0; ok && a_version >= 10 && (ok = R(a_i, ny) && ny < 10000)) {
					for (std::uint32_t j = 0; ok && j < ny; ++j) {
						RE::FormID id = 0, now = 0;
						ok = R(a_i, id);
						if (ok && id && a_i->ResolveFormID(id, now)) {
							s.yard.push_back(now);
						}
					}
				}
				if (std::uint32_t np = 0; ok && a_version >= 11 && (ok = R(a_i, np) && np < 10000)) {
					for (std::uint32_t j = 0; ok && j < np; ++j) {
						RE::FormID    piece = 0, nowPiece = 0;
						std::uint32_t nl = 0;
						ok = R(a_i, piece) && R(a_i, nl) && nl < 64;
						std::vector<RE::FormID> list;
						for (std::uint32_t q = 0; ok && q < nl; ++q) {
							RE::FormID id = 0, now = 0;
							ok = R(a_i, id);
							if (ok && id && a_i->ResolveFormID(id, now)) {
								list.push_back(now);
							}
						}
						if (ok && piece && a_i->ResolveFormID(piece, nowPiece) && !list.empty()) {
							s.parts[nowPiece] = std::move(list);
						}
					}
				}
				s.maxAtOnce = Config::Get().maxCustomers;  // (saved before version 12: the one setting all shops had)
				if (std::uint8_t mx = 0; ok && a_version >= 12 && (ok = R(a_i, mx))) {
					s.maxAtOnce = (std::min)(static_cast<int>(mx), MaxAtOnceCap(s.kind));
				}
				s.groundReach = kMaxGroundReach;  // (saved before version 14: the ground went further, and alike for all)
				if (std::uint16_t gr = 0; ok && a_version >= 14 && (ok = R(a_i, gr))) {
					s.groundReach = (std::min)(static_cast<float>(gr), kMaxGroundReach);
				}
				if (std::uint32_t no = 0; ok && a_version >= 15 && (ok = R(a_i, no) && no <= 64)) {
					for (std::uint32_t j = 0; ok && j < no; ++j) {
						Shop::Order o;
						RE::FormID  item = 0, actor = 0;
						ok = R(a_i, o.id) && R(a_i, item) && R(a_i, o.count) && R(a_i, o.pay) && R(a_i, o.due) && RS(a_i, o.who) && R(a_i, actor);
						if (ok && item && a_i->ResolveFormID(item, o.item)) {
							if (!actor || !a_i->ResolveFormID(actor, o.actor)) {
								o.actor = 0;
							}
							s.orders.push_back(std::move(o));
						}
					}
				}
				if (std::uint32_t nr = 0; ok && a_version >= 16 && (ok = R(a_i, nr) && nr <= 4096)) {
					for (std::uint32_t j = 0; ok && j < nr; ++j) {
						Shop::Reach r;
						RE::FormID  loc = 0, world = 0;
						ok = R(a_i, loc) && R(a_i, world) && R(a_i, r.given) && R(a_i, r.last);
						if (ok && loc && a_i->ResolveFormID(loc, r.loc)) {
							if (!world || !a_i->ResolveFormID(world, r.world)) {
								r.world = 0;
							}
							s.reach.push_back(r);
						}
					}
					std::uint32_t nk = 0;
					if (ok && (ok = R(a_i, nk) && nk <= 100000)) {
						for (std::uint32_t j = 0; ok && j < nk; ++j) {
							RE::FormID id = 0, now = 0;
							if ((ok = R(a_i, id)) && id && a_i->ResolveFormID(id, now)) {
								s.known.push_back(now);
							}
						}
					}
				}
				if (std::uint32_t nc = 0; ok && a_version >= 17 && (ok = R(a_i, nc) && nc <= 100000)) {
					for (std::uint32_t j = 0; ok && j < nc; ++j) {
						RE::FormID id = 0, now = 0;
						if ((ok = R(a_i, id)) && id && a_i->ResolveFormID(id, now)) {
							s.closedOff.push_back(now);
						}
					}
				}
				if (std::uint32_t nl = 0; ok && a_version >= 18 && (ok = R(a_i, nl) && nl <= 8)) {
					for (std::uint32_t j = 0; ok && j < nl; ++j) {
						RE::FormID id = 0, now = 0;
						if ((ok = R(a_i, id)) && j < s.hires.size() && id && a_i->ResolveFormID(id, now)) {
							s.hires[j].lean = now;
						}
					}
				}
				s.serveYourself = Config::Get().serveYourself;  // (saved before version 19: the ini's, for every shop)
				s.takeOrders = Config::Get().orders;
				if (std::uint8_t fl = 0; ok && a_version >= 19 && (ok = R(a_i, fl))) {
					s.serveYourself = (fl & 1) != 0;
					s.takeOrders = (fl & 2) != 0;
				}
				for (auto& h : s.hires) {
					h.owed = a_version < 20 ? h.unpaid * h.wage : 0;  // (before version 20: so many days at their old wage)
					if (a_version < 22) {
						h.wage = Staff::kWageDefault;  // (before version 22 a tenth of the takings: now a wage of their own, set in the ledger)
					}
				}
				if (std::int32_t wt = 0; ok && a_version >= 20 && (ok = R(a_i, wt))) {
					s.wageTakings = wt;
					std::uint32_t nh = 0;
					ok = R(a_i, nh);
					for (std::uint32_t i = 0; ok && i < nh; ++i) {
						std::int32_t o = 0;
						if ((ok = R(a_i, o)) && i < s.hires.size()) {
							s.hires[i].owed = o;
						}
					}
				}
				if (std::int32_t b = -1; ok && a_version >= 21 && (ok = R(a_i, b))) {
					s.bard = b >= 0 && b < static_cast<int>(std::size(EspIds::kBards)) ? b : -1;
					RE::FormID id = 0, now = 0;
					if ((ok = R(a_i, id)) && id && a_i->ResolveFormID(id, now)) {
						s.bardRef = now;
					}
				}
				if (std::int32_t d = -1; ok && a_version >= 22 && (ok = R(a_i, d))) {
					s.bardPaidDay = d;
					if (a_version == 22) {  // (a market stall's chest, where you'd moved it: no more)
						std::uint8_t moved = 0;
						float        at[4]{};
						ok = R(a_i, moved);
						for (auto& f : at) {
							ok = ok && R(a_i, f);
						}
					}
				}
				if (std::int32_t u = 0, o = 0; ok && a_version >= 24 && (ok = R(a_i, u) && R(a_i, o))) {
					s.bardUnpaid = (std::max)(0, static_cast<int>(u));
					s.bardOwed = (std::max)(0, static_cast<int>(o));
				}
				if (std::int32_t from = -1; ok && a_version >= 25 && (ok = R(a_i, from))) {
					s.openFrom = from;
					std::uint32_t n = 0;
					ok = R(a_i, n) && n <= 4096;
					for (std::uint32_t j = 0; ok && j < n; ++j) {
						std::int32_t d = 0;
						if ((ok = R(a_i, d))) {
							s.openDays.push_back(d);
						}
					}
				} else if (ok && a_version < 25 && (open & 1)) {
					// (saved before: open, it was open the days not paid for yet, as they were charged then)
					int since = s.lastUpkeepDay;
					for (const auto& h : s.hires) {
						since = h.lastPaidDay >= 0 ? (since < 0 ? h.lastPaidDay : (std::min)(since, h.lastPaidDay)) : since;
					}
					if (s.bardPaidDay >= 0) {
						since = since < 0 ? s.bardPaidDay : (std::min)(since, s.bardPaidDay);
					}
					s.openFrom = since;
				}
				if (std::int32_t c = -1; ok && a_version >= 26 && (ok = R(a_i, c))) {
					s.cook = c >= 0 && c < static_cast<int>(std::size(EspIds::kCooks)) ? c : -1;
					RE::FormID    id = 0, now = 0;
					std::int32_t  d = -1, u = 0, o = 0;
					if ((ok = R(a_i, id)) && id && a_i->ResolveFormID(id, now)) {
						s.cookRef = now;
					}
					if (ok && (ok = R(a_i, d) && R(a_i, u) && R(a_i, o))) {
						s.cookPaidDay = d;
						s.cookUnpaid = (std::max)(0, static_cast<int>(u));
						s.cookOwed = (std::max)(0, static_cast<int>(o));
					}
				}
				if (std::uint32_t n = 0; ok && a_version >= 27 && (ok = R(a_i, n))) {
					for (std::uint32_t k = 0; ok && k < n && k < 100000; ++k) {
						RE::FormID id = 0, now = 0;
						if ((ok = R(a_i, id)) && id && a_i->ResolveFormID(id, now)) {
							s.built.push_back(now);
						}
					}
				}
				s.state.staff = static_cast<int>(s.hires.size());
				if (!ok) {
					spdlog::error("Shops: the co-save's shop {} is cut short; what was read is kept", k);
					break;
				}
				if (kind >= sim::kShopKinds) {
					spdlog::info("Shops: the co-save's {} was a market stall: stalls are no more, left out", s.name);
					continue;
				}
				s.kind = static_cast<sim::ShopKind>(kind);
				s.state.kind = s.kind;
				s.state.open = (open & 1) != 0;
				s.packed = (open & 2) != 0;
				s.heldShut = (open & 4) != 0;
				s.counterRoom = (open & 8) != 0;
				g_shops.push_back(std::move(s));
			}
		}
		spdlog::info("Loaded {} shop(s)", g_shops.size());
		Terrain::SetPads();  // the ground loading from here on meets them
	}

	void Revert(SKSE::SerializationInterface*)
	{
		g_shops.clear();
		g_nextId = 1;
		g_current = nullptr;
	}
}
