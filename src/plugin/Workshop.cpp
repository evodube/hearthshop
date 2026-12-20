// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Workshop.h"

#include "Config.h"
#include "Display.h"
#include "EspIds.h"
#include "Goods.h"
#include "Icons.h"
#include "Ledger.h"
#include "Overlay.h"
#include "Placement.h"
#include "Shops.h"
#include "World.h"

namespace Workshop
{
	namespace
	{
		constexpr RE::FormID kMannequin = 0x00089A85;  // Skyrim.esm: PlayerHouseMannequin

		View g_v;
		bool g_wasPlacing = false;
		bool g_controlsOff = false;
		bool g_fromBar = false;
		float g_handAt = 0.0f;   // (when something can next be put in your hand from the picked card)
		float g_clock = 0.0f;  // the piece being placed was taken out of the bar (put down: another comes out? no: back to the bar)

		void Sound(const char* a_s) { RE::PlaySound(a_s); }

		// while the bar is up the clicks, the wheel and the activate key are its own (no swinging, no opening shelves)
		void Controls(bool a_off)
		{
			auto* cm = RE::ControlMap::GetSingleton();
			if (!cm) {
				return;
			}
			using F = RE::ControlMap::UEFlag;
			if (a_off) {
				cm->ToggleControls(F::kFighting, false, false);
				cm->ToggleControls(F::kActivate, false, false);
				cm->ToggleControls(F::kWheelZoom, false, false);
			} else if (g_controlsOff) {
				cm->ToggleControls(F::kFighting, true, false);
				cm->ToggleControls(F::kActivate, true, false);
				cm->ToggleControls(F::kWheelZoom, true, false);
			}
			g_controlsOff = a_off;
		}

		// a group's pieces, as offered where you are: outside, in the yard, not the Staff only group, the Shop Chest
		// or the Hired Counter (none of them any use out there)
		std::vector<int> Offered(int a_cat)
		{
			auto all = Placement::InCategory(a_cat);
			bool outside = false;
			if (!Shops::Furnishing(&outside) || !outside) {
				return all;
			}
			if (a_cat == static_cast<int>(EspIds::Cat::Staff)) {
				return {};
			}
			std::erase_if(all, [](int i) {
				const std::string_view n = EspIds::kCatalog[i].name ? EspIds::kCatalog[i].name : "";
				return n == "Shop Chest" || n == "Hired Counter";
			});
			return all;
		}

		void Groups()
		{
			g_v.groups.clear();
			if (auto* s = Shops::Current(); s && !Goods::InStorage(*s).empty()) {
				g_v.groups.push_back(kGoods);
			}
			for (int c = 0; c < static_cast<int>(EspIds::Cat::Count); ++c) {
				if (!Offered(c).empty()) {
					g_v.groups.push_back(c);
				}
			}
			g_v.group = std::clamp(g_v.group, 0, (std::max)(0, static_cast<int>(g_v.groups.size()) - 1));
		}

		bool InGoods() { return g_v.group < static_cast<int>(g_v.groups.size()) && g_v.groups[g_v.group] == kGoods; }

		// a catalog group whose pieces come in subgroups (Decor: Rugs, Wall Hangers)
		bool HasSubs(int a_cat)
		{
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && static_cast<int>(e.cat) == a_cat && e.sub && *e.sub) {
					return true;
				}
			}
			return false;
		}
		bool Subbed() { return InGoods() || (g_v.group < static_cast<int>(g_v.groups.size()) && HasSubs(g_v.groups[g_v.group])); }

		// how many cards there are where you are now
		int Count()
		{
			if (g_v.level == 0) {
				return static_cast<int>(g_v.groups.size());
			}
			if (Subbed() && g_v.level == 1) {
				return static_cast<int>(g_v.kinds.size());
			}
			return static_cast<int>(InGoods() ? g_v.goods.size() : g_v.pieces.size());
		}
		int& Index() { return g_v.level == 0 ? g_v.group : (Subbed() && g_v.level == 1 ? g_v.kind : g_v.piece); }

		// the cards are things to place (a group's pieces, or those of a subgroup): the picked one is in your hand
		bool Holding() { return (g_v.level == 1 && !Subbed()) || (g_v.level == 2 && Subbed()); }

		void Pieces()
		{
			g_v.pieces.clear();
			g_v.goods.clear();
			g_v.kinds.clear();
			g_v.kindCounts.clear();
			g_v.kindPics.clear();
			if (g_v.group < static_cast<int>(g_v.groups.size())) {
				if (InGoods()) {
					// the kinds of thing in storage (weapons, armour, clothes...), and the things of the kind picked
					const auto all = Shops::Current() ? Goods::InStorage(*Shops::Current()) : std::vector<Goods::Kind>{};
					for (const auto& k : all) {
						const int c = static_cast<int>(Shops::CatOf(k.item));
						auto      it = std::find(g_v.kinds.begin(), g_v.kinds.end(), c);
						if (it == g_v.kinds.end()) {
							g_v.kinds.push_back(c);
							g_v.kindCounts.push_back(k.count);
							g_v.kindPics.push_back(k.item);
						} else {
							g_v.kindCounts[it - g_v.kinds.begin()] += k.count;
						}
					}
					// (in the game's order of kinds)
					std::vector<std::size_t> order(g_v.kinds.size());
					for (std::size_t i = 0; i < order.size(); ++i) {
						order[i] = i;
					}
					std::sort(order.begin(), order.end(), [](std::size_t a, std::size_t b) { return g_v.kinds[a] < g_v.kinds[b]; });
					auto k0 = g_v.kinds;
					auto c0 = g_v.kindCounts;
					auto p0 = g_v.kindPics;
					for (std::size_t i = 0; i < order.size(); ++i) {
						g_v.kinds[i] = k0[order[i]];
						g_v.kindCounts[i] = c0[order[i]];
						g_v.kindPics[i] = p0[order[i]];
					}
					g_v.kind = std::clamp(g_v.kind, 0, (std::max)(0, static_cast<int>(g_v.kinds.size()) - 1));
					if (g_v.level == 2 && g_v.kind < static_cast<int>(g_v.kinds.size())) {
						for (const auto& k : all) {
							if (static_cast<int>(Shops::CatOf(k.item)) == g_v.kinds[g_v.kind]) {
								g_v.goods.push_back({ k.item, k.count });
							}
						}
					}
				} else if (HasSubs(g_v.groups[g_v.group])) {
					// its subgroups (in the catalog's order), and the pieces of the one picked
					g_v.subNames.clear();
					const auto all = Offered(g_v.groups[g_v.group]);
					for (const int i : all) {
						const std::string sn = EspIds::kCatalog[i].sub ? EspIds::kCatalog[i].sub : "";
						auto              it = std::find(g_v.subNames.begin(), g_v.subNames.end(), sn);
						if (it == g_v.subNames.end()) {
							g_v.kinds.push_back(static_cast<int>(g_v.subNames.size()));
							g_v.subNames.push_back(sn);
							g_v.kindCounts.push_back(1);
							g_v.kindPics.push_back(Placement::CatalogBase(i));
						} else {
							++g_v.kindCounts[it - g_v.subNames.begin()];
						}
					}
					g_v.kind = std::clamp(g_v.kind, 0, (std::max)(0, static_cast<int>(g_v.kinds.size()) - 1));
					if (g_v.level == 2 && g_v.kind < static_cast<int>(g_v.subNames.size())) {
						for (const int i : all) {
							if (g_v.subNames[g_v.kind] == (EspIds::kCatalog[i].sub ? EspIds::kCatalog[i].sub : "")) {
								g_v.pieces.push_back(i);
							}
						}
					}
				} else {
					g_v.pieces = Offered(g_v.groups[g_v.group]);
				}
			}
			g_v.subbed = Subbed();
			if (g_v.level == 2 && (InGoods() ? g_v.goods.empty() : g_v.pieces.empty())) {
				g_v.level = 1;  // (that kind's all put out)
			}
			if (g_v.level >= 1 && Subbed() && g_v.kinds.empty()) {
				g_v.level = 0;
			}
			const int n = static_cast<int>(InGoods() ? g_v.goods.size() : g_v.pieces.size());
			g_v.piece = std::clamp(g_v.piece, 0, (std::max)(0, n - 1));
		}

		bool Owned(const RE::TESObjectREFR* a_r)
		{
			auto*        s = Shops::Furnishing();
			Shops::Shop* gs = nullptr;
			return s && a_r &&
			       (std::find(s->furniture.begin(), s->furniture.end(), a_r->GetFormID()) != s->furniture.end() ||
					   std::find(s->yard.begin(), s->yard.end(), a_r->GetFormID()) != s->yard.end() || (Goods::IsGood(a_r, &gs) && gs == s));
		}

		// the piece of yours you're looking at: under the crosshair, or (if the game isn't picking anything with
		// activation off) along your line of sight
		RE::FormID Aimed()
		{
			RE::TESObjectREFR* r = nullptr;
			if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
				r = pick->GetActiveTarget().get().get();
			}
			if (!r) {
				RE::NiPoint3 cp, cd;
				World::Hit   h;
				if (World::Camera(cp, cd) && World::Ray(cp, cp + cd * 700.0f, h, RE::PlayerCharacter::GetSingleton())) {
					r = h.ref;
				}
			}
			RE::FormID shelf = 0;
			if (r && Display::IsCopy(r, &shelf)) {
				r = World::ByID(shelf);  // a copy on a shelf: the shelf
			}
			return Owned(r) ? r->GetFormID() : 0;  // (a piece of furniture, or a good put out)
		}

		// a Papyrus function on the actor: one of the game's ("Actor"), or one of a script on it (by its name)
		template <class... Args>
		bool Call(RE::Actor* a_actor, const char* a_class, const char* a_fn, Args... a_args)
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
			return vm->DispatchMethodCall2(handle, a_class, a_fn, args, none);
		}

		// a_quiet: put in your hand on its own (moving along the cards, or after one's put down), with no sound of its
		// own: the move's focus sound was a second one a moment later, each time
		void TakeOut(bool a_quiet = false)
		{
			if (InGoods()) {
				if (g_v.piece < static_cast<int>(g_v.goods.size()) && Placement::PlaceGood(g_v.goods[g_v.piece].first)) {
					g_fromBar = true;
					if (!a_quiet) {
						Sound("UIMenuOK");
					}
				}
				return;
			}
			if (g_v.piece >= static_cast<int>(g_v.pieces.size())) {
				return;
			}
			if (Placement::PlaceNew(g_v.pieces[g_v.piece])) {
				g_fromBar = true;
				if (!a_quiet) {
					Sound("UIMenuOK");
				}
			}
		}
	}

	namespace
	{
		void OpenOrTakeOut()
		{
			if (g_v.level == 0) {
				if (!g_v.groups.empty()) {
					g_v.level = 1;
					g_v.piece = 0;
					g_v.kind = 0;
					Pieces();
					Sound("UIMenuOK");
				}
			} else if (g_v.level == 1 && Subbed()) {
				if (!g_v.kinds.empty()) {
					g_v.level = 2;  // into a kind of thing
					g_v.piece = 0;
					Pieces();
					Sound("UIMenuOK");
				}
			} else {
				TakeOut();
			}
		}

		void Back()
		{
			if (g_v.level > 0) {
				--g_v.level;
				Pieces();
				Sound("UIMenuCancel");
			}
		}
	}

	bool        IsOpen() { return g_v.open; }
	const View& Get() { return g_v; }

	void Open()
	{
		if (g_v.open) {
			return;
		}
		std::string why;
		if (!Placement::CanFurnish(&why)) {
			World::Notify(why);
			return;
		}
		g_v.open = true;
		g_v.level = 0;
		g_v.target = 0;
		g_v.confirmRemove = false;
		Groups();
		Controls(true);
		Overlay::SetHud(true);
		Sound("UIMenuOpen");
	}

	void Close()
	{
		if (!g_v.open) {
			return;
		}
		g_v.open = false;
		if (Placement::Active()) {
			Placement::Cancel();
		}
		Controls(false);
		Overlay::SetHud(false);
		Sound("UIMenuCancel");
	}

	void Toggle() { g_v.open ? Close() : Open(); }

	// a piece with an inventory (a chest, a barrel, a mannequin): your activate key opens it, never picks it up
	bool HasInventory(const RE::TESObjectREFR* a_ref)
	{
		auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!base) {
			return false;
		}
		if (a_ref->As<RE::Actor>()) {
			return true;  // (a mannequin)
		}
		const char* n = base->GetName();
		return base->Is(RE::FormType::Container) && n && *n;  // (the ones that open: shelves, cases, counters have none)
	}

	bool OnKey(int a_scan)
	{
		if (!g_v.open) {
			return false;
		}
		const auto& c = Config::Get();
		if (c.workshopKey > 0 && a_scan == c.workshopKey) {
			Close();
			return true;
		}
		if (Placement::Active()) {
			// in your hand from the bar: left and right pick another (it's swapped in your hand); the rest as ever
			if (g_fromBar && Holding() && (a_scan == c.barLeftKey || a_scan == c.barRightKey) && a_scan > 0) {
				const int d = a_scan == c.barRightKey ? 1 : -1;
				int&      i = Index();
				if (i + d >= 0 && i + d < Count()) {
					i += d;
					Placement::Cancel();
					g_fromBar = false;
					g_handAt = 0.0f;
					Sound("UIMenuFocus");
				}
				return true;
			}
			return false;  // turning, raising, cancelling it: as ever
		}
		auto*     cm = RE::ControlMap::GetSingleton();
		const int pickUp = c.barPickUpKey > 0 ? c.barPickUpKey :
		                   cm                 ? static_cast<int>(cm->GetMappedKey("Activate", RE::INPUT_DEVICE::kKeyboard)) :
		                                        0x12;
		auto is = [&](int a_k) { return a_k > 0 && a_scan == a_k; };
		if (is(c.barLeftKey) || is(c.barRightKey)) {
			const int d = is(c.barRightKey) ? 1 : -1;
			int&      i = Index();
			const int n = Count();
			if (n > 0 && i + d >= 0 && i + d < n) {
				i += d;
				Sound("UIMenuFocus");
			}
			return true;
		}
		if (is(c.barDressKey) && g_v.target && g_v.mannequin) {
			Dress(World::ByID(g_v.target));
			return true;
		}
		if (is(c.barPoseKey) && g_v.target && g_v.mannequin && CanPose()) {
			Pose(World::ByID(g_v.target));
			return true;
		}
		if (is(c.barOpenKey) || is(c.barDressKey) || a_scan == 0x9C) {  // (Enter, away from a mannequin: as open)
			OpenOrTakeOut();
			return true;
		}
		if (is(c.barBackKey) || a_scan == 0x0E) {  // (Backspace always)
			Back();
			return true;
		}
		if (is(c.barRemoveKey)) {  // put the piece you're looking at away (twice)
			if (g_v.target) {
				if (Shops::Shop* gs = nullptr; Goods::IsGood(World::ByID(g_v.target), &gs) && gs) {
					Goods::PutAway(*gs, g_v.target);  // (a good: straight back into storage)
					g_v.target = 0;
					g_v.confirmRemove = false;
					Groups();
					if (g_v.level >= 1) {
						Pieces();
					}
					Sound("UIMenuCancel");
				} else if (g_v.confirmRemove) {
					// (as the ledger's Remove does: after the key's handled, not in the middle of the game's input)
					SKSE::GetTaskInterface()->AddTask([id = g_v.target] { Placement::RemovePiece(id); });
					g_v.target = 0;
					g_v.confirmRemove = false;
					Sound("UIMenuCancel");
				} else {
					g_v.confirmRemove = true;
				}
			}
			return true;
		}
		if (pickUp > 0 && a_scan == pickUp && g_v.target) {
			if (Placement::MovePiece(g_v.target)) {  // picked up: put it down where it goes
				g_fromBar = true;
				Sound("UIMenuOK");
			}
			return true;
		}
		return false;
	}

	bool OnMouse(int a_button)
	{
		if (g_v.open && Placement::Active() && g_fromBar && Holding() && a_button == 1) {
			Placement::Cancel();  // (right-click with a card's thing in hand: put it back, and back a step)
			g_fromBar = false;
			Back();
			return true;
		}
		if (!g_v.open || Placement::Active()) {
			return false;  // (placing: click puts it down)
		}
		if (a_button == 0) {
			OpenOrTakeOut();
			return true;
		}
		if (a_button == 1) {
			if (g_v.level > 0) {
				Back();
			} else {
				Close();
			}
			return true;
		}
		return a_button == 2;
	}

	void Tick(float a_dt)
	{
		if (!g_v.open) {
			return;
		}
		if (!Shops::Furnishing() || Ledger::IsOpen()) {
			Close();  // out of the shop (or its yard), or the ledger's up
			return;
		}
		const bool placing = Placement::Active();
		if (g_wasPlacing && !placing) {
			g_fromBar = false;  // put down, or put back: the bar again, as it was
			g_handAt = 0.0f;    // (and the next one in your hand straight away)
			const int was = g_v.group < static_cast<int>(g_v.groups.size()) ? g_v.groups[g_v.group] : 0;
			Groups();
			const auto it = std::find(g_v.groups.begin(), g_v.groups.end(), was);
			if (it == g_v.groups.end()) {
				g_v.level = 0;  // (the last of the goods put out)
			} else {
				g_v.group = static_cast<int>(it - g_v.groups.begin());
			}
			if (g_v.level >= 1) {
				Pieces();
			}
		}
		g_wasPlacing = placing;
		g_clock += a_dt;
		// the picked card's thing in your hand (again, once one's put down), as Fallout 4's workshop
		if (!placing && Holding() && g_clock >= g_handAt) {
			g_handAt = g_clock + 1.0f;  // (if it can't be had: not every frame)
			TakeOut(true);
		}
		Icons::Prepare();      // (the cards' pictures: their models, one a frame)
		Controls(true);        // (placing gives them back when it's done)
		Overlay::SetHud(true);
		if (!placing) {
			const RE::FormID t = Aimed();
			if (t != g_v.target) {
				g_v.target = t;
				g_v.confirmRemove = false;
				g_v.mannequin = IsMannequin(World::ByID(t));
			}
		}
	}

	// ---- mannequins
	bool IsMannequin(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		return base && base->GetFormID() == kMannequin;
	}

	void Dress(RE::TESObjectREFR* a_m)
	{
		auto* a = a_m ? a_m->As<RE::Actor>() : nullptr;
		if (!a || !IsMannequin(a)) {
			return;
		}
		if (g_v.open) {
			Close();  // (the bar's controls back while you're in its inventory)
		}
		Anchor(a);
		Call(a, "Actor", "OpenInventory", true);
	}

	// Living Mannequins' pose patch: its pose faction (local 0x808 in LivingMannequins.esp, a light plugin) is
	// loaded. Found by its file and local ID rather than CommonLib's lookup, which doesn't follow Backported ESL
	// Support's numbering on 1.5.97 (as with our own forms, World::Ours).
	namespace
	{
		RE::TESFaction* g_poseFaction = nullptr;
	}

	bool CanPose()
	{
		static std::optional<bool> s_can;
		if (!s_can) {
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return false;
			}
			s_can = false;
			for (auto* f : dh->GetFormArray<RE::TESFaction>()) {
				auto* file = f ? f->GetFile(0) : nullptr;
				if (file && (f->GetFormID() & 0xFFF) == 0x808 &&
					_stricmp(std::string(file->GetFilename()).c_str(), "LivingMannequins.esp") == 0) {
					s_can = true;
					g_poseFaction = f;
					break;
				}
			}
			spdlog::info("Living Mannequins' pose patch: {}", *s_can ? "found (the bar can pose mannequins)" : "not installed");
		}
		return *s_can;
	}

	void PoseTick(float a_dt)
	{
		static float                   s_look = 0.0f;
		static std::vector<RE::FormID> s_loaded;  // (the mannequins about, looked for every second)
		static RE::TESFaction*         s_mirror = nullptr;
		if (!CanPose() || !g_poseFaction) {
			return;
		}
		if (!s_mirror) {
			s_mirror = RE::TESForm::LookupByID<RE::TESFaction>(kPoseMirror);
			if (!s_mirror) {
				return;
			}
		}
		if ((s_look -= a_dt) <= 0.0f) {
			s_look = 1.0f;
			s_loaded.clear();
			if (auto* pl = RE::ProcessLists::GetSingleton()) {
				for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles, &pl->middleLowActorHandles, &pl->lowActorHandles }) {
					for (auto& h : *list) {
						auto a = h.get();
						if (a && a->IsInFaction(g_poseFaction)) {
							s_loaded.push_back(a->GetFormID());
						}
					}
				}
			}
			for (const auto& s : Shops::All()) {
				for (const auto id : s.furniture) {
					if (auto* r = World::ByID(id); IsMannequin(r) && std::find(s_loaded.begin(), s_loaded.end(), id) == s_loaded.end()) {
						s_loaded.push_back(id);  // (yours: AI off, frozen, maybe in no process list)
					}
				}
			}
		}
		// (every frame: a pose chosen is played a moment after its rank is set; the copy has to be there by then)
		for (const auto id : s_loaded) {
			auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
			if (!a || !a->Is3DLoaded()) {
				continue;
			}
			const int want = a->IsInFaction(g_poseFaction) ? a->GetFactionRank(g_poseFaction, false) : -1;
			const int have = a->IsInFaction(s_mirror) ? a->GetFactionRank(s_mirror, false) : -1;
			if (want == have) {
				continue;
			}
			if (have >= 0) {
				a->RemoveFromFaction(s_mirror);
			}
			if (want >= 0) {
				a->AddToFaction(s_mirror, static_cast<std::int8_t>(want));
			}
		}
	}

	void Anchor(RE::TESObjectREFR* a_m)
	{
		auto* a = a_m ? a_m->As<RE::Actor>() : nullptr;
		if (!a || !IsMannequin(a)) {
			return;
		}
		auto* x = a->extraList.GetByType<RE::ExtraStartingPosition>();
		if (!x) {
			x = RE::BSExtraData::Create<RE::ExtraStartingPosition>();
			if (!x) {
				return;
			}
			x->location = nullptr;
			a->extraList.Add(x);
		}
		x->startPosition.pos = a->GetPosition();
		x->startPosition.rot = a->GetAngle();
		// and linked to a heading marker on its spot, as the game's own are (their script puts them back on it)
		auto* heading = RE::TESForm::LookupByID<RE::TESBoundObject>(0x00000034);  // Skyrim.esm: XMarkerHeading
		auto* linked = a->extraList.GetLinkedRef(nullptr);
		if (heading && (!linked || linked->GetBaseObject() != heading)) {
			linked = World::Place(a, heading, true);
			if (linked) {
				a->extraList.SetLinkedRef(linked, nullptr);
			}
		}
		if (linked) {
			World::MoveRef(linked, a->GetPosition(), a->GetAngleZ());
		}
		a->EvaluatePackage(true, false);
	}

	void Pose(RE::TESObjectREFR* a_m)
	{
		auto* a = a_m ? a_m->As<RE::Actor>() : nullptr;
		if (!a || !IsMannequin(a) || !CanPose()) {
			return;
		}
		Anchor(a);  // (posed, its package looks again: here, not back where it was made)
		if (g_v.open) {
			Close();  // (its menu, then the bar's controls back)
		}
		if (!Call(a, "MannequinActivatorSCRIPT", "OpenPoseMenu")) {
			spdlog::warn("Mannequin {:08X}: couldn't open its pose menu (no Living Mannequins script on it?)", a->GetFormID());
		}
	}

	void Dressed(RE::FormID a_id)
	{
		auto* r = World::ByID(a_id);
		auto* a = r ? r->As<RE::Actor>() : nullptr;
		auto* eq = RE::ActorEquipManager::GetSingleton();
		if (!a || !eq || !IsMannequin(a)) {
			return;
		}
		int worn = 0;
		for (auto& [item, data] : a->GetInventory()) {
			if (!item || data.first <= 0 || !item->Is(RE::FormType::Armor)) {
				continue;
			}
			if (data.second && data.second->IsWorn()) {
				++worn;
				continue;
			}
			eq->EquipObject(a, item, nullptr, 1, nullptr, false, true, false, true);
			++worn;
		}
		spdlog::info("Mannequin {:08X}: wearing {} thing(s)", a_id, worn);
	}

	void Placed(RE::TESObjectREFR* a_ref)
	{
		if (!IsMannequin(a_ref)) {
			return;
		}
		// where the game sends it back to (its 'editor location'): here, not where it first appeared
		if (auto* sp = a_ref->extraList.GetByType<RE::ExtraStartingPosition>()) {
			sp->startPosition.pos = a_ref->GetPosition();
			sp->startPosition.rot = RE::NiPoint3(0.0f, 0.0f, a_ref->GetAngleZ());
		}
		if (auto* a = a_ref->As<RE::Actor>()) {
			a->EvaluatePackage(true, false);
		}
	}
}
