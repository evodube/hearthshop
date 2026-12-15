// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Staff.h"
#include "Bard.h"
#include "Cook.h"

#include "Chatter.h"
#include "Config.h"
#include "Customers.h"
#include "Display.h"
#include "Goods.h"
#include "EspIds.h"
#include "Shops.h"
#include "Perf.h"
#include "World.h"
#include "Workshop.h"

namespace Staff
{
	namespace
	{
		// ---- calling the actor's Papyrus functions
		template <class... Args>
		bool Call(RE::Actor* a_actor, const char* a_fn, Args... a_args)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy || !a_actor) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, a_actor);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			auto*                                                    args = RE::MakeFunctionArguments(std::move(a_args)...);
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm->DispatchMethodCall2(handle, "Actor", a_fn, args, none);
		}


		// ---- the shop's furniture by what it's for
		const EspIds::CatalogEntry* EntryOf(const RE::TESObjectREFR* a_ref)
		{
			const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return nullptr;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					return &e;
				}
			}
			return nullptr;
		}

		RE::TESObjectREFR* FirstOf(const Shops::Shop& a_s, EspIds::Cat a_cat)
		{
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				if (const auto* e = EntryOf(r); r && e && e->cat == a_cat) {
					return r;
				}
			}
			return nullptr;
		}

		bool IsHiredCounter(const RE::TESObjectREFR* a_ref)
		{
			const auto* e = EntryOf(a_ref);
			return e && e->cat == EspIds::Cat::Counter && std::string_view(e->name) == "Hired Counter";
		}

		RE::TESObjectREFR* HiredCounter(const Shops::Shop& a_s)
		{
			for (const auto id : a_s.furniture) {
				if (auto* r = World::ByID(id); r && !r->IsDisabled() && IsHiredCounter(r)) {
					return r;
				}
			}
			return nullptr;
		}


		// storage with something the shop sells in it
		RE::TESObjectREFR* StorageWithGoods(const Shops::Shop& a_s)
		{
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				const auto* e = EntryOf(r);
				if (!r || !e || e->cat != EspIds::Cat::Storage) {
					continue;
				}
				for (auto& [item, data] : r->GetInventory()) {
					if (item && data.first > 0 && item != World::Gold() && sim::Sells(a_s.kind, Shops::CatOf(item)) &&
						!(data.second && data.second->IsQuestObject())) {
						return r;
					}
				}
			}
			return nullptr;
		}

		// the display that's emptiest (where goods are wanted most)
		RE::TESObjectREFR* EmptiestShelf(const Shops::Shop& a_s)
		{
			RE::TESObjectREFR* best = nullptr;
			int                least = INT_MAX;
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				if (!r || !Shops::ForSale(r)) {
					continue;
				}
				int n = 0;
				for (auto& [item, data] : r->GetInventory()) {
					n += item ? (std::max)(0, data.first) : 0;
				}
				if (n < least) {
					least = n;
					best = r;
				}
			}
			return best;
		}

		// a load of goods from storage to a shelf: up to a dozen things, the shop's trade only
		int Carry(const Shops::Shop& a_s, RE::TESObjectREFR* a_from, RE::TESObjectREFR* a_to, int a_most)
		{
			if (!a_from || !a_to) {
				return 0;
			}
			int moved = 0;
			std::vector<std::pair<RE::TESBoundObject*, int>> take;
			for (auto& [item, data] : a_from->GetInventory()) {
				if (moved >= a_most) {
					break;
				}
				if (!item || data.first <= 0 || item == World::Gold() || !sim::Sells(a_s.kind, Shops::CatOf(item)) ||
					(data.second && data.second->IsQuestObject())) {
					continue;
				}
				const int n = (std::min)(data.first, a_most - moved);
				take.push_back({ item, n });
				moved += n;
			}
			for (const auto& [item, n] : take) {
				a_from->RemoveItem(item, n, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, a_to);
			}
			return moved;
		}


		// ---- at work (while you're in the shop): Hearthshop's own quest's aliases
		// A hand at work is put in one of HSHiredHandsQuest's aliases (ForceRefTo). An alias's packages come before
		// the actor's own: a hired wench's sandbox round her editor location won over every package handed her by
		// the DLL (the game dropped those on its next look at her AI), and over holding her, moving where the game
		// keeps her, and turning her AI off, all tried and now gone. Her rank in HSHiredHandFaction picks the alias's
		// package: 0, leaning on the counter (sat on her linked ref, a CounterLeanMarker behind the Hired Counter: she
		// walks there and leans herself); 1, stood where she is (a customer on the way to pay, and serving). Let go:
		// out of the faction and the alias, unlinked, her own life again. Her AI is never touched
		constexpr RE::FormID kCounterLean = 0x0006CF36;  // Skyrim.esm: CounterLeanMarker (furniture: leaning on a counter)
		constexpr int        kLean = 0;
		constexpr int        kServe = 1;
		constexpr int        kOff = 2;  // (off work: about the shop, sitting, eating)
		constexpr int        kSleep = 3;  // (night: to bed in the shop)

		// night, for a hand off work: to bed (from ten in the evening to six in the morning)
		bool Night()
		{
			const float h = World::HourOfDay();
			return h >= 22.0f || h < 6.0f;
		}
		int OffRank() { return Night() ? kSleep : kOff; }
		constexpr RE::FormID kCounterExit = 0x0006C9CA;  // Skyrim.esm: IdleCounterExit (up off a counter lean: IdleChairExitStart)

		RE::TESQuest* HandQuest()
		{
			return EspIds::kHandQuest ? RE::TESForm::LookupByID<RE::TESQuest>(World::Ours(EspIds::kHandQuest)) : nullptr;
		}
		RE::TESFaction* HandFaction()
		{
			return EspIds::kHandFaction ? RE::TESForm::LookupByID<RE::TESFaction>(World::Ours(EspIds::kHandFaction)) : nullptr;
		}
		RE::TESPackage* OurPackage(std::uint32_t a_local)
		{
			return a_local ? RE::TESForm::LookupByID<RE::TESPackage>(World::Ours(a_local)) : nullptr;
		}

		// one of the quest's aliases (null: no quest, or no such alias)
		RE::BGSRefAlias* Slot(std::uint32_t a_id)
		{
			auto* q = HandQuest();
			if (!q) {
				return nullptr;
			}
			for (auto* al : q->aliases) {
				if (al && al->aliasID == a_id && al->GetVMTypeID() == RE::BGSRefAlias::VMTYPEID) {
					return static_cast<RE::BGSRefAlias*>(al);
				}
			}
			return nullptr;
		}

		// the alias she's in (-1: none)
		int SlotOf(RE::Actor* a_a)
		{
			for (std::uint32_t i = 0; a_a && i < EspIds::kHandSlots; ++i) {
				if (auto* al = Slot(i); al && al->GetReference() == a_a) {
					return static_cast<int>(i);
				}
			}
			return -1;
		}

		// what older builds left on her (0.15.5 to 0.15.7: kept from walking, where the game keeps her moved, her AI
		// off while leaning), undone: a save made while she was at work kept it
		void UndoOldHolds(RE::Actor* a_a)
		{
			Call(a_a, "SetDontMove", false);
			Call(a_a, "EnableAI", true);
		}

		// A lean marker done with: off at once, deleted a while later. Deleted straight away it was still in her
		// package's hands that frame (the lean package seats her on it, the off-work one goes about round it), and
		// the game read it after it was gone: a crash in her AI's procedures (Wait, the sandbox's location)
		struct Retired
		{
			RE::FormID id = 0;
			float      in = 0.0f;
		};
		std::vector<Retired> g_retired;
		void Retire(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return;
			}
			a_ref->Disable();
			g_retired.push_back({ a_ref->GetFormID(), 10.0f });
		}
		void RetireTick(float a_dt)
		{
			for (auto it = g_retired.begin(); it != g_retired.end();) {
				if ((it->in -= a_dt) > 0.0f) {
					++it;
					continue;
				}
				World::Remove(World::ByID(it->id));
				it = g_retired.erase(it);
			}
		}

		// off work: out of the faction, unlinked from a lean marker (and it gone), out of the alias
		void OffWork(RE::Actor* a_a, const char* a_why)
		{
			if (!a_a) {
				return;
			}
			if (auto* f = HandFaction(); f && a_a->IsInFaction(f)) {
				a_a->RemoveFromFaction(f);
			}
			if (auto* linked = a_a->extraList.GetLinkedRef(nullptr)) {
				auto* base = linked->GetBaseObject();
				if (base && base->GetFormID() == kCounterLean) {
					// (sat on it, up off it first: taken away under her, she was left leaning on nothing, and her packages
					// never ran again, hers neither the alias's: she walked at the wall)
					if (a_a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) {
						a_a->StopInteractingQuick(true);
					}
					a_a->extraList.SetLinkedRef(nullptr, nullptr);
					Retire(linked);
				}
			}
			// (left in the alias: its packages run only for someone in the faction at rank 0 or 1, so out of it, it's
			// nothing to her. Clearing it never went through (the VM call), and stopping the quest to empty it, over
			// and over, was followed by a crash that switched Hearthshop's frame off: no hand, no building. The next
			// hand put to work takes the alias over)
			spdlog::info("Staff: {} off work ({}): out of the hands' faction, her own packages again", a_a->GetDisplayFullName(), a_why);
			a_a->EvaluatePackage(true, false);
		}

		struct Work
		{
			RE::FormID actor = 0;
			int        shop = 0;
			int        index = 0;   // 0: the counter
			RE::FormID home = 0;    // where they were (a marker), if brought in to work: back there after
			RE::FormID behind = 0;  // a marker behind the counter, facing the shop: her spot
			RE::FormID lean = 0;    // the CounterLeanMarker she leans on (her linked ref)
			RE::NiPoint3 leanAt{ 1e9f, 1e9f, 1e9f };  // (where it was last put)
			float      leanYaw = 0.0f;
			int        slot = -1;   // the alias she's in
			int        rank = -1;   // her rank in the faction, as last set (kLean, kServe)
			bool       atPost = false;  // at the counter (leaning on it, or stood by her spot): ready to serve
			float      serving = 0.0f;  // (serving a customer: stood, till this runs out)
			float      age = 0.0f;
			float      enlistTry = 0.0f;
			float      standTry = 0.0f;  // (serving and still leaning: till she's asked to stand up again)
			float      seatTry = 0.0f;   // (in the wrong seat at work: till she's taken out of it again)
			float      notOurs = 0.0f;   // (how long her own package has run her at work, not the alias's)
			int        reclaims = 0;     // (times she's been put back under the alias's packages since they last ran her)
			int        stands = 0;
			float      visCheck = 0.0f;
			float      traceIn = 0.0f;  // (till her doings are next written to the log)
			std::string lastTrace;
		};
		std::vector<Work> g_work;
		float             g_clock = 0.0f;
		float             g_tidyIn = 0.0f;

		RE::Actor* ActorOf(RE::FormID a_id) { return RE::TESForm::LookupByID<RE::Actor>(a_id); }

		// still this shop's hire, and the shop not packed away: she lives there
		bool StillHired(const Work& a_w)
		{
			auto* s = Shops::ById(a_w.shop);
			return s && !s->packed && std::any_of(s->hires.begin(), s->hires.end(), [&](const auto& h) { return h.actor == a_w.actor; });
		}

		void Release(Work& a_w, const char* a_why = "")
		{
			spdlog::info("Staff: {} let go from work{}{}", NameOf(a_w.actor), *a_why ? ": " : "", a_why);
			auto* a = ActorOf(a_w.actor);
			if (a) {
				OffWork(a, a_why && *a_why ? a_why : "let go");
				if (auto* home = World::ByID(a_w.home)) {
					a->MoveTo(home);
					Customers::RecheckLater(a_w.actor);  // (no 3D after the move: off and on again)
				}
			}
			World::Remove(World::ByID(a_w.home));
			a_w.home = 0;
			World::Remove(World::ByID(a_w.behind));
			a_w.behind = 0;
			Retire(World::ByID(a_w.lean));
			a_w.lean = 0;
		}

		// Something (not someone: the hand standing there, a customer) between two points
		std::string g_lastBlocker;  // (what was last in the way behind the Hired Counter: logged when it changes)
		bool HitsSomething(RE::NiPoint3 a_from, const RE::NiPoint3& a_to, const RE::TESObjectREFR* a_ignore)
		{
			const auto  dir = a_to - a_from;
			const float len = dir.Length();
			if (len < 0.01f) {
				return false;
			}
			const auto unit = dir / len;
			for (int k = 0; k < 6; ++k) {
				World::Hit hit;
				if (!World::Ray(a_from, a_to, hit, a_ignore) || hit.fraction >= 1.0f) {
					return false;
				}
				// (people, and things lying about - goods on the counter's top, a coin, a cup: none of them a wall)
				auto*      hb = hit.ref ? hit.ref->GetBaseObject() : nullptr;
				const bool loose = hb && !hb->Is(RE::FormType::Static) && !hb->Is(RE::FormType::MovableStatic) && !hb->Is(RE::FormType::Furniture) &&
				                   !hb->Is(RE::FormType::Container) && !hb->Is(RE::FormType::Door) && !hb->Is(RE::FormType::Activator);
				if (hit.ref && (hit.ref->Is(RE::FormType::ActorCharacter) || loose)) {
					a_from = hit.point + unit * 4.0f;  // (past them)
					if ((a_to - a_from).Dot(unit) <= 0.0f) {
						return false;
					}
					continue;
				}
				if (std::string what = hit.ref ? fmt::format("{:08X} (base {:08X})", hit.ref->GetFormID(), hb ? hb->GetFormID() : 0) : std::string("the room itself");
					what != g_lastBlocker) {
					g_lastBlocker = what;
					spdlog::info("Staff: behind the Hired Counter, in the way: {} at {:.0f},{:.0f},{:.0f}", what, hit.point.x, hit.point.y, hit.point.z);
				}
				return true;
			}
			return false;
		}

		// The spot behind a counter: off its long side inside the counter's other pieces (an L's, a U's: the side they
		// close in), else away from the door you come in by (the customers' side is the door's); a little past its back
		// edge, facing out. If a wall is that side, the other.
		bool BehindCounter(RE::TESObjectREFR* a_counter, RE::TESObjectREFR* a_entry, RE::NiPoint3& a_pos, float& a_yaw, const Shops::Shop* a_s)
		{
			auto* base = a_counter ? a_counter->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			const auto&  bd = base->boundData;
			const float  yaw = a_counter->GetAngleZ();
			const float  c = std::cos(yaw), s = std::sin(yaw);
			const float  ex = static_cast<float>(bd.boundMax.x - bd.boundMin.x), ey = static_cast<float>(bd.boundMax.y - bd.boundMin.y);
			const float  mx = 0.5f * (bd.boundMax.x + bd.boundMin.x), my = 0.5f * (bd.boundMax.y + bd.boundMin.y);
			const float  scale = a_counter->GetScale();
			const auto   p = a_counter->GetPosition();
			// (the game's heading: local x is (cos, -sin), local y is (sin, cos))
			const RE::NiPoint3 mid(p.x + scale * (mx * c + my * s), p.y + scale * (-mx * s + my * c), p.z);
			const bool   thinY = ey <= ex;
			const float  half = 0.5f * scale * (thinY ? ey : ex);
			RE::NiPoint3 dir = thinY ? RE::NiPoint3(s, c, 0.0f) : RE::NiPoint3(c, -s, 0.0f);
			const auto   door = a_entry ? a_entry->GetPosition() : mid;
			// The shop's other counter pieces close by, past one long side or the other: an L's other arm, a U's. That
			// side is behind it, the hand's; the customers' the open one. (By the door alone, the hand stood outside an
			// L, and customers were sent round into its corner)
			int closedIn = 0;
			if (a_s) {
				const float halfLong = 0.5f * scale * (thinY ? ex : ey);
				for (const auto id : a_s->furniture) {
					auto*       r = World::ByID(id);
					const auto* e = r && r != a_counter ? EntryOf(r) : nullptr;
					if (!e || e->cat != EspIds::Cat::Counter || r->IsDisabled()) {
						continue;
					}
					const auto  q = r->GetPosition();
					const float across = (q.x - mid.x) * dir.x + (q.y - mid.y) * dir.y;
					const float along = (q.x - mid.x) * dir.y - (q.y - mid.y) * dir.x;
					if (std::fabs(along) < halfLong + 120.0f && std::fabs(across) > half + 5.0f && std::fabs(across) < 220.0f &&
						std::fabs(q.z - mid.z) < 80.0f) {
						closedIn += across > 0.0f ? 1 : -1;
					}
				}
			}
			if (closedIn != 0) {
				if (closedIn < 0) {
					dir = RE::NiPoint3(-dir.x, -dir.y, 0.0f);  // (towards the other pieces: inside them)
				}
			} else if ((door.x - mid.x) * dir.x + (door.y - mid.y) * dir.y > 0.0f) {
				dir = RE::NiPoint3(-dir.x, -dir.y, 0.0f);  // (away from the door)
			}
			const float out = half + 45.0f;
			for (int side = 0; side < 2; ++side) {
				const RE::NiPoint3 d = side == 0 ? dir : RE::NiPoint3(-dir.x, -dir.y, 0.0f);
				const RE::NiPoint3 at(mid.x + d.x * out, mid.y + d.y * out, mid.z);
				// room for someone: nothing from the counter's back edge to a little past the spot, at the knee and the
				// chest, and a floor under it
				bool blocked = false;
				for (const float h : { 25.0f, 60.0f, 110.0f }) {
					const RE::NiPoint3 from(mid.x + d.x * (half + 2.0f), mid.y + d.y * (half + 2.0f), mid.z + h);
					const RE::NiPoint3 to(at.x + d.x * 25.0f, at.y + d.y * 25.0f, at.z + h);
					if (HitsSomething(from, to, a_counter)) {
						blocked = true;
						break;
					}
				}
				if (!blocked && !HitsSomething(RE::NiPoint3(at.x, at.y, at.z + 40.0f), RE::NiPoint3(at.x, at.y, at.z - 40.0f), a_counter)) {
					blocked = true;  // (no floor)
				}
				if (blocked) {
					continue;  // a wall (or something) that side: the other
				}
				a_pos = at;
				a_yaw = World::Yaw(at, RE::NiPoint3(at.x - d.x, at.y - d.y, at.z));
				return true;
			}
			return false;
		}

		RE::TESObjectREFR* PostOf(const Shops::Shop& a_s, int a_index)
		{
			if (a_index == 0) {
				if (auto* c = HiredCounter(a_s)) {
					return c;
				}
				if (auto* c = FirstOf(a_s, EspIds::Cat::Counter)) {
					return c;  // (hired before there were Hired Counters)
				}
			}
			if (auto* shelf = EmptiestShelf(a_s)) {
				return shelf;
			}
			const auto* f = Shops::Forms(a_s.kind);
			return f ? World::ByID(World::Ours(f->entry)) : nullptr;
		}

		// Where this one stands: behind the counter (a marker there, moved along if the counter was), else PostOf's
		RE::TESObjectREFR* PostFor(Work& a_w, const Shops::Shop& a_s)
		{
			auto* post = PostOf(a_s, a_w.index);
			if (!post || a_w.index != 0 || !EntryOf(post) || EntryOf(post)->cat != EspIds::Cat::Counter) {
				return post;
			}
			const auto*  f = Shops::Forms(a_s.kind);
			RE::NiPoint3 at;
			float        yaw = 0.0f;
			if (!BehindCounter(post, f ? World::ByID(World::Ours(f->entry)) : nullptr, at, yaw, &a_s)) {
				return post;
			}
			auto* mark = World::ByID(a_w.behind);
			if (!mark) {
				mark = World::Place(post, World::XMarker(), false);
				a_w.behind = mark ? mark->GetFormID() : 0;
			}
			if (!mark) {
				return post;
			}
			World::MoveRef(mark, at, yaw);
			return mark;
		}


		// Put somewhere at once. In the same room, slid there (SetPosition): MoveTo in the same cell could leave them
		// with no 3D, invisible. Into the room from outside, MoveTo; and either way looked at again in a moment, and
		// if they've no 3D, off and on again
		void PutAt(RE::Actor* a_a, RE::TESObjectREFR* a_to)
		{
			if (!a_a || !a_to) {
				return;
			}
			if (a_a->GetParentCell() == a_to->GetParentCell() && a_a->Get3D()) {
				a_a->SetPosition(a_to->GetPosition(), true);
			} else {
				a_a->MoveTo(a_to);
			}
			Customers::RecheckLater(a_a->GetFormID());
		}


		// The lean marker on her spot: where the game's own are, 23 units on from the spot behind the counter,
		// turned as it is. Moved only when her spot has (the counter moved): moving it under her threw her off it
		RE::TESObjectREFR* LeanFor(Work& a_w, RE::TESObjectREFR* a_spot)
		{
			auto* base = RE::TESForm::LookupByID<RE::TESBoundObject>(kCounterLean);
			if (!a_spot || !base) {
				return nullptr;
			}
			auto* lean = World::ByID(a_w.lean);
			if (!lean) {
				// (persistent: she's linked to it while you're away too, the middle of where she goes about the shop.
				// A temporary one is gone from the AI once the shop's unloaded, and with it her stay-in package: her
				// own took her, out the door and home)
				lean = World::Place(a_spot, base, true);
				a_w.lean = lean ? lean->GetFormID() : 0;
				if (auto* sh = Shops::ById(a_w.shop)) {
					for (auto& h : sh->hires) {
						if (h.actor == a_w.actor) {
							h.lean = a_w.lean;  // (kept in the co-save: her link to it isn't)
						}
					}
				}
				a_w.leanAt = { 1e9f, 1e9f, 1e9f };
			}
			if (!lean) {
				return nullptr;
			}
			const float  yaw = a_spot->GetAngleZ();
			RE::NiPoint3 at = a_spot->GetPosition();
			at.x += std::sin(yaw) * 23.0f;
			at.y += std::cos(yaw) * 23.0f;
			const float dYaw = std::remainder(yaw - a_w.leanYaw, 6.2831853f);
			if (a_w.leanAt.GetDistance(at) > 4.0f || std::fabs(dYaw) > 0.05f) {
				World::MoveRef(lean, at, yaw);
				a_w.leanAt = at;
				a_w.leanYaw = yaw;
			}
			return lean;
		}

		// her rank (the package the alias gives her), set and her AI asked to look again, only on a change
		void SetRank(Work& a_w, RE::Actor* a_a, int a_rank)
		{
			auto* f = HandFaction();
			if (!f || !a_a || a_w.rank == a_rank) {
				return;
			}
			a_w.rank = a_rank;
			a_a->AddToFaction(f, static_cast<std::int8_t>(a_rank));
			a_a->EvaluatePackage(true, false);
			spdlog::info("Staff: {} {} (rank {} in the hands' faction: it's {})", NameOf(a_w.actor),
				a_rank == kServe ? "stood to serve" : a_rank == kOff ? "off work, about the shop" : a_rank == kSleep ? "off to bed (night)" :
				"back to leaning on the counter",
				a_rank,
				a_a->GetFactionRank(f, false));
		}

		// Into an alias (the one she's in, else a free one), linked to her lean marker, and leaning. The quest started
		// if it isn't running (a game from before it was in the plugin). True: she's in
		bool Enlist(Work& a_w, RE::Actor* a_a, RE::TESObjectREFR* a_spot)
		{
			auto* q = HandQuest();
			if (!q || !HandFaction() || !a_a) {
				return false;
			}
			if (!q->IsRunning()) {
				if (!q->IsStarting() && !q->IsStopping()) {
					const bool ok = q->Start();
					spdlog::info("Staff: the hands' quest wasn't running: started ({})", ok ? "ok" : "it said no");
				}
				return false;  // (in a moment)
			}
			int slot = SlotOf(a_a);
			if (slot < 0) {
				auto atWork = [](RE::TESObjectREFR* a_r) {
					return a_r && std::any_of(g_work.begin(), g_work.end(), [&](const Work& w) { return w.actor == a_r->GetFormID() && w.slot >= 0; });
				};
				for (std::uint32_t i = 0; i < EspIds::kHandSlots && slot < 0; ++i) {
					if (auto* al = Slot(i); al && !atWork(al->GetReference())) {  // (empty, or someone left in it off work)
						al->ForceRefTo(a_a);
						if (al->GetReference() == a_a) {
							slot = static_cast<int>(i);
						}
					}
				}
			}
			if (slot < 0) {
				spdlog::info("Staff: {} couldn't be put in the hands' alias (none free, or the game said no)", NameOf(a_w.actor));
				return false;
			}
			if (auto* lean = LeanFor(a_w, a_spot); lean && a_a->extraList.GetLinkedRef(nullptr) != lean) {
				a_a->extraList.SetLinkedRef(lean, nullptr);
			}
			a_w.slot = slot;
			a_w.rank = -1;
			SetRank(a_w, a_a, kLean);
			spdlog::info("Staff: {} in the hands' alias {}: the alias's packages run her now", NameOf(a_w.actor), slot);
			return true;
		}

		// You've left the shop and she's still its hire: she stays in, off work (the alias's sandbox round the counter:
		// about the shop, sitting, eating, sleeping at night), there when you're back. Not moved, not let go
		void Stay(Work& a_w)
		{
			auto* a = ActorOf(a_w.actor);
			if (a) {
				SetRank(a_w, a, OffRank());
			}
			spdlog::info("Staff: {} is off work, in the shop (about it, sitting, eating; to bed at night)", NameOf(a_w.actor));
			World::Remove(World::ByID(a_w.home));  // (she lives here now)
			a_w.home = 0;
			World::Remove(World::ByID(a_w.behind));
			a_w.behind = 0;
			// (the lean marker stays: her linked ref, the middle of where she goes about; taken up again as she's back at work)
		}

		// At work and sat in something not her lean marker, or on it but off its spot (from about the shop while you
		// were away: back in, she was leaning 60 units on, in the counter, and the lean package left her be, "at the
		// counter"). Up out of it at once and slid to her spot behind the counter; the lean package seats her right
		bool OutOfWrongSeat(Work& a_w, RE::Actor* a_a, RE::TESObjectREFR* a_spot, const char* a_when)
		{
			if (!a_a || a_a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kIsSitting) {
				return false;
			}
			auto*       lean = World::ByID(a_w.lean);
			auto        furnH = a_a->GetOccupiedFurniture();
			auto        furn = furnH.get();
			const float d = lean && a_a->GetParentCell() == lean->GetParentCell() ? World::Dist2D(a_a->GetPosition(), lean->GetPosition()) : 1e9f;
			if (lean && (!furn || furn.get() == lean) && d < 40.0f) {
				return false;
			}
			auto* base = furn ? furn->GetBaseObject() : nullptr;
			spdlog::info("Staff: {} {} sat in {} {:08X} ({}), {:.0f} from the lean marker: up out of it, to her spot", NameOf(a_w.actor), a_when,
				furn ? (furn.get() == lean ? "her lean marker, off its spot," : "the wrong seat,") : "something", base ? base->GetFormID() : 0,
				base && base->GetName() ? base->GetName() : "", d > 1e8f ? -1.0f : d);
			a_a->StopInteractingQuick(true);
			PutAt(a_a, a_spot ? a_spot : lean);
			a_a->EvaluatePackage(true, false);
			return true;
		}

		void Begin(Shops::Shop& a_s, int a_index, RE::Actor* a_a)
		{
			const auto* f = Shops::Forms(a_s.kind);
			auto*       entry = f ? World::ByID(World::Ours(f->entry)) : nullptr;
			if (!entry || !a_a) {
				return;
			}
			Work w;
			w.actor = a_a->GetFormID();
			w.shop = a_s.id;
			w.index = a_index;
			UndoOldHolds(a_a);
			if (auto* linked = a_a->extraList.GetLinkedRef(nullptr); linked && linked->GetBaseObject() &&
																	   linked->GetBaseObject()->GetFormID() == kCounterLean) {
				if (linked->formFlags & RE::TESForm::RecordFlags::kPersistent) {
					w.lean = linked->GetFormID();  // (stayed in the shop: her lean marker, kept)
					for (auto& h : a_s.hires) {
						if (h.actor == w.actor) {
							h.lean = w.lean;
						}
					}
				} else {
					if (a_a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) {
						a_a->StopInteractingQuick(true);  // (up off it first)
					}
					a_a->extraList.SetLinkedRef(nullptr, nullptr);  // (one from 0.16.6 or 0.16.7, temporary: a new one)
					Retire(linked);
				}
			}
			auto* spot = PostFor(w, a_s);
			if (a_a->GetParentCell() != entry->GetParentCell()) {
				// Not in the shop (you've come in, and she works here): already at the counter as you arrive
				if (auto* home = World::Place(a_a, World::XMarker(), true)) {
					w.home = home->GetFormID();
				}
				auto* lean = LeanFor(w, spot);
				a_a->MoveTo(lean ? lean : spot ? spot : entry);
				Customers::RecheckLater(a_a->GetFormID());
				spdlog::info("Staff: {} is at work in {} (brought to the counter)", NameOf(w.actor), a_s.name);
			} else {
				spdlog::info("Staff: {} is in {} already: to the counter", NameOf(w.actor), a_s.name);
				LeanFor(w, spot);
				OutOfWrongSeat(w, a_a, spot, "back at work,");
			}
			Enlist(w, a_a, spot);
			g_work.push_back(w);
		}

		// one hire's work this frame; false: they're done here
		bool OursRunning(RE::Actor* a_a)
		{
			auto*       proc = a_a->GetActorRuntimeData().currentProcess;
			const auto* pk = proc ? proc->currentPackage.package : nullptr;
			return pk && (pk == OurPackage(EspIds::kHandLeanPackage) || pk == OurPackage(EspIds::kHandServePackage) ||
							 pk == OurPackage(EspIds::kHandOffPackage));
		}

		// At work, in the alias, and her own package running her 4 s on (0.16.8's log: rank 0, her editor-location
		// sandbox, walking at the shop's wall towards wherever she came from): the alias's hold put back - her link to
		// the lean marker, the alias, her rank - and her AI asked again, from scratch the second time. Still hers the
		// third time: a new lean marker (the one she has, one she can't get to or use)
		bool Reclaim(Work& a_w, RE::Actor* a_a, RE::TESObjectREFR* a_spot, float a_dt)
		{
			if (OursRunning(a_a)) {
				a_w.notOurs = 0.0f;
				a_w.reclaims = 0;
				return false;
			}
			if ((a_w.notOurs += a_dt) < 4.0f) {
				return false;
			}
			a_w.notOurs = 0.0f;
			++a_w.reclaims;
			auto*       proc = a_a->GetActorRuntimeData().currentProcess;
			const auto* pk = proc ? proc->currentPackage.package : nullptr;
			if (a_w.reclaims >= 3) {
				if (auto* old = World::ByID(a_w.lean)) {
					if (a_a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal) {
						a_a->StopInteractingQuick(true);
					}
					a_a->extraList.SetLinkedRef(nullptr, nullptr);
					Retire(old);
				}
				a_w.lean = 0;
			}
			auto* lean = LeanFor(a_w, a_spot);
			if (lean && a_a->extraList.GetLinkedRef(nullptr) != lean) {
				a_a->extraList.SetLinkedRef(lean, nullptr);
			}
			if (auto* al = Slot(static_cast<std::uint32_t>(a_w.slot))) {
				al->ForceRefTo(a_a);
			}
			const int rank = a_w.rank;
			a_w.rank = -1;
			if (auto* f = HandFaction(); f && a_a->IsInFaction(f)) {
				a_a->RemoveFromFaction(f);  // (and back in, below: her rank set fresh)
			}
			SetRank(a_w, a_a, rank < 0 ? kLean : rank);
			a_a->EvaluatePackage(true, a_w.reclaims >= 2);
			spdlog::info("Staff: {} run by her own package {:08X} at work, not the alias's: put back under it ({}{}{})", NameOf(a_w.actor),
				pk ? pk->GetFormID() : 0, a_w.reclaims, a_w.reclaims >= 2 ? ", her AI from scratch" : "", a_w.reclaims >= 3 ? ", a new lean marker" : "");
			if (a_w.reclaims >= 3) {
				a_w.reclaims = 0;
			}
			return true;
		}

		bool Update(Work& a_w, Shops::Shop& a_s, float a_dt)
		{
			auto* a = ActorOf(a_w.actor);
			if (!a || a->IsDead()) {
				return false;
			}
			a_w.age += a_dt;
			auto* spot = PostFor(a_w, a_s);
			// not in the alias yet (the quest starting): tried again every second
			if (a_w.slot < 0 || SlotOf(a) != a_w.slot) {
				if ((a_w.enlistTry -= a_dt) <= 0.0f) {
					a_w.enlistTry = 1.0f;
					a_w.slot = -1;
					Enlist(a_w, a, spot);
				}
				return true;
			}
			if (a->IsInCombat()) {
				return true;  // (in a fight: left to it, kept on)
			}
			LeanFor(a_w, spot);  // (moved along if the counter was)
			if (Reclaim(a_w, a, spot, a_dt)) {
				return true;
			}
			// Someone on the way to pay, or being served: stood (the serve package: where she is, not moved or
			// turned). Nobody: leaning on the counter
			if (a_w.serving > 0.0f) {
				a_w.serving -= a_dt;
			}
			const bool someone = a_w.serving > 0.0f || Customers::ComingToCounter(a_w.shop);
			SetRank(a_w, a, someone ? kServe : kLean);
			// at the counter: leaning on it, or stood within reach of her spot (a little further to stop being there)
			const bool  inFurniture = a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal;
			// Serving and still leaning: up off the counter. The serve package (the game's DoNothing) runs, but never
			// takes anyone out of furniture (0.16.0's log: "stand-and-serve ... leaning (in furniture)" through a whole
			// sale). The counter's own way up (IdleCounterExit), as the game plays it; still leaning a moment later,
			// the exit sent to her animation straight
			if (a_w.rank == kServe && inFurniture) {
				if ((a_w.standTry -= a_dt) <= 0.0f) {
					a_w.standTry = 1.5f;
					++a_w.stands;
					if (a_w.stands == 1) {
						auto*      idle = RE::TESForm::LookupByID<RE::TESIdleForm>(kCounterExit);
						const bool asked = idle && Call(a, "PlayIdle", idle);
						spdlog::info("Staff: {} up off the counter to serve (the counter's way up{})", NameOf(a_w.actor), asked ? "" : ": couldn't ask");
					} else if (a_w.stands <= 4) {
						a->NotifyAnimationGraph("IdleChairExitStart");
						spdlog::info("Staff: {} still leaning to serve: the way up sent again ({})", NameOf(a_w.actor), a_w.stands);
					}
				}
			} else {
				a_w.standTry = 0.0f;
				a_w.stands = 0;
			}
			if (a_w.rank == kLean && (a_w.seatTry -= a_dt) <= 0.0f) {
				a_w.seatTry = 2.0f;
				if (OutOfWrongSeat(a_w, a, spot, "at work,")) {
					return true;
				}
			}
			auto*       lean = World::ByID(a_w.lean);
			const float d = lean && a->GetParentCell() == lean->GetParentCell() ? World::Dist2D(a->GetPosition(), lean->GetPosition()) : 1e9f;
			const bool  was = a_w.atPost;
			a_w.atPost = inFurniture ? d < 150.0f : d < (a_w.atPost ? 130.0f : 80.0f);
			if (a_w.atPost != was) {
				spdlog::info("Staff: {} {} ({:.0f} from the lean marker{})", NameOf(a_w.actor), a_w.atPost ? "at the counter" : "away from the counter", d,
					inFurniture ? ", leaning" : "");
			}
			// at work in your sight with no 3D (invisible): off and on again (looked at every few seconds)
			if ((a_w.visCheck += a_dt) > 3.0f) {
				a_w.visCheck = 0.0f;
				auto* cell = a->GetParentCell();
				if (cell && cell->IsAttached() && !a->IsDisabled() && !a->Get3D()) {
					spdlog::info("Staff: {} has no 3D (invisible): off and on again", NameOf(a_w.actor));
					Customers::RecheckLater(a_w.actor);
				}
			}
			// What she's doing, in the log: every 3 s when it's changed (and every 30 s anyway). The alias she's in, her
			// rank, the package running her (the alias's, or her own), how far from the lean marker, leaning or not
			if ((a_w.traceIn -= a_dt) <= 0.0f) {
				a_w.traceIn = 3.0f;
				auto*       proc = a->GetActorRuntimeData().currentProcess;
				const auto* pk = proc ? proc->currentPackage.package : nullptr;
				std::string pkName = "none";
				if (pk) {
					pkName = pk == OurPackage(EspIds::kHandLeanPackage) ? "the alias's lean" :
					         pk == OurPackage(EspIds::kHandServePackage) ? "the alias's stand-and-serve" :
					         pk == OurPackage(EspIds::kHandOffPackage)   ? "the alias's off-work sandbox" :
					                                                  fmt::format("her own {:08X}", pk->GetFormID());
				}
				auto*             f = HandFaction();
				const std::string t = fmt::format("alias {}, rank {}; package {}; {} from the lean marker; {}{}{}{}", a_w.slot,
					f ? a->GetFactionRank(f, false) : -9, pkName, d > 1e8f ? std::string("?") : fmt::format("{:.0f}", std::round(d / 10.0f) * 10.0f),
					inFurniture ? "leaning (in furniture)" : "standing", a_w.atPost ? ", at the counter" : "", a_w.serving > 0.0f ? ", serving" : "",
					Customers::ComingToCounter(a_w.shop) ? ", a customer coming to pay" : "");
				if (t != a_w.lastTrace || std::fmod(a_w.age, 30.0f) < 3.0f) {
					spdlog::info("Staff: {} now: {}", NameOf(a_w.actor), t);
					a_w.lastTrace = t;
				}
			}
			return true;
		}

		// A hand still some shop's hire, her lean marker kept (Hire::lean): linked to it again, about the shop (her off-work
		// rank), and in the shop if she'd left it
		bool Relink(RE::Actor* a_a)
		{
			for (auto& sh : Shops::All()) {
				if (sh.packed) {
					continue;
				}
				for (auto& h : sh.hires) {
					if (h.actor != a_a->GetFormID()) {
						continue;
					}
					auto* lean = World::ByID(h.lean);
					if (!lean || !(lean->formFlags & RE::TESForm::RecordFlags::kPersistent) || lean->IsDisabled()) {
						// no lean marker of hers kept (a save from before they were, or it's gone): a new one, just inside
						// the shop's door, the middle of where she goes about it till she's back at work
						const auto* f = Shops::Forms(sh.kind);
						auto*       entry = f ? RE::TESForm::LookupByID<RE::TESObjectREFR>(World::Ours(f->entry)) : nullptr;
						auto*       base = RE::TESForm::LookupByID<RE::TESBoundObject>(kCounterLean);
						spdlog::info("Staff: {}'s lean marker {:08X} {}: a new one by {}'s door", NameOf(a_a->GetFormID()), h.lean,
							!lean ? "not found" : lean->IsDisabled() ? "disabled" : "not lasting", sh.name);
						lean = entry && base ? World::Place(entry, base, true) : nullptr;
						if (!lean) {
							spdlog::info("Staff: {}: no new lean marker ({})", NameOf(a_a->GetFormID()), !entry ? "the shop's entry marker isn't there" : "couldn't place one");
							return false;
						}
						h.lean = lean->GetFormID();
					}
					a_a->extraList.SetLinkedRef(lean, nullptr);
					if (auto* f = HandFaction()) {
						a_a->AddToFaction(f, static_cast<std::int8_t>(kOff));
					}
					const bool away = a_a->GetParentCell() != lean->GetParentCell();
					if (away) {
						a_a->MoveTo(lean);
						Customers::RecheckLater(a_a->GetFormID());
					}
					a_a->EvaluatePackage(true, false);
					spdlog::info("Staff: {} linked to her lean marker {:08X} again (the save doesn't keep it){}", NameOf(a_a->GetFormID()), h.lean,
						away ? ": she'd left the shop, back in it" : "");
					return true;
				}
			}
			spdlog::info("Staff: {} isn't any open shop's hire", NameOf(a_a->GetFormID()));
			return false;
		}

		// Anyone in the hands' alias still in the faction who isn't at work (a save from while she was, a crash, an older
		// build): off work. Once (out of the faction, they're nothing to it). The quest's never stopped
		void Tidy()
		{
			auto* q = HandQuest();
			auto* f = HandFaction();
			if (!q || !f || !q->IsRunning()) {
				return;
			}
			for (std::uint32_t i = 0; i < EspIds::kHandSlots; ++i) {
				auto* al = Slot(i);
				auto* a = al ? al->GetActorReference() : nullptr;
				// Not at work, and her lean marker (the middle of her packages) missing or temporary (0.16.6/0.16.7): off
				// work at once, till she's back at work with a lasting one. Her stay-in package round a temporary marker,
				// gone once the shop unloaded, crashed the game in the sandbox two minutes after you left
				if (a && a->IsInFaction(f) && std::none_of(g_work.begin(), g_work.end(), [&](const Work& w) { return w.actor == a->GetFormID(); })) {
					auto* linked = a->extraList.GetLinkedRef(nullptr);
					if (!linked || !(linked->formFlags & RE::TESForm::RecordFlags::kPersistent)) {
						// The save doesn't keep her link to her lean marker: a game loaded with you away from the shop
						// found her unlinked, took her off work, and she walked out of the shop to where she lived before.
						// Still a shop's hire, with her marker kept: linked to it again, and she stays in
						if (Relink(a)) {
							continue;
						}
						OffWork(a, "her lean marker gone or not lasting");
						continue;
					}
				}
				if (!a || !a->IsInFaction(f) ||
					std::any_of(g_work.begin(), g_work.end(), [&](const Work& w) { return w.actor == a->GetFormID() && w.slot == static_cast<int>(i); })) {
					continue;
				}
				// (still some shop's hire: staying in it while you're away)
				const auto  id = a->GetFormID();
				const auto& all = Shops::All();
				if (std::any_of(all.begin(), all.end(), [&](const auto& sh) {
						return !sh.packed && std::any_of(sh.hires.begin(), sh.hires.end(), [&](const auto& h) { return h.actor == id; });
					})) {
					continue;
				}
				OffWork(a, "not at work");
			}
		}


		// ---- the hours and the wages (every few seconds, all shops)
		int Day(double a_hours) { return static_cast<int>(std::floor(a_hours / 24.0)); }

		void Books()
		{
			const double now = World::Hours();
			const float  hour = World::HourOfDay();
			for (auto& s : Shops::All()) {
				s.state.staff = static_cast<int>(s.hires.size());
				if (s.hires.empty() || s.packed) {
					continue;
				}
				// the hours: open in the morning, shut at night
				const bool in = sim::InHours(s.kind, hour);
				if (in && !s.state.open && !s.heldShut && Shops::SomethingToSell(s)) {
					Shops::SetOpen(s, true);
					Shops::AddLog(s, Lang::F("{name} opened up", fmt::arg("name", NameOf(s.hires.front().actor))), 0);
				} else if (!in && s.state.open) {
					Shops::SetOpen(s, false);
					Shops::AddLog(s, Lang::F("{name} shut up shop for the night", fmt::arg("name", NameOf(s.hires.front().actor))), 0);
				}
				// a hand off work (shut, or you're away): about the shop by day, to bed at night
				if (auto* f = HandFaction()) {
					for (const auto& h : s.hires) {
						auto* a = ActorOf(h.actor);
						if (!a || a->IsDead() || std::any_of(g_work.begin(), g_work.end(), [&](const Work& w) { return w.actor == h.actor; })) {
							continue;
						}
						// (any rank of ours, not at work: off. A game loaded with the shop shut had left her leaning on the
						// counter all day: off work was only ever set as she left work, and she'd never been at it)
						const auto rank = a->GetFactionRank(f, false);
						if (rank >= 0 && rank != OffRank()) {
							a->AddToFaction(f, static_cast<std::int8_t>(OffRank()));
							a->EvaluatePackage(true, false);
							spdlog::info("Staff: {} {} (off work: rank {} was {})", NameOf(h.actor), OffRank() == kSleep ? "off to bed (night)" : "about the shop",
								OffRank(), rank);
						}
					}
				}
				// the wages, from the till; a week overdue (kOverdueDays) and on the next day they're gone
				const int today = Day(now);
				bool      dayEnded = false;
				Shops::NoteOpen(s);
				for (auto it = s.hires.begin(); it != s.hires.end();) {
					if (it->lastPaidDay < 0) {
						it->lastPaidDay = today;
					}
					// A day's pay: their wage (set in the ledger), for each day since they were last paid
					bool      quit = false;
					int       pay = 0, days = 0;
					bool      paidDay = false;
					if (it->lastPaidDay < today) {
						days = Shops::OpenDays(s, it->lastPaidDay, today);  // (the days it was open: shut all day, no pay)
						pay = std::clamp(it->wage, kWageMin, kWageMax) * days;
						it->lastPaidDay = today;
						paidDay = true;
						dayEnded = true;
					}
					if (paidDay && pay > 0) {
						if (s.till >= pay) {
							s.till -= pay;
							it->unpaid = 0;
							Shops::AddLog(s, Lang::F("{name}'s pay", fmt::arg("name", NameOf(it->actor))), -pay);
						} else {
							it->unpaid += days;
							it->owed += pay;
							Shops::AddLog(s, Lang::F("{name} went unpaid (the till was short)", fmt::arg("name", NameOf(it->actor))), 0);
							quit = it->unpaid > kOverdueDays;
						}
					}
					// what's owed, paid from the till as soon as there's enough in it, wherever you are
					if (!quit && it->unpaid > 0 && it->owed > 0 && s.till >= it->owed) {
						const int owed = it->owed;
						s.till -= owed;
						it->owed = 0;
						it->unpaid = 0;
						Shops::AddLog(s, Lang::F("{name} paid what was owed", fmt::arg("name", NameOf(it->actor))), -owed);
						World::Notify(Lang::F("{name} paid: {gold} gold", fmt::arg("name", NameOf(it->actor)), fmt::arg("gold", owed)));
					}
					if (quit) {
						World::Notify(Lang::F("{name} quit {shop}: over a week without pay", fmt::arg("name", NameOf(it->actor)), fmt::arg("shop", s.name)));
						Shops::AddLog(s, Lang::F("{name} quit, unpaid", fmt::arg("name", NameOf(it->actor))), 0);
						const RE::FormID gone = it->actor;
						for (auto w = g_work.begin(); w != g_work.end();) {
							if (w->actor == gone) {
								Release(*w, "quit, unpaid");
								w = g_work.erase(w);
							} else {
								++w;
							}
						}
						it = s.hires.erase(it);
					} else {
						++it;
					}
				}
				if (dayEnded || s.hires.empty()) {
					s.wageTakings = 0;  // (paid out of: the next day's takings start from nothing)
				}
				s.state.staff = static_cast<int>(s.hires.size());
			}
		}
	}

	bool ReadyForHand(const Shops::Shop& a_shop, std::string& a_why)
	{
		if (!HiredCounter(a_shop)) {
			a_why = Lang::T("A hand needs a Hired Counter to stand behind: put one in the shop first (the workshop bar's Counters).");
			return false;
		}
		if (!a_shop.counterRoom) {
			a_why = Lang::T("There's no room behind the Hired Counter for a hand to stand: clear the space behind it (go in, and it's "
			                "looked at again).");
			return false;
		}
		return true;
	}

	int WageFor(const RE::Actor*) { return kWageDefault; }

	bool SetWage(Shops::Shop& a_shop, RE::FormID a_actor, int a_gold)
	{
		for (auto& h : a_shop.hires) {
			if (h.actor == a_actor) {
				h.wage = std::clamp(a_gold, kWageMin, kWageMax);
				spdlog::info("Staff: {}'s wage at {} set to {} gold a day", NameOf(h.actor), a_shop.name, h.wage);
				return true;
			}
		}
		return false;
	}

	std::string NameOf(RE::FormID a_actor)
	{
		auto*       a = ActorOf(a_actor);
		const char* n = a ? a->GetDisplayFullName() : nullptr;
		return n && *n ? n : Lang::T("Your hand");
	}

	bool IsHired(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		for (const auto& s : Shops::All()) {
			for (const auto& h : s.hires) {
				if (h.actor == a_actor->GetFormID()) {
					return true;
				}
			}
		}
		return false;
	}

	namespace
	{
		// Who comes in (Settings): women only, men only, or everyone - the hands taken on too
		bool SexAllowed(RE::Actor* a_a)
		{
			const int who = Config::Get().customerSex;
			auto*     npc = a_a ? a_a->GetActorBase() : nullptr;
			return who == 0 || !npc || (who == 1) == (npc->GetSex() == RE::SEX::kFemale);
		}
	}

	namespace
	{
		// A trade of their own, that they'd leave to work for you: who trades (any merchant's, inn's or forge's
		// vendor faction, a spouse's store too), and the jobs the game gives its shopkeepers, innkeepers, smiths,
		// stewards and Jarls (Skyrim.esm's Job factions). Null: none
		const char* OwnTrade(RE::Actor* a_a)
		{
			struct Job
			{
				RE::FormID  id;
				const char* what;
			};
			static constexpr Job kJobs[] = {
				{ 0x00051596, "a merchant" }, { 0x0005091B, "an innkeeper" }, { 0x0005091D, "a blacksmith" }, { 0x00050922, "a steward" },
				{ 0x00050920, "a Jarl" }, { 0x0005091C, "an apothecary" }, { 0x00050921, "a spell trader" }, { 0x000806A9, "a jeweler" },
				{ 0x000806A8, "a tailor" }, { 0x00051592, "a fletcher" }, { 0x000806AA, "a fence" }, { 0x0007F6BE, "a street vendor" },
			};
			const char* found = nullptr;
			a_a->VisitFactions([&](RE::TESFaction* a_f, std::int8_t a_rank) {
				if (!a_f || a_rank < 0) {  // (a rank below 0: taken out of it)
					return false;
				}
				for (const auto& j : kJobs) {
					if (a_f->GetFormID() == j.id) {
						found = j.what;
						return true;
					}
				}
				if (a_f->IsVendor()) {
					found = "a trader (keeps a shop)";
					return true;
				}
				return false;
			});
			return found;
		}
	}

	std::vector<Candidate> Candidates(const Shops::Shop& a_shop)
	{
		std::vector<Candidate> out;
		auto*                  player = RE::PlayerCharacter::GetSingleton();
		auto*                  pl = RE::ProcessLists::GetSingleton();
		// (who's near and would take the work, whichever shop's asking: whether that shop has room for another is its own
		// page's to say. The ledger looked them up for the shop you were in, or the first: Kin's General Goods had its
		// hand, and nobody was found for the Tavern or the Alchemy)
		(void)a_shop;
		if (!player || !pl) {
			return out;
		}
		std::vector<std::pair<float, RE::Actor*>> close;
		// (who's nearby and not taken on, and why: in the log when nobody is. "Nobody nearby you" with twenty about)
		std::map<std::string, int> why;
		std::string                who;
		int                        nearby = 0;
		for (auto& h : pl->highActorHandles) {
			auto  ptr = h.get();
			auto* a = ptr.get();
			if (!a || a->IsPlayerRef() || a->IsDisabled()) {
				continue;
			}
			const float d = a->GetPosition().GetDistance(player->GetPosition());
			if (a->GetParentCell() != player->GetParentCell() && d >= 2500.0f) {
				continue;
			}
			auto*       race = a->GetRace();
			const char* trade = nullptr;
			const char* no = a->IsDead()                                            ? "dead" :
			                 a->IsChild()                                           ? "a child" :
			                 Bard::Is(a)                                            ? "the tavern's bard" :
			                 Cook::Is(a)                                            ? "the tavern's cook" :
			                 !race || !race->HasKeywordString("ActorTypeNPC")       ? "not a person" :
			                 a->IsPlayerTeammate() || a->IsCommandedActor()         ? "with you" :
			                 a->IsInCombat()                                        ? "fighting" :
			                 a->IsGuard()                                           ? "a guard" :
			                 (trade = OwnTrade(a)) != nullptr                       ? trade :
			                 a->IsHostileToActor(player)                            ? "hostile to you" :
			                 IsHired(a)                                             ? "works for you already" :
			                 Customers::IsGuard(a)                                  ? "someone's bodyguard or hireling" :
			                 !SexAllowed(a)                                         ? "not who comes in (Settings: Who comes in)" :
			                 Customers::IsCustomer(a)                               ? "shopping" :
			                 Customers::BusyWithQuest(a)                            ? "on a quest" :
			                 Workshop::IsMannequin(a)                               ? "a mannequin" :
			                                                                          nullptr;
			++nearby;
			if (no) {
				++why[no];
				if (who.size() < 600) {
					const char* n = a->GetDisplayFullName();
					who += fmt::format(" {} ({:08X}): {};", n && *n ? n : "?", a->GetFormID(), no);
				}
				continue;
			}
			close.push_back({ d, a });
		}
		if (close.empty()) {
			static auto s_said = std::chrono::steady_clock::time_point{};
			if (std::chrono::steady_clock::now() - s_said > std::chrono::seconds(10)) {
				s_said = std::chrono::steady_clock::now();
				std::string sum;
				for (const auto& [k, n] : why) {
					sum += fmt::format(" {} {},", n, k);
				}
				spdlog::info("[staff] {}: nobody near to take on: {} near you (in your cell or 25 m), all ruled out:{}{}", a_shop.name, nearby, sum, who);
			}
		}
		std::sort(close.begin(), close.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
		for (const auto& [d, a] : close) {
			if (out.size() >= 8) {
				break;
			}
			const char* n = a->GetDisplayFullName();
			out.push_back({ a->GetFormID(), n && *n ? n : Lang::T("Someone"), WageFor(a) });
		}
		return out;
	}

	bool Hire(Shops::Shop& a_shop, RE::FormID a_actor, std::string& a_why)
	{
		auto* a = ActorOf(a_actor);
		if (!a) {
			a_why = Lang::T("They're not here");
			return false;
		}
		if (static_cast<int>(a_shop.hires.size()) >= kMaxHires) {
			a_why = Lang::T("A shop has one hand: let the one you have go first");
			return false;
		}
		if (IsHired(a)) {
			a_why = Lang::T("They already work for you");
			return false;
		}
		if (!ReadyForHand(a_shop, a_why)) {
			return false;
		}
		Shops::Shop::Hire h;
		h.actor = a_actor;
		h.wage = WageFor(a);
		h.lastPaidDay = Day(World::Hours());
		a_shop.hires.push_back(h);
		a_shop.state.staff = static_cast<int>(a_shop.hires.size());
		Shops::AddLog(a_shop, Lang::F("Took on {name} for {gold} gold a day", fmt::arg("name", NameOf(a_actor)), fmt::arg("gold", kWageDefault)), 0);
		World::Notify(Lang::F("{name} works for {shop} now ({gold} gold a day)", fmt::arg("name", NameOf(a_actor)), fmt::arg("shop", a_shop.name), fmt::arg("gold", kWageDefault)));
		return true;
	}

	bool PayOwed(Shops::Shop& a_shop, RE::FormID a_actor, std::string& a_why)
	{
		auto it = std::find_if(a_shop.hires.begin(), a_shop.hires.end(), [&](const Shops::Shop::Hire& h) { return h.actor == a_actor; });
		if (it == a_shop.hires.end() || it->owed <= 0) {
			a_why = Lang::T("Nothing's owed");
			return false;
		}
		// from your own purse, wherever you are; what it's short, from the till
		auto*     player = RE::PlayerCharacter::GetSingleton();
		const int owed = it->owed;
		const int purse = player ? static_cast<int>(player->GetGoldAmount()) : 0;
		const int fromYou = (std::min)(purse, owed);
		const int fromTill = owed - fromYou;
		if (fromTill > a_shop.till) {
			a_why = Lang::F("{gold} gold owed: not enough in your purse and the till", fmt::arg("gold", owed));
			return false;
		}
		a_shop.till -= fromTill;
		if (fromYou > 0) {
			player->RemoveItem(World::Gold(), fromYou, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		it->unpaid = 0;
		it->owed = 0;
		Shops::AddLog(a_shop, Lang::F("{name} paid what was owed", fmt::arg("name", NameOf(a_actor))), -owed);
		World::Notify(Lang::F("{name} paid: {gold} gold", fmt::arg("name", NameOf(a_actor)), fmt::arg("gold", owed)));
		spdlog::info("Staff: {} paid {} owed ({} from the till, {} from your purse)", NameOf(a_actor), owed, fromTill, fromYou);
		return true;
	}

	void LetGo(Shops::Shop& a_shop, RE::FormID a_actor)
	{
		for (auto w = g_work.begin(); w != g_work.end();) {
			if (w->actor == a_actor) {
				Release(*w);
				w = g_work.erase(w);
			} else {
				++w;
			}
		}
		const auto before = a_shop.hires.size();
		std::erase_if(a_shop.hires, [&](const Shops::Shop::Hire& h) { return h.actor == a_actor; });
		if (a_shop.hires.size() != before) {
			Shops::AddLog(a_shop, Lang::F("Let {name} go", fmt::arg("name", NameOf(a_actor))), 0);
		}
		a_shop.state.staff = static_cast<int>(a_shop.hires.size());
	}

	void Forget()
	{
		g_work.clear();
		g_tidyIn = 0.0f;  // (looked over on the loaded game's first frame)
	}

	void ToCounter(int a_shopId, bool a_hurry)
	{
		// (she goes to the counter herself: the alias's lean package. Kept waiting, a customer has her put there)
		auto* s = Shops::ById(a_shopId);
		if (!s || !a_hurry) {
			return;
		}
		for (auto& w : g_work) {
			if (w.shop != a_shopId || w.index != 0 || w.atPost) {
				continue;
			}
			auto* a = ActorOf(w.actor);
			auto* to = World::ByID(w.lean);
			if (!to) {
				to = PostFor(w, *s);
			}
			if (a && to) {
				PutAt(a, to);
				spdlog::info("Staff: {} put at the counter: a customer waiting to pay", NameOf(w.actor));
			}
		}
	}

	RE::Actor* Serve(int a_shopId, RE::Actor* a_customer)
	{
		for (auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.atPost && a_customer) {
				if (auto* a = ActorOf(w.actor)) {
					// stood where she is (the alias's stand-and-serve package): not moved, not turned
					w.serving = 8.0f;
					SetRank(w, a, kServe);
					return a;
				}
			}
		}
		return nullptr;
	}

	void HandOver(int a_shopId)
	{
		for (auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.atPost) {
				if (auto* a = ActorOf(w.actor)) {
					a->NotifyAnimationGraph("IdleGive");  // (the goods across the counter)
				}
			}
		}
	}

	void DoneServing(int a_shopId)
	{
		for (auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0) {
				w.serving = (std::min)(w.serving, 1.5f);  // (a moment more, then back on the lean)
			}
		}
	}

	bool CounterBehind(const Shops::Shop& a_s, RE::TESObjectREFR* a_counter, RE::NiPoint3& a_at)
	{
		const auto* f = Shops::Forms(a_s.kind);
		float       yaw = 0.0f;
		return BehindCounter(a_counter, f ? World::ByID(World::Ours(f->entry)) : nullptr, a_at, yaw, &a_s);
	}

	RE::Actor* HandAtCounter(int a_shopId)
	{
		for (const auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.atPost) {
				return RE::TESForm::LookupByID<RE::Actor>(w.actor);
			}
		}
		return nullptr;
	}

	RE::TESObjectREFR* PayCounter(int a_shopId, RE::NiPoint3& a_handAt)
	{
		auto* s = Shops::ById(a_shopId);
		if (!s) {
			return nullptr;
		}
		for (auto& w : g_work) {
			if (w.shop != a_shopId || w.index != 0) {
				continue;
			}
			auto* hc = HiredCounter(*s);
			auto* spot = PostFor(w, *s);
			if (hc && spot && spot != hc) {
				a_handAt = spot->GetPosition();
				return hc;
			}
		}
		return nullptr;
	}

	bool Speak(RE::Actor* a_a, RE::FormID a_topic)
	{
		auto* topic = RE::TESForm::LookupByID<RE::TESTopic>(a_topic);
		if (!a_a || !topic || a_a->IsDead() || !a_a->Is3DLoaded()) {
			return false;
		}
		// (Say: the game picks a line of the topic's for them, by its own conditions: their voice, the hour...)
		const bool sent = Call(a_a, "Say", topic, static_cast<RE::Actor*>(nullptr), false);
		Chatter::Said(a_a, a_topic, sent);  // (followed in the chatter log, to its subtitle going)
		return sent;
	}

	bool AtCounter(int a_shopId)
	{
		bool any = false;
		for (const auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0) {
				any = true;
				if (w.atPost) {
					return true;
				}
			}
		}
		return !any;
	}

	void SendAllHome()
	{
		for (auto& w : g_work) {
			Release(w);
		}
		g_work.clear();
	}

	void WorkAway(Shops::Shop& a_shop, double a_hours)
	{
		if (a_shop.hires.empty() || a_hours <= 0.0 || !Display::kLayout) {
			return;  // (goods put out by hand: the places that sold are filled again as you come in)
		}
		// about a load an hour each, onto the emptiest shelf
		int loads = static_cast<int>(std::floor(a_hours * static_cast<double>(a_shop.hires.size())));
		loads = (std::min)(loads, 24);
		int moved = 0;
		for (int i = 0; i < loads; ++i) {
			auto* from = StorageWithGoods(a_shop);
			auto* to = EmptiestShelf(a_shop);
			if (!from || !to) {
				break;
			}
			const int n = Carry(a_shop, from, to, 12);
			if (n <= 0) {
				break;
			}
			moved += n;
		}
		if (moved > 0) {
			Shops::AddLog(a_shop, moved == 1 ? std::string(Lang::T("Your hands put 1 thing out on the shelves")) : Lang::F("Your hands put {count} things out on the shelves", fmt::arg("count", moved)), 0);
		}
	}

	void Tick(float a_dt)
	{
		Perf::Timed t("hired hands (each frame)");
		RetireTick(a_dt);
		g_clock += a_dt;
		if (g_clock >= 5.0f) {
			g_clock = 0.0f;
			Books();
			// one hand a shop now: a second, hired before, let go (with a word)
			for (auto& s : Shops::All()) {
				while (static_cast<int>(s.hires.size()) > kMaxHires) {
					const RE::FormID gone = s.hires.back().actor;
					World::Notify(Lang::F("{name} no longer works at {shop}: a shop has one hand now", fmt::arg("name", NameOf(gone)), fmt::arg("shop", s.name)));
					LetGo(s, gone);
				}
			}
		}
		// at work: while you're in the shop, it's open and it's their hours
		auto* cur = Shops::Current();
		// (at the counter while it's open; shut, she's off work about the shop, and to bed at night)
		// (and shut, while customers are still in: she stays at the counter till the last has paid and gone)
		const bool working = cur && !cur->packed && (cur->state.open || Customers::InShop() > 0);
		// room behind the Hired Counter: looked at while you're in (a hand can be hired from anywhere after)
		static float s_room = 0.0f;
		if (cur && (s_room += a_dt) > 2.0f) {
			s_room = 0.0f;
			auto*        hc = HiredCounter(*cur);
			const auto*  f = Shops::Forms(cur->kind);
			RE::NiPoint3 at;
			float        yaw = 0.0f;
			if (!hc) {
				cur->counterRoom = false;
			} else if (hc->Get3D()) {
				cur->counterRoom = BehindCounter(hc, f ? World::ByID(World::Ours(f->entry)) : nullptr, at, yaw, cur);
			}
		}
		for (auto w = g_work.begin(); w != g_work.end();) {
			const bool hired = cur && w->shop == cur->id &&
			                   std::any_of(cur->hires.begin(), cur->hires.end(), [&](const auto& h) { return h.actor == w->actor; });
			const bool there = cur && hired && working;
			if (!there || !Update(*w, *cur, a_dt)) {
				auto* a = ActorOf(w->actor);
				if (!there && a && !a->IsDead() && StillHired(*w)) {
					Stay(*w);  // (you've gone, or into another shop: she stays in hers)
				} else {
					Release(*w, !cur ? "you're out of the shop" : !hired ? "not hired here" : !working ? "the shop's packed or shut" :
					            "gone (dead, or not in the game)");
				}
				w = g_work.erase(w);
			} else {
				++w;
			}
		}
		if ((g_tidyIn -= a_dt) <= 0.0f) {
			g_tidyIn = 2.0f;
			Tidy();  // (at once on a game's first frame, then every 2 s)
		}
		{
			// (in the log: when your hand's working here, and when not, and why)
			static int s_was = -1;
			const int  now = !cur || cur->hires.empty() ? -1 : working ? 1 : 0;
			if (now != s_was && now >= 0) {
				spdlog::info("Staff: {} {}", cur->name,
					working ? "has your hand at work (it's open)" :
					cur->packed ? "is packed: your hand's off" :
					cur->heldShut ? "is shut (you shut it): your hand stays out till you open it" :
					"is shut: your hand stays out till it's open");
			}
			s_was = now;
		}
		if (!working) {
			return;
		}
		static float s_told = 0.0f;
		s_told -= a_dt;
		for (int i = 0; i < static_cast<int>(cur->hires.size()); ++i) {
			const RE::FormID id = cur->hires[i].actor;
			if (std::none_of(g_work.begin(), g_work.end(), [&](const Work& w) { return w.actor == id; })) {
				auto* a = ActorOf(id);
				if (a && !a->IsDead() && !a->IsInCombat()) {
					Begin(*cur, i, a);
				} else if (s_told <= 0.0f) {
					s_told = 30.0f;
					spdlog::info("Staff: {} ({:08X}) can't come in to work: {}", NameOf(id), id, !a ? "not found" : a->IsDead() ? "dead" : "fighting");
				}
			}
		}
	}
}
