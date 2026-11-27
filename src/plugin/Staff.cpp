// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Staff.h"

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
		// ---- calling the actor's Papyrus functions (walking somewhere, standing still)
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

		// The game's own packages a hand is given at work: held still (DoNothing), or about on their own (a sandbox
		// round where it starts: idling, leaning, chatting with whoever's by). Mostly round the counter (256 units:
		// behind it and just about it); now and then, with nobody in, round the whole room (1024)
		constexpr RE::FormID kDoNothing = 0x000654E2;
		constexpr RE::FormID kRoamNear = 0x000956B8;  // Skyrim.esm: DefaultSandboxCurrentLocation256 (near self)
		constexpr RE::FormID kRoam = 0x000BFB6B;      // Skyrim.esm: DefaultSandboxCurrentLocation1024 (near self)
		constexpr RE::FormID kCounterLean = 0x0006CF36;  // Skyrim.esm: CounterLeanMarker (furniture: leaning on a counter)
		RE::TESPackage*      CounterPackage()
		{
			return EspIds::kHandPackage ? RE::TESForm::LookupByID<RE::TESPackage>(World::Ours(EspIds::kHandPackage)) : nullptr;
		}
		bool OnOurPackage(RE::Actor* a_a)
		{
			auto* proc = a_a ? a_a->GetActorRuntimeData().currentProcess : nullptr;
			const auto* p = proc ? proc->currentPackage.package : nullptr;
			auto* lean = EspIds::kHandLeanPackage ? RE::TESForm::LookupByID<RE::TESPackage>(World::Ours(EspIds::kHandLeanPackage)) : nullptr;
			return p && (p->GetFormID() == kDoNothing || p->GetFormID() == kRoam || p->GetFormID() == kRoamNear ||
							(CounterPackage() && p == CounterPackage()) || (lean && p == lean));
		}

		// about on their own: from where they stand (the counter), never out of the shop
		bool Roam(RE::Actor* a_a, bool a_wide)
		{
			static auto* s_near = RE::TESForm::LookupByID<RE::TESPackage>(kRoamNear);
			static auto* s_wide = RE::TESForm::LookupByID<RE::TESPackage>(kRoam);
			auto*        s_roam = a_wide ? s_wide : s_near;
			auto*        proc = a_a ? a_a->GetActorRuntimeData().currentProcess : nullptr;
			if (!s_roam || !proc) {
				return false;
			}
			if (proc->currentPackage.package != s_roam) {
				a_a->PutCreatedPackage(s_roam, true, false, true);
			}
			return true;
		}

		void PathTo(RE::Actor* a_a, RE::TESObjectREFR* a_to)
		{
			Call(a_a, "SetDontMove", false);
			// (the do-nothing package they're held with lifted, or it holds them through the walk too)
			if (OnOurPackage(a_a)) {
				a_a->EvaluatePackage(false, false);
			}
			Call(a_a, "PathToReference", static_cast<RE::TESObjectREFR*>(a_to), 1.0f);  // (a share of walking pace: 0 was standing still)
		}

		struct Work;
		Work* WorkOf(RE::Actor* a_a);
		void  WalkTo(RE::Actor* a_a, RE::TESObjectREFR* a_to);

		// Held where they are: the game's do-nothing package in place of their own plans (their day's plans walked
		// them straight back out of the shop, between walks and once they'd got to the counter), or let go
		void StandStill(RE::Actor* a_a, bool a_still)
		{
			if (!a_a) {
				return;
			}
			if (a_still) {
				Customers::HoldStill(a_a);
			} else if (OnOurPackage(a_a)) {
				a_a->EvaluatePackage(false, false);  // (back to their own life)
			}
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

		// the door to the street opened for a moment (going in or out)
		void OpenDoorAwhile(const Shops::Shop& a_s)
		{
			const auto* f = Shops::Forms(a_s.kind);
			auto*       door = f ? World::ByID(World::Ours(f->exitDoor)) : nullptr;
			if (!door) {
				return;
			}
			RE::BGSOpenCloseForm::SetOpenState(door, true, false);
			const RE::FormID did = door->GetFormID();
			std::thread([did]() {
				std::this_thread::sleep_for(std::chrono::milliseconds(2500));
				SKSE::GetTaskInterface()->AddTask([did]() {
					if (auto* d = World::ByID(did)) {
						RE::BGSOpenCloseForm::SetOpenState(d, false, false);
					}
				});
			}).detach();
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
			std::vector<RE::FormID> ids = a_s.furniture;
			if (a_s.stock) {
				ids.push_back(a_s.stock);
			}
			for (const auto id : ids) {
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

		// ---- at work (while you're in the shop and it's open)
		enum class Job
		{
			ToPost,     // walking to where they stand
			AtPost,     // standing there (the counter)
			ToStorage,  // fetching goods
			ToShelf,    // putting them out
			ToLook,     // a walk round the shop (every 30 s)
			Looking,    // stopped there a moment
			Roaming,    // about the shop on their own: chatting, idling, sitting a while, looking things over
			Leaving     // shut: out of the door
		};
		struct Work
		{
			RE::FormID actor = 0;
			int        shop = 0;
			int        index = 0;      // 0: the counter; 1: the shelves
			RE::FormID home = 0;       // where they were (a marker), to go back to
			RE::FormID behind = 0;     // a marker behind the counter, facing the shop: where they stand
			// a walk round the furniture: the walk grid's points, walked to one at a time (a marker moved along), then the
			// spot itself. The game's own way (its navmesh knows nothing of your counters) ran them into an L of counters
			std::vector<RE::NiPoint3> route;
			std::size_t               leg = 0;
			RE::FormID                legMarker = 0;
			RE::FormID                routeTo = 0;
			Job        job = Job::ToPost;
			RE::FormID target = 0;
			RE::FormID from = 0;       // the storage the goods come from
			float      age = 0.0f;     // seconds on this job
			float      untilRestock = 20.0f;
			float      untilWander = 30.0f;
			float      untilRoam = 8.0f;   // (stood at the counter this long, then about it on their own)
			float      roamFor = 60.0f;    // (about this long, then stood at the counter again)
			bool       roamWide = false;   // (round the whole room this time, not just the counter)
			int        roams = 0;
			float      roamCheck = 0.0f;
			float      watch = 0.0f;  // (since they were last told where to be)
			float      visCheck = 0.0f;
			RE::FormID lean = 0;
			float      leanTry = 0.0f;  // (till they're next put on the lean marker, if not on it: straight on at first)
			float      leanFor = 0.0f;  // (how long she's been on the lean, in it)
			int        ai = -1;  // (her AI as last set at the counter: 1 on, 0 off, -1 not yet)
			float      serving = 0.0f;
			bool       leaning = false;
			int        held = -1;  // (SetDontMove as last asked at the counter: -1 not yet)
			bool       anchored = false;  // (where the game keeps her moved to her spot: her own then noted here)
			RE::NiPoint3 homePos, homeRot;
			RE::NiPoint3 leanAt{ 1e9f, 1e9f, 1e9f };  // (where the lean marker was last put, and turned)
			float      leanYaw = 0.0f;
			float      traceIn = 0.0f;   // (till her doings are next written to the log)
			std::string lastTrace;  // (on the counter's lean marker, nobody coming to pay)  // (serving a customer across the counter: stood up off the lean, facing them)
			float      doorCheck = 0.0f;  // (since they were last turned back from a door out)
			int        turnedBack = 0;
			float      doorD = 1e9f;  // (how far from a door out at the last look: closing in on it, or not)
			// a walk's progress: the closest they've got to its target, and how long since they got any closer
			RE::FormID walkFor = 0;
			float      best = 0.0f;
			float      stalled = 0.0f;
			int        nudges = 0;
		};
		std::vector<Work> g_work;
		float             g_clock = 0.0f;
		std::mt19937      g_rng{ std::random_device{}() };

		RE::Actor* ActorOf(RE::FormID a_id) { return RE::TESForm::LookupByID<RE::Actor>(a_id); }

		Work* WorkOf(RE::Actor* a_a)
		{
			for (auto& w : g_work) {
				if (a_a && w.actor == a_a->GetFormID()) {
					return &w;
				}
			}
			return nullptr;
		}

		// To a spot: round the furniture by the walk grid (the next of its points first), then straight to it
		void WalkTo(RE::Actor* a_a, RE::TESObjectREFR* a_to)
		{
			auto* w = WorkOf(a_a);
			if (!a_a || !a_to || !w) {
				PathTo(a_a, a_to);
				return;
			}
			w->route = Customers::GridRoute(a_a->GetPosition(), a_to->GetPosition());
			w->leg = 0;
			w->routeTo = a_to->GetFormID();
			// (the first point's where they stand; the last, beside the spot: the spot itself is walked to after)
			while (w->leg < w->route.size() && World::Dist2D(w->route[w->leg], a_a->GetPosition()) < 50.0f) {
				++w->leg;
			}
			if (w->leg + 1 >= w->route.size()) {
				w->route.clear();  // (near, or no way round on the grid: straight there)
				PathTo(a_a, a_to);
				return;
			}
			auto* m = World::ByID(w->legMarker);
			if (!m) {
				if (auto* xm = RE::TESForm::LookupByID<RE::TESBoundObject>(0x0000003B)) {  // XMarker
					m = World::Place(a_a, xm, true);
					w->legMarker = m ? m->GetFormID() : 0;
				}
			}
			if (!m) {
				w->route.clear();
				PathTo(a_a, a_to);
				return;
			}
			World::MoveRef(m, w->route[w->leg], 0.0f);
			PathTo(a_a, m);
		}

		// along the route: on to the next point once they're at this one; the last, then the spot
		void FollowRoute(Work& a_w, RE::Actor* a_a)
		{
			if (a_w.route.empty() || !a_a) {
				return;
			}
			if (World::Dist2D(a_w.route[a_w.leg], a_a->GetPosition()) > 45.0f) {
				return;
			}
			++a_w.leg;
			auto* m = World::ByID(a_w.legMarker);
			if (a_w.leg + 1 < a_w.route.size() && m) {
				World::MoveRef(m, a_w.route[a_w.leg], 0.0f);
				PathTo(a_a, m);
			} else {
				a_w.route.clear();
				if (auto* to = World::ByID(a_w.routeTo)) {
					PathTo(a_a, to);
				}
			}
		}

		void Unanchor(Work& a_w, RE::Actor* a_a);

		void Release(Work& a_w, const char* a_why = "")
		{
			spdlog::info("Staff: {} let go from work{}{}", NameOf(a_w.actor), *a_why ? ": " : "", a_why);
			auto* a = ActorOf(a_w.actor);
			if (a) {
				Call(a, "SetDontMove", false);  // (free to walk again: off the counter)
				Call(a, "EnableAI", true);  // (her own life again)
				a_w.held = -1;
				a_w.ai = -1;
				a_w.leanFor = 0.0f;
				Unanchor(a_w, a);  // (where the game keeps her: hers again)
				StandStill(a, false);
				if (auto* home = World::ByID(a_w.home)) {
					a->MoveTo(home);
					Customers::RecheckLater(a_w.actor);  // (no 3D after the move: off and on again)
				} else if (a_w.home == 0 && a->GetParentCell() && a->GetParentCell()->IsInteriorCell()) {
					Call(a, "MoveToMyEditLocation");  // (nowhere noted: back where the game keeps them)
				}
				a->EvaluatePackage(true, false);
			}
			World::Remove(World::ByID(a_w.home));
			a_w.home = 0;
			World::Remove(World::ByID(a_w.behind));
			a_w.behind = 0;
			if (a) {
				a->extraList.SetLinkedRef(nullptr, nullptr);  // (off the counter's lean marker)
			}
			World::Remove(World::ByID(a_w.lean));
			a_w.lean = 0;
			World::Remove(World::ByID(a_w.legMarker));
			a_w.legMarker = 0;
			a_w.route.clear();
		}

		// Something (not someone: the hand standing there, a customer) between two points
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
				if (hit.ref && hit.ref->Is(RE::FormType::ActorCharacter)) {
					a_from = hit.point + unit * 4.0f;  // (past them)
					if ((a_to - a_from).Dot(unit) <= 0.0f) {
						return false;
					}
					continue;
				}
				return true;
			}
			return false;
		}

		// The spot behind a counter: off its long side away from the door you come in by (the customers' side is the
		// door's), a little past its back edge, facing the door. If a wall is that side, the other.
		bool BehindCounter(RE::TESObjectREFR* a_counter, RE::TESObjectREFR* a_entry, RE::NiPoint3& a_pos, float& a_yaw)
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
			if ((door.x - mid.x) * dir.x + (door.y - mid.y) * dir.y > 0.0f) {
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
			if (!BehindCounter(post, f ? World::ByID(World::Ours(f->entry)) : nullptr, at, yaw)) {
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

		// facing the way their spot faces (the shop, from behind the counter)
		void Face(RE::Actor* a_a, RE::TESObjectREFR* a_spot)
		{
			if (a_a && a_spot) {
				Call(a_a, "SetAngle", 0.0f, 0.0f, a_spot->GetAngleZ() * 57.29578f);
			}
		}

		bool Near(RE::Actor* a_a, RE::TESObjectREFR* a_r, float a_d)
		{
			return a_a && a_r && a_a->GetParentCell() == a_r->GetParentCell() && a_a->GetPosition().GetDistance(a_r->GetPosition()) < a_d;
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

		// Behind the counter as the game's own shopkeepers are (Belethor, Arcadia): a CounterLeanMarker on their spot,
		// linked to them, and the package their own: sandboxing in 50 units of it (leaning on the counter), keeping an
		// eye on you. Held still instead if the plugin hasn't the package. True: on it
		// Her AI, at the counter. Off while she's leaning: her own package (a sandbox she'll never give up) had her
		// up off the lean, a step away and back, and picking another lean idle every loop or two. Off, nothing picks
		// for her: the lean she's in plays on. On to get on the lean, and to stand up and serve. Set only on a change
		void Ai(Work& a_w, RE::Actor* a_a, bool a_on)
		{
			if (a_w.ai != (a_on ? 1 : 0)) {
				a_w.ai = a_on ? 1 : 0;
				Call(a_a, "EnableAI", a_on);
			}
		}

		// kept from walking (SetDontMove), asked only when it changes
		void Hold(Work& a_w, RE::Actor* a_a, bool a_on)
		{
			if (a_w.held != (a_on ? 1 : 0)) {
				a_w.held = a_on ? 1 : 0;
				Call(a_a, "SetDontMove", a_on);
			}
		}

		// Behind the counter, as a shopkeeper. Nobody coming to pay: leaning on the counter (a CounterLeanMarker where
		// the game's own are, 22 units off the counter's back edge, linked to her; her package our own, SitTarget on
		// that linked ref: Skyrim.esm's GuardRiftenExteriorTowerStay, all day). Someone on their way to pay, or at the
		// counter: up off it and stood on her spot, held (the game's do-nothing package, and kept from walking: a hired
		// hand's own day's packages came back whenever the game looked at her AI again, a customer coming in for one, and she
		// walked off and was put back, over and over), ready
		// to serve them. True: on her spot
		// Her own package can't be got rid of: the log has her own (a hired wench's DefaultSandboxEditorLocation512:
		// sandboxing within 512 of where the game keeps her) in charge the whole time, ours (the do-nothing hold, the
		// lean) never lasting a moment. So it's worked with, not fought: where the game keeps her ('editor location')
		// is moved to her spot behind the counter while she's at work (put back when she's let go), so her own
		// sandboxing is about the counter; and she's kept from walking off it at all, leaning or standing
		void AnchorHere(Work& a_w, RE::Actor* a_a, RE::TESObjectREFR* a_spot)
		{
			auto* sp = a_a && a_spot ? a_a->extraList.GetByType<RE::ExtraStartingPosition>() : nullptr;
			if (!sp) {
				return;
			}
			if (!a_w.anchored) {
				a_w.anchored = true;
				a_w.homePos = sp->startPosition.pos;
				a_w.homeRot = sp->startPosition.rot;
			}
			if (sp->startPosition.pos.GetDistance(a_spot->GetPosition()) > 4.0f) {
				sp->startPosition.pos = a_spot->GetPosition();
				sp->startPosition.rot = RE::NiPoint3(0.0f, 0.0f, a_spot->GetAngleZ());
			}
		}

		void Unanchor(Work& a_w, RE::Actor* a_a)
		{
			if (!a_w.anchored) {
				return;
			}
			a_w.anchored = false;
			if (auto* sp = a_a ? a_a->extraList.GetByType<RE::ExtraStartingPosition>() : nullptr) {
				sp->startPosition.pos = a_w.homePos;
				sp->startPosition.rot = a_w.homeRot;
			}
		}

		// Behind the counter, as a shopkeeper. Nobody coming to pay: leaning on the counter (a CounterLeanMarker where
		// the game's own are, 22 units off the counter's back edge: she's put at it and set leaning on it). Someone on
		// their way to pay, or at the counter: up off it and stood on her spot, ready to serve them. True: on her spot
		bool AtTheCounter(Work& a_w, RE::Actor* a_a, RE::TESObjectREFR* a_spot)
		{
			if (!a_a) {
				return false;
			}
			AnchorHere(a_w, a_a, a_spot);
			auto* leanPack = EspIds::kHandLeanPackage ? RE::TESForm::LookupByID<RE::TESPackage>(World::Ours(EspIds::kHandLeanPackage)) : nullptr;
			auto* leanBase = RE::TESForm::LookupByID<RE::TESBoundObject>(kCounterLean);
			const bool someone = Customers::ComingToCounter(a_w.shop) || a_w.serving > 0.0f;
			const bool inFurniture = a_a->AsActorState()->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal;
			if (!someone && leanBase && a_spot) {
				auto* lean = World::ByID(a_w.lean);
				if (!lean) {
					lean = World::Place(a_spot, leanBase, false);
					a_w.lean = lean ? lean->GetFormID() : 0;
					a_w.leanAt = { 1e9f, 1e9f, 1e9f };  // (new: put in place below)
				}
				if (lean) {
					const float  yaw = a_spot->GetAngleZ();
					RE::NiPoint3 at = a_spot->GetPosition();
					at.x += std::sin(yaw) * 23.0f;
					at.y += std::cos(yaw) * 23.0f;
					// Moved only when her spot has (the counter moved): judged by the spot, never by where the marker
					// says it is (its angle comes back another way round, its height as the floor has it) — moving it
					// every look threw her off it, and she went through the lean's idles again, over and over
					const float dYaw = std::remainder(yaw - a_w.leanYaw, 6.2831853f);
					if (a_w.leanAt.GetDistance(at) > 4.0f || std::fabs(dYaw) > 0.05f) {
						World::MoveRef(lean, at, yaw);
						a_w.leanAt = at;
						a_w.leanYaw = yaw;
					}
					if (a_a->extraList.GetLinkedRef(nullptr) != lean) {
						a_a->extraList.SetLinkedRef(lean, nullptr);
					}
					if (leanPack) {
						auto* proc = a_a->GetActorRuntimeData().currentProcess;
						if (proc && proc->currentPackage.package != leanPack) {
							a_a->PutCreatedPackage(leanPack, true, false, true);  // (if it'll take: it hasn't so far)
						}
					}
					// on it: put at it and set leaning (her own package won't take her there). Getting into furniture
					// is a step on to it, which SetDontMove stops (0.15.5's log: put at the marker, set on it, and
					// standing there every time after): free to move for the moment she's getting on, held once she's on
					if (!inFurniture) {
						a_w.leanFor = 0.0f;
						Ai(a_w, a_a, true);  // (getting on is the AI's doing)
					}
					if (!inFurniture && a_w.leanTry <= 0.0f) {
						a_w.leanTry = 5.0f;
						Hold(a_w, a_a, false);
						a_a->SetPosition(lean->GetPosition(), true);
						lean->ActivateRef(a_a, 0, nullptr, 0, false);
					}
					Hold(a_w, a_a, inFurniture || a_w.leanTry < 2.5f);
					// on and settled (the way in played out): her AI off, the lean she's in held
					if (inFurniture && a_w.leanFor > 3.0f) {
						Ai(a_w, a_a, false);
					}
					if (!a_w.leaning) {
						spdlog::info("Staff: {} leaning on the counter", NameOf(a_w.actor));
					}
					a_w.leaning = true;
					return true;
				}
			}
			// stood, ready: up off the lean, on her spot
			Ai(a_w, a_a, true);  // (up and serving: the AI's doing, kept from walking)
			if (a_w.leaning) {
				a_w.leaning = false;
				spdlog::info("Staff: {} up off the counter: a customer coming to pay", NameOf(a_w.actor));
				if (inFurniture) {
					a_a->NotifyAnimationGraph("IdleForceDefaultState");  // (out of the lean, now)
				}
				if (a_spot) {
					a_a->SetPosition(a_spot->GetPosition(), true);
					Face(a_a, a_spot);
				}
			}
			StandStill(a_a, true);
			Hold(a_w, a_a, true);
			return a_spot != nullptr;
		}

		// a door out of the shop's room (to the street) they're within reach of, or null
		RE::TESObjectREFR* NearDoorOut(const Shops::Shop& a_s, RE::Actor* a_a)
		{
			const auto* f = Shops::Forms(a_s.kind);
			if (!f || !a_a) {
				return nullptr;
			}
			if (auto* d = World::ByID(World::Ours(f->exitDoor)); Near(a_a, d, 140.0f)) {
				return d;
			}
			for (const auto& m : EspIds::kMoreExits) {
				if (m.shop != 255 && Shops::Forms(a_s.kind) == &EspIds::kShops[m.shop]) {
					if (auto* d = World::ByID(World::Ours(m.door)); Near(a_a, d, 140.0f)) {
						return d;
					}
				}
			}
			return nullptr;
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
			w.untilRestock = 15.0f + 10.0f * a_index;
			auto* post = PostFor(w, a_s);
			if (a_a->GetParentCell() != entry->GetParentCell()) {
				// Not in the shop (you've come in, and they live there now): already behind the counter as you arrive
				if (auto* home = World::Place(a_a, World::XMarker(), true)) {
					w.home = home->GetFormID();
				}
				a_a->MoveTo(post ? post : entry);
				Customers::RecheckLater(a_a->GetFormID());
				spdlog::info("Staff: {} is at work in {} (behind the counter)", NameOf(w.actor), a_s.name);
				if (post) {
					w.target = post->GetFormID();
					w.job = Job::AtPost;
					StandStill(a_a, true);
					Face(a_a, post);
					g_work.push_back(w);
					return;
				}
			} else {
				spdlog::info("Staff: {} is in {} already: to the counter", NameOf(w.actor), a_s.name);
			}
			if (post) {
				w.target = post->GetFormID();
				WalkTo(a_a, post);
			}
			w.job = Job::ToPost;
			g_work.push_back(w);
		}

		// one hire's work this frame; false: they're done here
		bool Update(Work& a_w, Shops::Shop& a_s, float a_dt)
		{
			auto* a = ActorOf(a_w.actor);
			if (!a || a->IsDead()) {
				return false;
			}
			if (a->IsInCombat()) {
				// (in a fight: left to it, kept on. A fight in the shop let them go, and they went home, open or not)
				static float s_said = 0.0f;
				if ((s_said += a_dt) > 10.0f) {
					s_said = 0.0f;
					spdlog::info("Staff: {} is in a fight: back to work after it", NameOf(a_w.actor));
				}
				return true;
			}
			a_w.age += a_dt;
			// What she's doing, in the log: every 3 s when it's changed (and every 30 s anyway). Her job, the package
			// running her (ours or her own), how far she is from her spot, in furniture or not, kept from walking or not
			if ((a_w.traceIn -= a_dt) <= 0.0f) {
				a_w.traceIn = 3.0f;
				static const char* kJobs[] = { "walking to her spot", "at her spot", "fetching goods", "putting goods out", "walking round",
					"looking", "roaming", "leaving" };
				auto*       proc = a->GetActorRuntimeData().currentProcess;
				const auto* pk = proc ? proc->currentPackage.package : nullptr;
				std::string pkName = "none";
				if (pk) {
					const auto  id = pk->GetFormID();
					const char* ours = id == kDoNothing ? "DoNothing (held)" :
					                   (EspIds::kHandLeanPackage && id == World::Ours(EspIds::kHandLeanPackage)) ? "our lean on the counter" :
					                   (CounterPackage() && pk == CounterPackage()) ? "our counter sandbox" : nullptr;
					pkName = ours ? std::string(ours) : fmt::format("her own {:08X}", id);
				}
				auto*       spot = PostFor(a_w, a_s);
				const float off = spot && a->GetParentCell() == spot->GetParentCell() ? a->GetPosition().GetDistance(spot->GetPosition()) : -1.0f;
				const auto  sit = a->AsActorState()->GetSitSleepState();
				const std::string t = fmt::format("{}; package {}; {} from her spot; {}{}{}{}", kJobs[static_cast<int>(a_w.job)], pkName,
					off < 0.0f ? std::string("?") : fmt::format("{:.0f}", std::round(off / 10.0f) * 10.0f),
					sit == RE::SIT_SLEEP_STATE::kNormal ? "standing" : "in furniture (leaning/sat)", a_w.leaning ? (a_w.ai == 0 ? ", meant to lean, AI off" : ", meant to lean") : "",
					a_w.serving > 0.0f ? ", serving" : "", Customers::ComingToCounter(a_w.shop) ? ", a customer coming to pay" : "");
				if (t != a_w.lastTrace || std::fmod(a_w.age, 30.0f) < 3.0f) {
					spdlog::info("Staff: {} now: {}", NameOf(a_w.actor), t);
					a_w.lastTrace = t;
				}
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
			// At work and not in the shop (the move in missed, far off; or their own plans walked them out): in again by
			// the door, and on to where they were going. Walking somewhere: told again now and then, so their own plans
			// never take over (the walk can end short of it)
			{
				const auto* f = Shops::Forms(a_s.kind);
				auto*       entry = f ? World::ByID(World::Ours(f->entry)) : nullptr;
				a_w.watch += a_dt;
				if (entry && a_w.job != Job::Leaving && a->GetParentCell() != entry->GetParentCell() && a_w.watch > 3.0f) {
					a_w.watch = 0.0f;
					spdlog::info("Staff: {} isn't in the shop: back in", NameOf(a_w.actor));
					a->MoveTo(entry);
					Customers::RecheckLater(a_w.actor);
					if (auto* t = World::ByID(a_w.target); t && a_w.job != Job::AtPost && a_w.job != Job::Looking) {
						WalkTo(a, t);
					}
				} else if ((a_w.job == Job::ToPost || a_w.job == Job::ToLook || a_w.job == Job::Leaving) && a_w.watch > 4.0f) {
					a_w.watch = 0.0f;
					if (auto* t = World::ByID(a_w.target)) {
						WalkTo(a, t);  // (a fresh way round from where they are)
					}
				} else if (a_w.job == Job::AtPost && a_w.serving > 0.0f) {
					a_w.serving -= a_dt;  // (serving: stood, facing them, held: not back on the lean till it's done)
					a_w.watch = 0.0f;
				} else if (a_w.job == Job::AtPost && (a_w.watch > 2.0f || (a_w.leaning && a_w.watch > 0.5f && Customers::ComingToCounter(a_w.shop)))) {
					a_w.watch = 0.0f;
					AtTheCounter(a_w, a, PostFor(a_w, a_s));  // (still on it: their own plans never take over)
				} else if (a_w.job == Job::Looking && a_w.watch > 2.0f) {
					a_w.watch = 0.0f;
					StandStill(a, true);  // (still held: their own plans never take over)
				} else if (a_w.job == Job::Roaming && a_w.watch > 2.0f) {
					a_w.watch = 0.0f;
					Roam(a, a_w.roamWide);  // (still about the shop: their own plans never take over)
				}
			}
			// Headed for a door out while at work: turned back at it. Between one walk and the next (or a walk the game
			// gives up on), for a moment their own plans are in charge, and their own plans are outside: a hand walked
			// out of the door now and then, and back in. Near a door to the street and not sent there: held, and told
			// again where they're going (the third time running, put there)
			if (a_w.job != Job::Leaving && (a_w.doorCheck += a_dt) > 0.25f) {
				a_w.doorCheck = 0.0f;
				auto*       out = NearDoorOut(a_s, a);
				const float d = out ? a->GetPosition().GetDistance(out->GetPosition()) : 1e9f;
				const bool  closing = d < a_w.doorD - 4.0f;  // (walking toward it: not away from it, as from where they come in)
				a_w.doorD = d;
				if (out && closing) {
					auto* t = World::ByID(a_w.target);
					if (!t || t->GetPosition().GetDistance(out->GetPosition()) > 250.0f) {
						++a_w.turnedBack;
						spdlog::info("Staff: {} was heading out of the door at work ({}): turned back", NameOf(a_w.actor), a_w.turnedBack);
						StandStill(a, true);
						if (a_w.job == Job::Roaming) {
							// (roaming took them to the door: back to the counter a while)
							if (auto* post = PostFor(a_w, a_s)) {
								a_w.target = post->GetFormID();
								t = post;
								a_w.job = Job::ToPost;
								a_w.age = 0.0f;
							}
						}
						if (t) {
							if (a_w.turnedBack >= 3) {
								PutAt(a, t);  // (again and again: put where they're going)
								a_w.turnedBack = 0;
								if (a_w.job == Job::ToPost || a_w.job == Job::ToLook) {
									a_w.age = 99.0f;  // (there: the job's own end, below)
								}
							} else if (a_w.job == Job::ToPost || a_w.job == Job::ToLook) {
								WalkTo(a, t);
							}
						}
						a_w.watch = 0.0f;
					}
				}
			}
			if (a_w.job == Job::ToPost || a_w.job == Job::ToLook || a_w.job == Job::Leaving) {
				FollowRoute(a_w, a);
			} else {
				a_w.route.clear();
			}
			auto* target = World::ByID(a_w.target);
			// A walk that's stopped getting closer: the game's walk ended short of the spot (beside a counter, a shelf),
			// and their own plans had taken over till it timed out, out of the door and back. Told again once; still
			// no closer, they're there (held still) where they stand
			if ((a_w.job == Job::ToPost || a_w.job == Job::ToLook) && target && a->GetParentCell() == target->GetParentCell()) {
				const float d = a->GetPosition().GetDistance(target->GetPosition());
				if (a_w.walkFor != target->GetFormID()) {
					a_w.walkFor = target->GetFormID();
					a_w.best = d;
					a_w.stalled = 0.0f;
					a_w.nudges = 0;
				} else if (d < a_w.best - 10.0f) {
					a_w.best = d;
					a_w.stalled = 0.0f;
				} else if ((a_w.stalled += a_dt) > 1.5f) {
					a_w.stalled = 0.0f;
					if (++a_w.nudges <= 1) {
						WalkTo(a, target);
					} else {
						spdlog::info("Staff: {} stopped {:.0f} short of where they were going: held there", NameOf(a_w.actor), d);
						a_w.age = 99.0f;  // (there: the job's own end, below)
					}
				}
			} else {
				a_w.walkFor = 0;
			}
			switch (a_w.job) {
			case Job::ToPost:
				if (!target || Near(a, target, a_w.behind && target->GetFormID() == a_w.behind ? 60.0f : 170.0f) || a_w.age > 25.0f) {
					const bool counter = a_w.behind && target && target->GetFormID() == a_w.behind;
					if (target && !Near(a, target, counter ? 25.0f : 400.0f)) {
						// (stuck, or stopped short: there now. Behind the counter, right on the spot, its middle: stopped
						// at an L's corner they stood off to one side)
						PutAt(a, target);
					}
					if (target && target->GetFormID() == a_w.behind) {
						Face(a, target);
						AtTheCounter(a_w, a, target);  // (as the game's shopkeepers are: leaning on it)
					} else {
						StandStill(a, true);
					}
					a_w.job = Job::AtPost;
					a_w.age = 0.0f;
					if (auto* hc = HiredCounter(a_s); hc && target) {
						spdlog::info("Staff: {} at her spot behind the Hired Counter ({:.0f} from its middle; she's {:.0f} from the spot)",
							NameOf(a_w.actor), target->GetPosition().GetDistance(hc->GetPosition()), a->GetPosition().GetDistance(target->GetPosition()));
					}
				}
				break;
			case Job::AtPost:
				a_w.untilRestock -= a_dt;
				// (hands don't stock: what's put out is yours to put out)
				a_w.leanTry -= a_dt;
				a_w.leanFor += a_dt;
				// Stays behind the counter, the whole time: no roaming. Off the spot (a nudge, her own plans, a customer
				// in the way): put back on it, facing the shop
				if ((a_w.roamCheck += a_dt) > 1.0f) {
					a_w.roamCheck = 0.0f;
					if (auto* post = PostFor(a_w, a_s); post && a->GetParentCell() == post->GetParentCell() &&
														a->GetPosition().GetDistance(post->GetPosition()) > 120.0f) {
						spdlog::info("Staff: {} was {:.0f} off her spot behind the counter: back on it", NameOf(a_w.actor),
							a->GetPosition().GetDistance(post->GetPosition()));
						PutAt(a, post);
						Face(a, post);
						AtTheCounter(a_w, a, post);
					}
				}
				break;
			case Job::Roaming:
				if (a_w.age > a_w.roamFor || (a_w.roamWide && Customers::InShop() > 0 && a_w.age > 3.0f)) {
					// back to the counter a while
					if (auto* post = PostFor(a_w, a_s)) {
						a_w.target = post->GetFormID();
						WalkTo(a, post);
					}
					a_w.job = Job::ToPost;
					a_w.age = 0.0f;
				}
				break;
			case Job::ToLook:
				if (!target || Near(a, target, 150.0f) || a_w.age > 20.0f) {
					StandStill(a, true);
					if (target) {
						Call(a, "SetAngle", 0.0f, 0.0f, World::Yaw(a->GetPosition(), target->GetPosition()) * 57.29578f);
					}
					a_w.job = Job::Looking;
					a_w.age = 0.0f;
				}
				break;
			case Job::Looking:
				if (a_w.age > 5.0f) {
					if (auto* post = PostFor(a_w, a_s)) {
						a_w.target = post->GetFormID();
						WalkTo(a, post);
					}
					a_w.job = Job::ToPost;
					a_w.age = 0.0f;
				}
				break;
			case Job::Leaving:
				if (!target || Near(a, target, 120.0f) || a_w.age > 20.0f) {
					OpenDoorAwhile(a_s);
					return false;  // (out: back to their own life till it opens)
				}
				break;
			case Job::ToStorage:
				if (!target || Near(a, target, 170.0f) || a_w.age > 25.0f) {
					auto* shelf = Display::kLayout ? EmptiestShelf(a_s) : Goods::GapToFill(a_s, nullptr);
					if (!shelf) {
						a_w.job = Job::ToPost;
						break;
					}
					a_w.target = shelf->GetFormID();
					a_w.job = Job::ToShelf;
					a_w.age = 0.0f;
					WalkTo(a, shelf);
				}
				break;
			case Job::ToShelf:
				if (!target || Near(a, target, 170.0f) || a_w.age > 25.0f) {
					const int n = Display::kLayout ? Carry(a_s, World::ByID(a_w.from), target, 12) : Goods::FillGaps(a_s, 6);
					if (n > 0) {
						Shops::AddLog(a_s, fmt::format("{} put {} thing{} out {}", NameOf(a_w.actor), n, n == 1 ? "" : "s",
							Display::kLayout ? "on the shelves" : "where things sold"), 0);
					}
					if (auto* post = PostFor(a_w, a_s)) {
						a_w.target = post->GetFormID();
						WalkTo(a, post);
					}
					a_w.job = Job::ToPost;
					a_w.age = 0.0f;
				}
				break;
			}
			return true;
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
					Shops::AddLog(s, fmt::format("{} opened up", NameOf(s.hires.front().actor)), 0);
				} else if (!in && s.state.open) {
					Shops::SetOpen(s, false);
					Shops::AddLog(s, fmt::format("{} shut up shop for the night", NameOf(s.hires.front().actor)), 0);
				}
				// the wages, from the till; two days unpaid and they're gone
				const int today = Day(now);
				for (auto it = s.hires.begin(); it != s.hires.end();) {
					if (it->lastPaidDay < 0) {
						it->lastPaidDay = today;
					}
					bool quit = false;
					while (it->lastPaidDay < today && !quit) {
						++it->lastPaidDay;
						if (s.till >= it->wage) {
							s.till -= it->wage;
							it->unpaid = 0;
							Shops::AddLog(s, fmt::format("{}'s wage", NameOf(it->actor)), -it->wage);
						} else {
							++it->unpaid;
							Shops::AddLog(s, fmt::format("{} went unpaid (the till was short)", NameOf(it->actor)), 0);
							quit = it->unpaid >= 2;
						}
					}
					if (quit) {
						World::Notify(fmt::format("{} quit {}: two days without pay", NameOf(it->actor), s.name));
						Shops::AddLog(s, fmt::format("{} quit, unpaid", NameOf(it->actor)), 0);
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
				s.state.staff = static_cast<int>(s.hires.size());
			}
		}
	}

	bool ReadyForHand(const Shops::Shop& a_shop, std::string& a_why)
	{
		if (sim::IsStall(a_shop.kind)) {
			return true;
		}
		if (!HiredCounter(a_shop)) {
			a_why = "A hand needs a Hired Counter to stand behind: put one in the shop first (the workshop bar's Counters).";
			return false;
		}
		if (!a_shop.counterRoom) {
			a_why = "There's no room behind the Hired Counter for a hand to stand: clear the space behind it (go in, and it's "
			        "looked at again).";
			return false;
		}
		return true;
	}

	int WageFor(const RE::Actor* a_actor)
	{
		const int level = a_actor ? a_actor->GetLevel() : 1;
		return std::clamp(10 + level / 2, 10, 50);
	}

	std::string NameOf(RE::FormID a_actor)
	{
		auto*       a = ActorOf(a_actor);
		const char* n = a ? a->GetDisplayFullName() : nullptr;
		return n && *n ? n : "Your hand";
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

	std::vector<Candidate> Candidates(const Shops::Shop& a_shop)
	{
		std::vector<Candidate> out;
		auto*                  player = RE::PlayerCharacter::GetSingleton();
		auto*                  pl = RE::ProcessLists::GetSingleton();
		if (!player || !pl || static_cast<int>(a_shop.hires.size()) >= kMaxHires) {
			return out;
		}
		std::vector<std::pair<float, RE::Actor*>> close;
		for (auto& h : pl->highActorHandles) {
			auto  ptr = h.get();
			auto* a = ptr.get();
			if (!a || a->IsPlayerRef() || a->IsDead() || a->IsChild() || a->IsPlayerTeammate() || a->IsCommandedActor() || a->IsInCombat() ||
				a->IsGuard() || a->IsDisabled() || a->IsHostileToActor(player) || IsHired(a) || Customers::IsCustomer(a) || Customers::BusyWithQuest(a) ||
				Workshop::IsMannequin(a)) {
				continue;
			}
			auto* race = a->GetRace();
			if (!race || !race->HasKeywordString("ActorTypeNPC")) {
				continue;
			}
			const float d = a->GetPosition().GetDistance(player->GetPosition());
			if (a->GetParentCell() == player->GetParentCell() || d < 2500.0f) {
				close.push_back({ d, a });
			}
		}
		std::sort(close.begin(), close.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
		for (const auto& [d, a] : close) {
			if (out.size() >= 8) {
				break;
			}
			const char* n = a->GetDisplayFullName();
			out.push_back({ a->GetFormID(), n && *n ? n : "Someone", WageFor(a) });
		}
		return out;
	}

	bool Hire(Shops::Shop& a_shop, RE::FormID a_actor, std::string& a_why)
	{
		auto* a = ActorOf(a_actor);
		if (!a) {
			a_why = "They're not here";
			return false;
		}
		if (static_cast<int>(a_shop.hires.size()) >= kMaxHires) {
			a_why = "A shop has one hand: let the one you have go first";
			return false;
		}
		if (IsHired(a)) {
			a_why = "They already work for you";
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
		Shops::AddLog(a_shop, fmt::format("Took on {} at {} gold a day", NameOf(a_actor), h.wage), 0);
		World::Notify(fmt::format("{} works for {} now ({} gold a day)", NameOf(a_actor), a_shop.name, h.wage));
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
			Shops::AddLog(a_shop, fmt::format("Let {} go", NameOf(a_actor)), 0);
		}
		a_shop.state.staff = static_cast<int>(a_shop.hires.size());
	}

	void Forget() { g_work.clear(); }

	void ToCounter(int a_shopId, bool a_hurry)
	{
		auto* s = Shops::ById(a_shopId);
		if (!s) {
			return;
		}
		for (auto& w : g_work) {
			if (w.shop != a_shopId || w.index != 0 || w.job == Job::AtPost || w.job == Job::Leaving) {
				continue;
			}
			auto* a = RE::TESForm::LookupByID<RE::Actor>(w.actor);
			auto* post = PostFor(w, *s);
			if (!a || !post) {
				continue;
			}
			if (a_hurry) {
				// a customer kept waiting at the counter: there now (sat down, stuck, or the long way round)
				PutAt(a, post);
				Face(a, post);
				AtTheCounter(w, a, post);
				w.target = post->GetFormID();
				w.route.clear();
				w.job = Job::AtPost;
				w.age = 0.0f;
				w.untilRoam = 30.0f + static_cast<float>(g_rng() % 30);
				spdlog::info("Staff: {} put at the counter: a customer waiting to pay", NameOf(w.actor));
				continue;
			}
			if (w.job == Job::ToPost && w.target == post->GetFormID()) {
				continue;  // (on the way)
			}
			w.target = post->GetFormID();
			w.job = Job::ToPost;
			w.age = 0.0f;
			w.untilWander = 30.0f;
			StandStill(a, false);  // (up out of any chair: off the roam)
			WalkTo(a, post);
			spdlog::info("Staff: {} back to the counter: a customer to pay", NameOf(w.actor));
		}
	}

	RE::Actor* Serve(int a_shopId, RE::Actor* a_customer)
	{
		for (auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.job == Job::AtPost && a_customer) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(w.actor)) {
					// up off the lean (held standing: no gesture plays in furniture), turned to them
					w.serving = 8.0f;
					StandStill(a, true);
					Call(a, "SetAngle", 0.0f, 0.0f, World::Yaw(a->GetPosition(), a_customer->GetPosition()) * 57.29578f);
					return a;
				}
			}
		}
		return nullptr;
	}

	void HandOver(int a_shopId)
	{
		for (auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.job == Job::AtPost) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(w.actor)) {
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
		return BehindCounter(a_counter, f ? World::ByID(World::Ours(f->entry)) : nullptr, a_at, yaw);
	}

	RE::Actor* HandAtCounter(int a_shopId)
	{
		for (const auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0 && w.job == Job::AtPost) {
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
			if (w.shop != a_shopId || w.index != 0 || w.job == Job::Leaving) {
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
		return Call(a_a, "Say", topic, static_cast<RE::Actor*>(nullptr), false);
	}

	bool AtCounter(int a_shopId)
	{
		bool any = false;
		for (const auto& w : g_work) {
			if (w.shop == a_shopId && w.index == 0) {
				any = true;
				if (w.job == Job::AtPost) {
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
			Shops::AddLog(a_shop, fmt::format("Your hands put {} thing{} out on the shelves", moved, moved == 1 ? "" : "s"), 0);
		}
	}

	void Tick(float a_dt)
	{
		Perf::Timed t("hired hands (each frame)");
		g_clock += a_dt;
		if (g_clock >= 5.0f) {
			g_clock = 0.0f;
			Books();
			// one hand a shop now: a second, hired before, let go (with a word)
			for (auto& s : Shops::All()) {
				while (static_cast<int>(s.hires.size()) > kMaxHires) {
					const RE::FormID gone = s.hires.back().actor;
					World::Notify(fmt::format("{} no longer works at {}: a shop has one hand now", NameOf(gone), s.name));
					LetGo(s, gone);
				}
			}
		}
		// at work: while you're in the shop, it's open and it's their hours
		auto* cur = Shops::Current();
		// (there all the time, open or shut: only a packed shop or a stall has no hand standing in it)
		const bool working = cur && !sim::IsStall(cur->kind) && !cur->packed;
		// room behind the Hired Counter: looked at while you're in (a hand can be hired from anywhere after)
		static float s_room = 0.0f;
		if (cur && !sim::IsStall(cur->kind) && (s_room += a_dt) > 2.0f) {
			s_room = 0.0f;
			auto*        hc = HiredCounter(*cur);
			const auto*  f = Shops::Forms(cur->kind);
			RE::NiPoint3 at;
			float        yaw = 0.0f;
			if (!hc) {
				cur->counterRoom = false;
			} else if (hc->Get3D()) {
				cur->counterRoom = BehindCounter(hc, f ? World::ByID(World::Ours(f->entry)) : nullptr, at, yaw);
			}
		}
		for (auto w = g_work.begin(); w != g_work.end();) {
			const bool hired = cur && w->shop == cur->id &&
			                   std::any_of(cur->hires.begin(), cur->hires.end(), [&](const auto& h) { return h.actor == w->actor; });
			if (hired && !working && w->job != Job::Leaving) {
				// shut: out of the door they go (and back in when it opens)
				const auto* f = Shops::Forms(cur->kind);
				auto*       entry = f ? World::ByID(World::Ours(f->entry)) : nullptr;
				if (auto* a = ActorOf(w->actor); a && entry) {
					StandStill(a, false);
					w->target = entry->GetFormID();
					w->job = Job::Leaving;
					w->age = 0.0f;
					WalkTo(a, entry);
				}
			} else if (hired && working && w->job == Job::Leaving) {
				if (auto* a = ActorOf(w->actor)) {
					if (auto* post = PostFor(*w, *cur)) {
						w->target = post->GetFormID();
						WalkTo(a, post);
					}
					w->job = Job::ToPost;
					w->age = 0.0f;
				}
			}
			const bool keep = hired && (working || w->job == Job::Leaving);
			if (!keep || !Update(*w, *cur, a_dt)) {
				Release(*w, !cur ? "you're out of the shop" : !hired ? "not hired here" : !working ? "the shop's packed" :
				            w->job == Job::Leaving ? "out of the door" : "gone (dead, or not in the game)");
				w = g_work.erase(w);
			} else {
				++w;
			}
		}
		{
			// (in the log: when your hand's working here, and when not, and why)
			static int s_was = -1;
			const int  now = !cur || cur->hires.empty() ? -1 : working ? 1 : 0;
			if (now != s_was && now >= 0) {
				spdlog::info("Staff: {} {}", cur->name,
					working ? "has your hand at work (open or shut)" :
					cur->packed ? "is packed: your hand's off" :
					sim::IsStall(cur->kind) ? "is a stall: your hand serves while you're away" :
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
					spdlog::info("Staff: {:08X} can't come in to work: {}", id, !a ? "not found" : a->IsDead() ? "dead" : "fighting");
				}
			}
		}
	}
}
