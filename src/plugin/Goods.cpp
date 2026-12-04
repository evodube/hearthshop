// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Goods.h"
#include "Placement.h"

#include "Display.h"
#include "EspIds.h"
#include "World.h"
#include "Workshop.h"

namespace Goods
{
	namespace
	{
		std::set<RE::FormID> g_held;           // held still this session (keyframed once loaded)
		std::set<RE::FormID> g_loaded;         // goods whose 3D is in and that were put back where they were put
		std::map<RE::FormID, float> g_missing; // goods not found in the game, since when (g_clock)
		struct Look
		{
			bool          have = false;
			RE::NiMatrix3 root, shape;  // (the preview's 3D's turn as drawn, and its first shape's)
		};
		struct Fresh
		{
			RE::NiPoint3 pos, rot;
			float        age = 0.0f;
			Look         look{};
			bool         looked = false;  // (its 3D seen in)
			bool         hidden = false;  // (kept out of sight while it's made to look as the preview did)
			bool         told = false;
			float        inFor = 0.0f;    // (since its 3D came in)
		};
		Look g_nextLook;  // (the preview's, for the next good put out)

		RE::NiAVObject* FirstShape(RE::NiAVObject* a_root)
		{
			RE::NiAVObject* out = nullptr;
			if (a_root) {
				RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_g) {
					if (!out && a_g && !a_g->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
						out = a_g;
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			return out;
		}

		RE::NiMatrix3 Mul(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			RE::NiMatrix3 m;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					m.entry[i][j] = a.entry[i][0] * b.entry[0][j] + a.entry[i][1] * b.entry[1][j] + a.entry[i][2] * b.entry[2][j];
				}
			}
			return m;
		}

		RE::NiMatrix3 Tr(const RE::NiMatrix3& a)
		{
			RE::NiMatrix3 m;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					m.entry[i][j] = a.entry[j][i];
				}
			}
			return m;
		}

		float Off(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			float d = 0.0f;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					d = (std::max)(d, std::fabs(a.entry[i][j] - b.entry[i][j]));
				}
			}
			return d;
		}

		std::string Turn(const RE::NiMatrix3& a)
		{
			const auto t = World::OurAnglesOf(a);
			return fmt::format("{:.2f},{:.2f},{:.2f}", t.x, t.y, t.z);
		}
		std::map<RE::FormID, Fresh> g_fresh;   // just put down: no collision, no physics, until it's held exactly there
		float                g_clock = 0.0f;
		int                  g_arrivedIn = 0;  // the shop you came into (a hand restocks what sold while you were away)
		float                g_arrivedAt = -1.0f;

		// ---- the log: where a good stands, the size it's drawn at, and how far its bottom is into or above what's
		// under it (a tomato, a cabbage drawn bigger now and then; tomatoes and a pheasant breast sunk into a shelf)
		std::map<RE::FormID, float> g_lastSaid;  // (a correction told at most every 10 s a good)

		void Report(RE::TESObjectREFR* a_r, const char* a_when, float a_scaleBefore = -1.0f)
		{
			auto* base = a_r ? a_r->GetBaseObject() : nullptr;
			if (!base) {
				return;
			}
			auto*       root = a_r->Get3D();
			const auto  p = a_r->GetPosition();
			const auto  a = World::OurAngles(a_r->GetAngle());
			const auto* m = base->As<RE::TESModel>();
			const char* model = m ? m->GetModel() : nullptr;
			std::string bottom = "its 3D not in yet";
			float       low = 0.0f;
			std::string how;
			if (root && Placement::LowestNow(a_r, low, how)) {
				World::Hit h;
				if (World::Ray(RE::NiPoint3(p.x, p.y, low + 25.0f), RE::NiPoint3(p.x, p.y, low - 40.0f), h, a_r)) {
					const float into = h.point.z - low;
					auto*       hb = h.ref ? h.ref->GetBaseObject() : nullptr;
					bottom = fmt::format("its bottom at {:.1f} by {}; under it {} at {:.1f}: {}", low, how,
						hb && hb->GetName() && *hb->GetName() ? hb->GetName() : h.ref ? fmt::format("{:08X}", h.ref->GetFormID()) : std::string("something"),
						h.point.z, into > 0.5f ? fmt::format("{:.1f} INTO it", into) : into < -1.0f ? fmt::format("{:.1f} above it", -into) : std::string("sat on it"));
				} else {
					bottom = fmt::format("its bottom at {:.1f} by {}; nothing found under it", low, how);
				}
			}
			// its collision's bodies (a breast has two, on its bones): each one's node and the body itself, from its
			// origin. (Breasts were drawn forward of where they were put)
			std::string bodies;
			if (root) {
				const float inv = RE::bhkWorld::GetWorldScaleInverse();
				RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_c) {
					auto* body = a_c && a_c->body ? a_c->body.get() : nullptr;
					auto* hk = body ? static_cast<RE::hkpEntity*>(body->referencedObject.get()) : nullptr;
					auto* node = a_c ? a_c->sceneObject : nullptr;
					if (hk && node) {
						alignas(16) float t[4]{};
						_mm_store_ps(t, hk->motion.motionState.transform.translation.quad);
						const auto& n = node->world.translate;
						bodies += fmt::format("{}[{}: node {:.1f},{:.1f},{:.1f}; body {:.1f},{:.1f},{:.1f}]", bodies.empty() ? "" : " ",
							node->name.c_str() ? node->name.c_str() : "?", n.x - p.x, n.y - p.y, n.z - p.z, t[0] * inv - p.x, t[1] * inv - p.y, t[2] * inv - p.z);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			spdlog::info("[goods] {} {} ({:08X} {:08X}, {}): at {:.1f},{:.1f},{:.1f} turned {:.2f},{:.2f},{:.2f}{}; size: its ref {:.3f}, its 3D {}{}, "
			             "drawn at {}; {}{}{}",
				a_when, base->GetName(), a_r->GetFormID(), base->GetFormID(), model && *model ? model : "no model", p.x, p.y, p.z, a.x, a.y, a.z,
				// (as it's drawn: its 3D's own turn, beside the reference's. The two had been taken to be the same)
				root ? [&] {
					const auto d = World::OurAnglesOf(root->world.rotate);
					return fmt::format(" (drawn turned {:.2f},{:.2f},{:.2f})", d.x, d.y, d.z);
				}() : std::string(),
				a_r->GetScale(), root ? fmt::format("{:.3f}", root->local.scale) : std::string("-"),
				a_scaleBefore >= 0.0f ? fmt::format(" (it was {:.3f} till we set it)", a_scaleBefore) : std::string(),
				root ? fmt::format("{:.3f}", root->world.scale) : std::string("-"), bottom, bodies.empty() ? "" : "; bodies from its origin: ", bodies);
		}

		// One size for every good: 1. One dropped from storage is the very reference it was when it was picked up, with
		// that reference's size: a tomato off a kitchen table in the world kept its 1.46, a cabbage from a mod's farm
		// its 0.86 (0.16.0's log). The preview is 1 and the height under it was worked out at 1: put out bigger, it
		// stood bigger and sank into the board
		void OneSize(RE::TESObjectREFR* a_r, const char* a_when)
		{
			if (a_r && std::fabs(a_r->GetScale() - 1.0f) > 0.001f) {
				spdlog::info("[goods] {} {:08X} {}: its size {:.3f} (the reference's own, from where it was picked up) made 1",
					a_r->GetBaseObject() ? a_r->GetBaseObject()->GetName() : "?", a_r->GetFormID(), a_when, a_r->GetScale());
				a_r->SetScale(1.0f);
			}
		}

		// its 3D's own size as it is now (-1: none), before it's set to the reference's
		float ScaleNow(RE::TESObjectREFR* a_r)
		{
			auto* root = a_r ? a_r->Get3D() : nullptr;
			return root ? root->local.scale : -1.0f;
		}

		bool Sellable(const Shops::Shop& a_s, RE::TESBoundObject* a_item, const RE::InventoryEntryData* a_data, int a_count)
		{
			return a_item && a_count > 0 && a_item != World::Gold() && !(a_data && a_data->IsQuestObject()) &&
			       sim::Sells(a_s.kind, Shops::CatOf(a_item));
		}

		const EspIds::CatalogEntry* EntryOf(const RE::TESObjectREFR* a_r)
		{
			const auto* base = a_r ? a_r->GetBaseObject() : nullptr;
			if (!base) {
				return nullptr;
			}
			for (const auto& e : EspIds::kCatalog) {
				const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
				if (e.id && id == base->GetFormID()) {
					return &e;
				}
			}
			return nullptr;
		}

		// the furniture it stands on (where customers come to look at it): under it, or the nearest
		RE::FormID OnWhat(const Shops::Shop& a_s, const RE::NiPoint3& a_p)
		{
			RE::FormID best = 0;
			float      bestD = 260.0f;
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				if (!r || Workshop::IsMannequin(r) || (r->GetBaseObject() && r->GetBaseObject()->Is(RE::FormType::Light))) {
					continue;  // (not a mannequin or a light: something goods stand on)
				}
				const float d = World::Dist2D(r->GetPosition(), a_p);
				if (d < bestD) {
					bestD = d;
					best = id;
				}
			}
			return best;
		}

		template <class... Args>
		bool CallRef(RE::TESObjectREFR* a_ref, const char* a_fn, Args... a_args)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy || !a_ref) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(RE::TESObjectREFR::FORMTYPE, a_ref);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			auto*                                                    args = RE::MakeFunctionArguments(std::move(a_args)...);
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			return vm->DispatchMethodCall2(handle, "ObjectReference", a_fn, args, none);
		}

		RE::TESObjectREFR* StorageWith(const Shops::Shop& a_s, RE::TESBoundObject* a_item, RE::ExtraDataList** a_xl)
		{
			for (auto* c : Storage(a_s)) {
				for (auto& [item, data] : c->GetInventory()) {
					if (item == a_item && Sellable(a_s, item, data.second.get(), data.first)) {
						if (a_xl) {
							*a_xl = nullptr;
							if (data.second && data.second->extraLists && !data.second->extraLists->empty()) {
								*a_xl = data.second->extraLists->front();
							}
						}
						return c;
					}
				}
			}
			return nullptr;
		}
	}

	// The Shop Chest (picks.json pins it at D30): with one in the shop, the goods come from it and nothing else (what
	// you put out, what sells while you're away, what's picked back up); the other chests and barrels are yours
	bool IsShopChest(const RE::TESObjectREFR* a_ref)
	{
		const auto* b = a_ref ? a_ref->GetBaseObject() : nullptr;
		return b && b->GetFormID() == World::Ours(0xD30);
	}

	bool HasShopChest(const Shops::Shop& a_s)
	{
		return std::any_of(a_s.furniture.begin(), a_s.furniture.end(), [](RE::FormID a_id) {
			auto* r = World::ByID(a_id);
			return r && !r->IsDisabled() && IsShopChest(r);
		});
	}

	std::vector<RE::TESObjectREFR*> Storage(const Shops::Shop& a_s)
	{
		std::vector<RE::TESObjectREFR*> out;
		std::vector<RE::FormID>         ids = a_s.furniture;
		if (a_s.stock) {
			ids.push_back(a_s.stock);
		}
		const bool chestOnly = HasShopChest(a_s);  // (none placed yet: every chest and barrel, as before)
		for (const auto id : ids) {
			if (chestOnly && id != a_s.stock && !IsShopChest(World::ByID(id))) {
				continue;
			}
			auto* r = World::ByID(id);
			auto* base = r ? r->GetBaseObject() : nullptr;
			const char* nm = base ? base->GetName() : nullptr;
			if (r && base && base->Is(RE::FormType::Container) && !r->IsDisabled() && nm && *nm) {
				out.push_back(r);  // (a shelf or a case has no name: it can't be opened, it's no storage)
			}
		}
		// the storage chests first (taken from, put back into), then the shelves and cases
		std::stable_sort(out.begin(), out.end(), [](RE::TESObjectREFR* a, RE::TESObjectREFR* b) {
			const auto* ea = EntryOf(a);
			const auto* eb = EntryOf(b);
			return (ea && ea->cat == EspIds::Cat::Storage) > (eb && eb->cat == EspIds::Cat::Storage);
		});
		return out;
	}

	std::vector<Kind> InStorage(const Shops::Shop& a_s)
	{
		std::vector<Kind> out;
		for (auto* c : Storage(a_s)) {
			for (auto& [item, data] : c->GetInventory()) {
				if (!Sellable(a_s, item, data.second.get(), data.first)) {
					continue;
				}
				auto it = std::find_if(out.begin(), out.end(), [&](const Kind& k) { return k.item == item; });
				if (it != out.end()) {
					it->count += data.first;
				} else {
					out.push_back({ item, data.first });
				}
			}
		}
		std::sort(out.begin(), out.end(), [](const Kind& a, const Kind& b) {
			const char* na = a.item->GetName();
			const char* nb = b.item->GetName();
			return std::string(na ? na : "") < std::string(nb ? nb : "");
		});
		return out;
	}

	bool IsGood(const RE::TESObjectREFR* a_ref, Shops::Shop** a_shop)
	{
		if (!a_ref) {
			return false;
		}
		const auto id = a_ref->GetFormID();
		for (auto& s : Shops::All()) {
			for (const auto& g : s.goods) {
				if (g.ref == id) {
					if (a_shop) {
						*a_shop = &s;
					}
					return true;
				}
			}
		}
		return false;
	}

	void Hold(RE::TESObjectREFR* a_ref)
	{
		if (a_ref && a_ref->Is3DLoaded() && !a_ref->IsDisabled()) {
			World::Freeze(a_ref);
			g_held.insert(a_ref->GetFormID());
		}
	}

	void InHand(RE::TESObjectREFR* a_ref)
	{
		if (a_ref) {
			g_fresh.erase(a_ref->GetFormID());  // (being placed: not held where it was dropped)
		}
	}

	void Describe(RE::TESObjectREFR* a_ref, const char* a_when)
	{
		Report(a_ref, a_when);
	}

	void Placed(Shops::Shop& a_s, RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return;
		}
		const auto id = a_ref->GetFormID();
		const auto on = OnWhat(a_s, a_ref->GetPosition());
		auto       it = std::find_if(a_s.goods.begin(), a_s.goods.end(), [&](const Shops::Shop::Good& g) { return g.ref == id; });
		if (it == a_s.goods.end()) {
			a_s.goods.push_back({ id, on });
			it = a_s.goods.end() - 1;
		}
		it->on = on;
		// where it was put, and turned: it goes back just there each time it loads (before the game's physics moves it)
		it->pos = a_ref->GetPosition();
		it->rot = World::OurAngles(a_ref->GetAngle());  // (the reference keeps the game's)
		it->placed = true;
		it->base = a_ref->GetBaseObject() ? a_ref->GetBaseObject()->GetFormID() : 0;
		it->soldAway = false;
		g_held.erase(id);
		g_loaded.insert(id);
		Hold(a_ref);
	}

	void PreviewLook(RE::NiAVObject* a_root)
	{
		g_nextLook = {};
		if (auto* shape = FirstShape(a_root)) {
			g_nextLook.have = true;
			g_nextLook.root = a_root->world.rotate;
			g_nextLook.shape = shape->world.rotate;
		}
	}

	RE::TESObjectREFR* PutOut(Shops::Shop& a_s, RE::TESBoundObject* a_item, const RE::NiPoint3& a_pos, float a_yaw, float a_tilt, float a_roll)
	{
		const Look look = g_nextLook;
		g_nextLook = {};
		RE::ExtraDataList* xl = nullptr;
		auto*              from = StorageWith(a_s, a_item, &xl);
		if (!from) {
			return nullptr;
		}
		const RE::NiPoint3 rot(a_tilt, a_roll, a_yaw);
		auto               h = from->RemoveItem(a_item, 1, RE::ITEM_REMOVE_REASON::kDropping, xl, nullptr, &a_pos, &rot);
		auto               ptr = h.get();
		RE::TESObjectREFR* ref = ptr.get();
		if (!ref) {
			// (the game didn't hand back what it dropped: one made here instead)
			from->RemoveItem(a_item, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			ref = World::Place(from, a_item, true);
			if (!ref) {
				return nullptr;
			}
		}
		// (the very reference picked up in the world, a stolen soul gem: its physics saved as it lay there, its crystal
		// turned by them under its 3D, drawn standing for a moment till set right. Dropped: it loads as its model is)
		if (ref->extraList.HasType(RE::ExtraDataType::kSavedHavokData)) {
			ref->extraList.RemoveByType(RE::ExtraDataType::kSavedHavokData);
			spdlog::info("[goods] {} ({:08X}): its physics as it lay in the world dropped", a_item->GetName(), ref->GetFormID());
		}
		ref->SetCollision(false);  // (doesn't drop into or knock what's under and beside it before it's held)
		OneSize(ref, "put out");
		const float before = ScaleNow(ref);
		World::MoveRefAngled(ref, a_pos, rot);
		Placed(a_s, ref);
		g_fresh[ref->GetFormID()] = { a_pos, rot, 0.0f, look };
		Report(ref, "put out (as dropped)", before);
		return ref;
	}

	namespace
	{
		// things Hearthshop itself moves off a shelf into your pack (a good the shop doesn't deal in, given back): not
		// taken back again to the Shop Chest. Item -> (count, when)
		std::mutex                                       g_expectMtx;
		std::map<RE::FormID, std::pair<int, float>>      g_expect;
		float                                            g_expectClock = 0.0f;
		std::pair<RE::FormID, float>                     g_activated{ 0, -100.0f };  // (the last thing you activated, by its base, and when)
	}

	void Activated(RE::FormID a_base)
	{
		std::lock_guard lk(g_expectMtx);
		g_activated = { a_base, g_expectClock };
	}

	void ExpectTaken(RE::FormID a_item, int a_count)
	{
		std::lock_guard lk(g_expectMtx);
		auto&           e = g_expect[a_item];
		e.first += a_count;
		e.second = g_expectClock;
	}

	// Taken from the shop into your pack, not from its chest: a good off a shelf (picked up with activate), or a thing
	// out of a shelf's or a case's inventory. Goes into the Shop Chest, as everything off the shelves does. (Not what
	// Hearthshop hands you itself; nothing while there's no Shop Chest)
	void Taken(RE::FormID a_from, RE::FormID a_ref, RE::FormID a_item, int a_count)
	{
		bool pickedUp = a_ref != 0;  // (off the floor, a table, by your own hand: not given you by a script, made at a forge)
		{
			std::lock_guard lk(g_expectMtx);
			pickedUp = pickedUp || (g_activated.first == a_item && g_expectClock - g_activated.second < 3.0f);
			if (auto it = g_expect.find(a_item); it != g_expect.end() && g_expectClock - it->second.second < 10.0f && it->second.first > 0) {
				it->second.first -= a_count;
				if (it->second.first <= 0) {
					g_expect.erase(it);
				}
				return;
			}
		}
		SKSE::GetTaskInterface()->AddTask([a_from, a_ref, a_item, a_count, pickedUp]() {
			Shops::Shop* shop = nullptr;
			for (auto& s : Shops::All()) {
				const bool good = a_ref && std::any_of(s.goods.begin(), s.goods.end(), [&](const Shops::Shop::Good& g) { return g.ref == a_ref; });
				const bool shelf = a_from && (s.stock == a_from || std::find(s.furniture.begin(), s.furniture.end(), a_from) != s.furniture.end());
				if (good || shelf) {
					shop = &s;
					break;
				}
			}
			// (picked up anywhere inside the shop you're in, not out of anything: the shop's too. Not while placing: a
			// good being moved is in your hands)
			if (!shop && !a_from && pickedUp && !Placement::Active()) {
				auto*       cur = Shops::Current();
				const auto* f = cur ? Shops::Forms(cur->kind) : nullptr;
				auto*       player = RE::PlayerCharacter::GetSingleton();
				auto*       cell = player ? player->GetParentCell() : nullptr;
				if (f && f->cell && cell && cell->GetFormID() == World::Ours(f->cell)) {
					shop = cur;
				}
			}
			if (!shop) {
				return;
			}
			if (a_from && IsShopChest(World::ByID(a_from))) {
				return;  // (out of the chest itself: yours)
			}
			if (a_ref) {
				shop->goods.erase(std::remove_if(shop->goods.begin(), shop->goods.end(), [&](const Shops::Shop::Good& g) { return g.ref == a_ref; }),
					shop->goods.end());
				g_held.erase(a_ref);
			}
			if (!HasShopChest(*shop)) {
				return;
			}
			auto  st = Storage(*shop);
			auto* chest = st.empty() ? nullptr : st.front();
			auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_item);
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!chest || !item || !player || a_count <= 0) {
				return;
			}
			player->RemoveItem(item, a_count, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, chest);
			World::Notify(Lang::F("{item} back in the Shop Chest", fmt::arg("item", item->GetName())));
			spdlog::info("[goods] taken from the shop ({}): {} x{} put in the Shop Chest", a_ref ? fmt::format("good {:08X}", a_ref) : fmt::format("from {:08X}", a_from),
				item->GetName(), a_count);
		});
	}

	void TickTaken(float a_dt)
	{
		std::lock_guard lk(g_expectMtx);
		g_expectClock += a_dt;
	}

	bool PutAway(Shops::Shop& a_s, RE::FormID a_id, bool a_toYou)
	{
		auto* ref = World::ByID(a_id);
		auto  st = Storage(a_s);
		auto* to = st.empty() || a_toYou ? static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton()) : st.front();
		a_s.goods.erase(std::remove_if(a_s.goods.begin(), a_s.goods.end(), [&](const Shops::Shop::Good& g) { return g.ref == a_id; }),
			a_s.goods.end());
		g_held.erase(a_id);
		if (!ref || !to) {
			return false;
		}
		// the very thing goes back (its enchantment and all)
		if (!CallRef(to, "AddItem", static_cast<RE::TESForm*>(ref), 1, true)) {
			auto* base = ref->GetBaseObject();
			if (base) {
				to->AddObjectToContainer(base, nullptr, 1, nullptr);
			}
			World::Remove(ref);
		}
		return true;
	}

	int PickUp(Shops::Shop& a_s, RE::TESBoundObject* a_item, int a_count)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_item || a_count <= 0) {
			return 0;
		}
		// (into the Shop Chest, as everything taken off the shelves: your pack only if there's no storage at all)
		const auto st0 = Storage(a_s);
		auto*      chest = st0.empty() ? nullptr : st0.front();
		int        got = 0;
		std::vector<Shops::Stack> stacks;
		Shops::Stock(a_s, stacks);
		for (const auto& st : stacks) {
			if (got >= a_count || st.item != a_item) {
				continue;
			}
			if (st.good) {
				// put out by hand: the very things, from the top of each pile down
				std::vector<RE::TESObjectREFR*> refs;
				for (const auto id : st.goods) {
					if (auto* r = World::ByID(id)) {
						refs.push_back(r);
					}
				}
				std::sort(refs.begin(), refs.end(), [](auto* a, auto* b) { return a->GetPosition().z > b->GetPosition().z; });
				for (auto* r : refs) {
					if (got >= a_count) {
						break;
					}
					if (PutAway(a_s, r->GetFormID(), false)) {
						++got;
					}
				}
			} else if (auto* shelf = World::ByID(st.shelf)) {
				// laid out from a shelf's own inventory
				const int n = (std::min)(st.count, a_count - got);
				ExpectTaken(a_item->GetFormID(), n);
				shelf->RemoveItem(a_item, n, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, chest ? chest : static_cast<RE::TESObjectREFR*>(player));
				Display::Refresh(shelf);
				got += n;
			}
		}
		return got;
	}

	void Sold(Shops::Shop& a_s, RE::FormID a_id)
	{
		// from a stack: the one on top goes (never one from under the others, leaving them in the air)
		if (auto* r = World::ByID(a_id); r && r->GetBaseObject()) {
			for (bool higher = true; higher;) {
				higher = false;
				for (const auto& g : a_s.goods) {
					auto* o = World::ByID(g.ref);
					if (o && o != r && o->GetBaseObject() == r->GetBaseObject() && o->GetPosition().z > r->GetPosition().z + 0.5f &&
						World::Dist2D(o->GetPosition(), r->GetPosition()) < 6.0f) {
						r = o;
						higher = true;
					}
				}
			}
			a_id = r->GetFormID();
		}
		auto* ref = World::ByID(a_id);
		auto  it = std::find_if(a_s.goods.begin(), a_s.goods.end(), [&](const Shops::Shop::Good& g) { return g.ref == a_id; });
		if (it == a_s.goods.end()) {
			return;
		}
		if (ref && ref->GetBaseObject() && a_s.gaps.size() < 128) {
			const auto ga = World::OurAngles(ref->GetAngle());
			a_s.gaps.push_back({ ref->GetBaseObject()->GetFormID(), ref->GetPosition(), ga.z, it->on, ga.x });
		}
		a_s.goods.erase(it);
		g_held.erase(a_id);
		World::Remove(ref);
	}

	RE::TESObjectREFR* GapToFill(const Shops::Shop& a_s, RE::TESObjectREFR** a_from)
	{
		for (const auto& g : a_s.gaps) {
			auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(g.base);
			if (auto* from = item ? StorageWith(a_s, item, nullptr) : nullptr) {
				if (a_from) {
					*a_from = from;
				}
				auto* on = World::ByID(g.on);
				return on ? on : from;
			}
		}
		return nullptr;
	}

	int FillGaps(Shops::Shop& a_s, int a_most)
	{
		int n = 0;
		for (std::size_t k = 0; k < a_s.gaps.size() && n < a_most;) {
			const auto g = a_s.gaps[k];
			auto*      item = RE::TESForm::LookupByID<RE::TESBoundObject>(g.base);
			if (item) {
				spdlog::info("[goods] refilling a gap: {} at {:.1f},{:.1f},{:.1f} (turned {:.2f}, tipped {:.2f})", item->GetName(), g.pos.x, g.pos.y, g.pos.z,
					g.yaw, g.tilt);
			}
			if (item && PutOut(a_s, item, g.pos, g.yaw, g.tilt)) {
				a_s.gaps.erase(a_s.gaps.begin() + static_cast<std::ptrdiff_t>(k));
				++n;
			} else {
				++k;  // (none left in storage: the place is kept)
			}
		}
		return n;
	}

	void Loaded()
	{
		g_held.clear();
		g_loaded.clear();
		g_missing.clear();
	}

	void Tick(float a_dt)
	{
		g_clock += a_dt;
		// just put down: once its 3D is in, exactly where it was put, held still, then solid again (every frame)
		for (auto it = g_fresh.begin(); it != g_fresh.end();) {
			auto* r = World::ByID(it->first);
			it->second.age += a_dt;
			if (!r || it->second.age > 10.0f) {
				if (r) {
					r->SetCollision(true);
					if (auto* n = r->Get3D(); n && it->second.hidden) {
						n->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
					}
				}
				it = g_fresh.erase(it);
				continue;
			}
			if (!r->Is3DLoaded()) {
				++it;
				continue;
			}
			const float before = ScaleNow(r);
			World::MoveRefAngled(r, it->second.pos, it->second.rot);
			World::Freeze(r);
			g_held.insert(r->GetFormID());
			// Drawn as the preview was? Checked the very frame its 3D comes in, before it's drawn: checked 0.15 s on, it
			// was seen drawn wrong first (a stolen soul gem stood up, then lay down)
			// (kept out of sight its first moments in, while that's seen to, every frame: the game's physics turned its
			// crystal a frame or two after it came in)
			auto* root3 = r->Get3D();
			if (!it->second.looked) {
				it->second.looked = true;
				if (root3 && it->second.look.have) {
					root3->GetFlags().set(RE::NiAVObject::Flag::kHidden);
					it->second.hidden = true;
				}
			}
			it->second.inFor += a_dt;
			{
				// Drawn as the preview was? Its shape's turn against the preview's shape's, as drawn. Not: turned so its
				// shape is (the reference itself turned to suit, and kept so), and both told
				if (auto* node = r->Get3D(); node && it->second.look.have) {
					auto* shape = FirstShape(node);
					const auto& lk = it->second.look;
					if (shape) {
						const float off = Off(shape->world.rotate, lk.shape);
						if (off > 0.05f || !it->second.told) {
							spdlog::info("[goods] {} ({:08X}) as drawn: the preview {} (its shape {}); put down {} (its shape {}): {}",
								r->GetBaseObject() ? r->GetBaseObject()->GetName() : "?", r->GetFormID(), Turn(lk.root), Turn(lk.shape),
								Turn(node->world.rotate), Turn(shape->world.rotate), off > 0.05f ? fmt::format("off by {:.2f}", off) : std::string("the same"));
							it->second.told = true;
						}
						if (off > 0.05f) {
							// (the turn that takes its shape to the preview's, put on the whole of it)
							const RE::NiMatrix3 fix = Mul(Mul(lk.shape, Tr(shape->world.rotate)), node->world.rotate);
							const auto          ours = World::OurAnglesOf(fix);
							World::MoveRefAngled(r, it->second.pos, ours);
							World::Freeze(r);
							it->second.rot = ours;
							if (auto* s = Shops::Current()) {
								for (auto& g : s->goods) {
									if (g.ref == r->GetFormID()) {
										g.rot = ours;  // (kept so: put back so, loaded so)
									}
								}
							}
							spdlog::info("[goods] {} ({:08X}) turned to {} to be drawn as the preview was: its shape now {} (off by {:.2f})",
								r->GetBaseObject() ? r->GetBaseObject()->GetName() : "?", r->GetFormID(), Turn(fix), Turn(shape->world.rotate),
								Off(shape->world.rotate, lk.shape));
						}
					}
				}
			}
			if (it->second.hidden && it->second.inFor > 0.12f) {
				if (auto* n = r->Get3D()) {
					n->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				}
				it->second.hidden = false;
			}
			if (it->second.age > 0.15f && !it->second.hidden) {
				r->SetCollision(true);
				Report(r, "put out, held there", before);
				it = g_fresh.erase(it);
			} else {
				++it;
			}
		}
		// The moment each good's 3D comes in (the room loaded again, every visit): straight back where it was put, turned
		// as it was, held still. It was held only every half second, and only once a session: back in the room, the
		// game's physics had them slide and turn, in a case on its sloping bed most of all, and the save kept that
		if (auto* cur = Shops::Current()) {
			for (auto& g : cur->goods) {
				auto* r = World::ByID(g.ref);
				if (!r || !r->Is3DLoaded()) {
					g_loaded.erase(g.ref);
					continue;
				}
				if (g_loaded.count(g.ref) || g_fresh.count(g.ref)) {
					continue;
				}
				if (!g.base && r->GetBaseObject()) {
					g.base = r->GetBaseObject()->GetFormID();
				}
				OneSize(r, "loaded in");
				const float before = ScaleNow(r);
				const auto  was = r->GetPosition();
				if (!g.placed) {
					// (put out before this was kept: where it is now, from here on)
					g.pos = r->GetPosition();
					g.rot = r->GetAngle();
					g.placed = true;
				} else {
					World::MoveRefAngled(r, g.pos, g.rot);
				}
				World::Freeze(r);
				g_held.insert(g.ref);
				g_loaded.insert(g.ref);
				Report(r, fmt::format("loaded in (it was {:.1f} from its spot)", was.GetDistance(g.pos)).c_str(), before);
			}
			// sold while you were away: off the shelf now it's here (its place kept for a hand to fill, as any sale)
			std::vector<RE::FormID> soldAway;
			for (const auto& g : cur->goods) {
				if (g.soldAway && World::ByID(g.ref)) {
					soldAway.push_back(g.ref);
				}
			}
			for (const auto id : soldAway) {
				// (the mark off first: Sold takes the top of its pile, which may be another; one sale is one off)
				for (auto& g : cur->goods) {
					if (g.ref == id) {
						g.soldAway = false;
					}
				}
				Sold(*cur, id);
			}
		} else if (!g_loaded.empty()) {
			g_loaded.clear();
		}
		static float s_last = 0.0f;
		if (g_clock - s_last < 0.5f) {
			return;
		}
		s_last = g_clock;
		auto* s = Shops::Current();
		if (!s) {
			g_arrivedIn = 0;
			return;
		}
		// Kept where it was put: a good that has moved since (dropped a hair as it was made solid, nudged), back on
		// its spot and held still again. (Not while anything's being placed: it may be the one picked up)
		if (!Placement::Active()) {
			for (const auto& g : s->goods) {
				if (!g.placed || g_fresh.count(g.ref)) {
					continue;
				}
				auto* r = World::ByID(g.ref);
				if (!r || !r->Is3DLoaded() || r->IsDisabled()) {
					continue;
				}
				const auto p = r->GetPosition();
				// (turned as well: a soul gem laid on its side tipped up onto its two points, its middle barely
				// moving, and stood so, not as it was shown while placed. Its 3D's turn against the one it was given)
				float turned = 0.0f;
				if (auto* node = r->Get3D()) {
					RE::NiMatrix3 want;
					want.EulerAnglesToAxesZXY(g.rot.x, g.rot.y, g.rot.z);
					for (int i = 0; i < 3; ++i) {
						for (int j = 0; j < 3; ++j) {
							turned = (std::max)(turned, std::fabs(node->world.rotate.entry[i][j] - want.entry[i][j]));
						}
					}
				}
				if (p.GetDistance(g.pos) > 1.0f || turned > 0.05f) {
					const float before = ScaleNow(r);
					World::MoveRefAngled(r, g.pos, g.rot);
					World::Freeze(r);
					if (auto [it, fresh] = g_lastSaid.try_emplace(g.ref, -100.0f); g_clock - it->second > 10.0f) {
						it->second = g_clock;
						Report(r, fmt::format("put back on its spot (it had moved {:.1f}: {:.1f} down; turned off by {:.2f})", p.GetDistance(g.pos),
									  g.pos.z - p.z, turned)
									  .c_str(),
							before);
					}
				}
			}
		}
		// held still as they load; ones that are gone (picked up, taken) forgotten. A good the game hasn't loaded yet is
		// not gone: after loading a save in the shop, the things put out (made in play, not in the plugin) aren't in the
		// game till the room's loaded, and every one was forgotten at once ("nothing for sale", the shelves full). Not
		// found for 20 s on end, in the shop: gone
		static int s_for = 0;
		if (s_for != s->id) {
			s_for = s->id;
			g_missing.clear();
		}
		for (std::size_t k = 0; k < s->goods.size();) {
			const auto id = s->goods[k].ref;
			auto*      r = World::ByID(id);
			bool       gone = r && (r->IsDisabled() || r->IsMarkedForDeletion());
			if (!r) {
				const auto [m, fresh] = g_missing.try_emplace(id, g_clock);
				gone = !fresh && g_clock - m->second > 20.0f;
			} else {
				g_missing.erase(id);
			}
			if (gone) {
				g_held.erase(id);
				g_missing.erase(id);
				s->goods.erase(s->goods.begin() + static_cast<std::ptrdiff_t>(k));
				continue;
			}
			if (!r) {
				++k;
				continue;
			}
			if (!g_held.count(r->GetFormID())) {
				Hold(r);
			}
			++k;
		}
		// come in: a hired hand has put out again what sold while you were away
		if (g_arrivedIn != s->id) {
			g_arrivedIn = s->id;
			g_arrivedAt = g_clock;
			// what an older version had in the shelves, cases and counters (they've no inventory now): into storage, or your pack
			auto  st = Storage(*s);
			auto* to = st.empty() ? static_cast<RE::TESObjectREFR*>(RE::PlayerCharacter::GetSingleton()) : st.front();
			int   moved = 0;
			for (const auto id : s->furniture) {
				auto*       r = World::ByID(id);
				auto*       b = r ? r->GetBaseObject() : nullptr;
				const char* nm = b ? b->GetName() : nullptr;
				if (!r || !b || !b->Is(RE::FormType::Container) || (nm && *nm) || !to) {
					continue;
				}
				std::vector<std::pair<RE::TESBoundObject*, int>> items;
				for (auto& [item, data] : r->GetInventory()) {
					if (item && data.first > 0) {
						items.push_back({ item, data.first });
					}
				}
				for (const auto& [item, n] : items) {
					r->RemoveItem(item, n, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, to);
					moved += n;
				}
			}
			if (moved > 0) {
				World::Notify(to->IsPlayerRef() ? Lang::F("{count} from the shelves, cases and counters moved to your pack", fmt::arg("count", moved)) :
				                                  Lang::F("{count} from the shelves, cases and counters moved to storage", fmt::arg("count", moved)));
			}
		}
		if (g_arrivedAt >= 0.0f && g_clock - g_arrivedAt > 2.0f) {
			g_arrivedAt = -1.0f;
		}
	}
}
