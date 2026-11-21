// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Placement.h"

#include "Config.h"
#include "Customers.h"
#include "Display.h"
#include "EspIds.h"
#include "Ledger.h"
#include "Overlay.h"
#include "Shops.h"
#include "World.h"

namespace Placement
{
	namespace
	{
		struct Preview
		{
			Purpose             purpose = Purpose::Furniture;
			RE::FormID          ref = 0;
			RE::TESBoundObject* base = nullptr;
			sim::ShopKind       kind = sim::ShopKind::GeneralGoods;
			int                 catalog = -1;
			float               turn = 0.0f;   // added to the facing (radians)
			RE::NiPoint3        oldPos;        // a moved piece's, to put back on cancel
			float               oldYaw = 0.0f;
			bool                valid = false; // the spot is usable (on the ground, inside the shop)
		};
		std::optional<Preview> g_preview;
		bool                   g_controlsOff = false;
		RE::FormID             g_lookedAt = 0;

		constexpr float kPi = 3.14159265f;

		RE::TESBoundObject* CatalogBaseOf(int a_i)
		{
			if (a_i < 0 || a_i >= static_cast<int>(std::size(EspIds::kCatalog))) {
				return nullptr;
			}
			const auto& e = EspIds::kCatalog[a_i];
			if (!e.id) {
				return nullptr;
			}
			const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
			return RE::TESForm::LookupByID<RE::TESBoundObject>(id);
		}

		void Controls(bool a_off)
		{
			if (g_controlsOff == a_off) {
				return;
			}
			g_controlsOff = a_off;
			if (auto* cm = RE::ControlMap::GetSingleton()) {
				using F = RE::ControlMap::UEFlag;
				// the clicks and the wheel are ours while something is being placed: no swinging, no zooming
				cm->ToggleControls(F::kFighting, !a_off, false);
				cm->ToggleControls(F::kWheelZoom, !a_off, false);
			}
		}

		float Snap(float a_v, float a_step) { return std::round(a_v / a_step) * a_step; }

		// Where the preview goes this frame: along the camera's line, then down to the ground
		bool Aim(const Preview& a_p, RE::TESObjectREFR* a_ref, RE::NiPoint3& a_out, float& a_yaw)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			RE::NiPoint3 cp, cd;
			if (!player || !World::Camera(cp, cd)) {
				return false;
			}
			const bool  building = a_p.purpose == Purpose::Building;
			const float dist = building ? Config::Get().buildDistance : Config::Get().placeDistance;
			World::Hit  h;
			RE::NiPoint3 at = cp + cd * dist;
			if (World::Ray(cp, at, h, a_ref)) {
				at = h.point - cd * 4.0f;
			}
			// keep a building away from the player (it's big): at least most of the distance out, flat along the ground
			if (building) {
				RE::NiPoint3 flat(cd.x, cd.y, 0.0f);
				if (flat.Length() > 0.01f) {
					flat = flat / flat.Length();
				}
				const float d = World::Dist2D(player->GetPosition(), at);
				if (d < dist * 0.7f) {
					at = player->GetPosition() + flat * (dist * 0.7f);
					at.z = player->GetPosition().z + 200.0f;
				}
			}
			World::Hit down;
			if (!World::Ray(at + RE::NiPoint3(0, 0, 150.0f), at - RE::NiPoint3(0, 0, 3000.0f), down, a_ref)) {
				return false;
			}
			a_out = down.point;
			// facing: furniture turns with you (its front toward you); a building's front faces you too
			const float py = player->GetAngleZ();
			a_yaw = py + kPi + a_p.turn;
			if (!building && Config::Get().snap) {
				a_out.x = Snap(a_out.x, 8.0f);
				a_out.y = Snap(a_out.y, 8.0f);
				a_yaw = Snap(a_yaw, kPi / 12.0f);
			}
			return down.normal.z > (building ? 0.6f : 0.7f);  // not on a wall or a steep slope
		}

		// back to the ledger's Furnish page after placing (or not placing) a piece
		void BackToLedger(Purpose a_purpose)
		{
			if (a_purpose != Purpose::Building && Shops::Current()) {
				SKSE::GetTaskInterface()->AddTask([]() { Ledger::OpenFurnish(); });
			}
		}

		void Finish(bool a_keep)
		{
			if (!g_preview) {
				return;
			}
			auto  p = *g_preview;
			auto* ref = World::ByID(p.ref);
			g_preview.reset();
			Controls(false);
			Overlay::SetHud(false);
			BackToLedger(p.purpose);
			if (!ref) {
				return;
			}
			if (!a_keep) {
				if (p.purpose == Purpose::Move) {
					World::MoveRef(ref, p.oldPos, p.oldYaw);
					Display::Refresh(ref);
				} else {
					World::Remove(ref);
				}
				return;
			}
			switch (p.purpose) {
			case Purpose::Building:
				Shops::Founded(p.kind, ref);
				break;
			case Purpose::Furniture:
				if (auto* s = Shops::Current()) {
					s->furniture.push_back(ref->GetFormID());
					spdlog::info("Furniture: {} added to {} ({} pieces)", p.base && p.base->GetName() ? p.base->GetName() : "?", s->name,
						s->furniture.size());
				}
				Customers::LayoutChanged();
				break;
			case Purpose::Move:
				Display::Refresh(ref);
				Customers::LayoutChanged();
				break;
			}
			if (p.purpose != Purpose::Building && LayoutBlocked()) {
				World::Notify("Customers can't get from the door to the counter now");
			}
		}

		bool OwnedPiece(const RE::TESObjectREFR* a_ref)
		{
			auto* s = Shops::Current();
			return s && a_ref && std::find(s->furniture.begin(), s->furniture.end(), a_ref->GetFormID()) != s->furniture.end();
		}

	}

	bool Begin(Purpose a_purpose, RE::TESBoundObject* a_base, sim::ShopKind a_kind, int a_catalog, RE::FormID a_moving)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || g_preview) {
			return false;
		}
		Preview p;
		p.purpose = a_purpose;
		p.base = a_base;
		p.kind = a_kind;
		p.catalog = a_catalog;
		RE::TESObjectREFR* ref = nullptr;
		if (a_purpose == Purpose::Move) {
			ref = World::ByID(a_moving);
			if (!ref) {
				return false;
			}
			p.oldPos = ref->GetPosition();
			p.oldYaw = ref->GetAngleZ();
			p.turn = p.oldYaw - (player->GetAngleZ() + kPi);
			Display::Clear(ref->GetFormID());
		} else {
			ref = World::Place(player, a_base, true);
			if (!ref) {
				return false;
			}
		}
		p.ref = ref->GetFormID();
		g_preview = p;
		Controls(true);
		Overlay::SetHud(true);  // the keys, at the bottom of the screen
		World::Notify(a_purpose == Purpose::Building ? "Look where it should stand. Click to build, right-click to cancel." :
		                                               "Click to put it down, right-click to cancel. The wheel turns it.");
		return true;
	}

	bool Active() { return g_preview.has_value(); }
	void Cancel() { Finish(false); }

	bool CanFurnish(std::string* a_why)
	{
		auto fail = [&](const char* a_s) {
			if (a_why) {
				*a_why = a_s;
			}
			return false;
		};
		if (!EspIds::kGenerated) {
			return fail("Hearthshop.esp hasn't been built for this version yet");
		}
		if (!Shops::Current()) {
			return fail("Stand in your shop (or at your stall) to furnish it");
		}
		if (g_preview) {
			return fail("You're already placing something");
		}
		return true;
	}

	RE::TESBoundObject* CatalogBase(int a_index) { return CatalogBaseOf(a_index); }

	std::vector<int> InCategory(int a_cat)
	{
		std::vector<int> out;
		for (int i = 0; i < static_cast<int>(std::size(EspIds::kCatalog)); ++i) {
			if (EspIds::kCatalog[i].id && static_cast<int>(EspIds::kCatalog[i].cat) == a_cat && CatalogBaseOf(i)) {
				out.push_back(i);
			}
		}
		return out;
	}

	bool PlaceNew(int a_catalog)
	{
		auto* s = Shops::Current();
		auto* base = CatalogBaseOf(a_catalog);
		if (!CanFurnish() || !s || !base) {
			return false;
		}
		return Begin(Purpose::Furniture, base, s->kind, a_catalog);
	}

	bool MovePiece(RE::FormID a_ref)
	{
		auto* s = Shops::Current();
		auto* r = World::ByID(a_ref);
		if (!CanFurnish() || !s || !r || !OwnedPiece(r)) {
			return false;
		}
		return Begin(Purpose::Move, r->GetBaseObject(), s->kind, -1, a_ref);
	}

	void RemovePiece(RE::FormID a_id)
	{
		auto* s = Shops::Current();
		auto* a_ref = World::ByID(a_id);
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!s || !a_ref || !player || !OwnedPiece(a_ref)) {
			return;
		}
		// what's in it comes back to you
		if (auto* base = a_ref->GetBaseObject(); base && base->Is(RE::FormType::Container)) {
			int moved = 0;
			for (auto& [item, data] : a_ref->GetInventory()) {
				if (item && data.first > 0) {
					a_ref->RemoveItem(item, data.first, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, player);
					moved += data.first;
				}
			}
			if (moved > 0) {
				World::Notify(fmt::format("{} item{} from it put in your pack", moved, moved == 1 ? "" : "s"));
			}
		}
		Display::Clear(a_id);
		s->furniture.erase(std::remove(s->furniture.begin(), s->furniture.end(), a_id), s->furniture.end());
		World::Remove(a_ref);
		if (g_lookedAt == a_id) {
			g_lookedAt = 0;
		}
		Customers::LayoutChanged();
	}

	void NoteLookedAt()
	{
		g_lookedAt = 0;
		auto* pick = RE::CrosshairPickData::GetSingleton();
		if (!pick) {
			return;
		}
		auto  ptr = pick->GetActiveTarget().get();
		auto* r = ptr.get();
		RE::FormID shelf = 0;
		if (r && Display::IsCopy(r, &shelf)) {
			r = World::ByID(shelf);  // a copy on a shelf: the shelf
		}
		if (r && OwnedPiece(r)) {
			g_lookedAt = r->GetFormID();
		}
	}

	RE::FormID LookedAtWhenOpened() { return g_lookedAt; }

	bool LayoutBlocked() { return Customers::LayoutBlocked(); }

	std::string Hint()
	{
		const auto& c = Config::Get();
		return fmt::format("Click: put it down    Right-click or {}: cancel    Wheel / {} {}: turn", Config::KeyName(c.ledgerKey),
			Config::KeyName(c.rotateLeftKey), Config::KeyName(c.rotateRightKey));
	}

	void Tick(float)
	{
		if (!g_preview) {
			return;
		}
		auto* ref = World::ByID(g_preview->ref);
		if (!ref || (g_preview->purpose != Purpose::Building && !Shops::Current())) {
			Cancel();  // gone, or you walked out of the shop
			return;
		}
		RE::NiPoint3 pos;
		float        yaw = 0.0f;
		g_preview->valid = Aim(*g_preview, ref, pos, yaw);
		World::MoveRef(ref, pos, yaw);
	}

	void OnKey(int a_scan)
	{
		if (!g_preview) {
			return;
		}
		const auto& c = Config::Get();
		const float step = c.rotateStep * kPi / 180.0f;
		if (a_scan == c.rotateLeftKey) {
			g_preview->turn -= step;
		} else if (a_scan == c.rotateRightKey) {
			g_preview->turn += step;
		} else if (a_scan == 0x01 || a_scan == c.ledgerKey) {  // Esc, or the ledger key: never mind
			Cancel();
		}
	}

	void OnMouse(int a_button)
	{
		if (!g_preview) {
			return;
		}
		if (a_button == 0) {
			if (!g_preview->valid) {
				World::Notify("It won't stand there");
				return;
			}
			if (g_preview->purpose == Purpose::Furniture || g_preview->purpose == Purpose::Move) {
				// furniture stays inside the shop: in its room, or near the stall
				auto* s = Shops::Current();
				auto* ref = World::ByID(g_preview->ref);
				if (!s || !ref) {
					Cancel();
					return;
				}
				if (sim::IsStall(s->kind) && World::Dist2D(ref->GetPosition(), s->pos) > 900.0f) {
					World::Notify("Keep it by your stall");
					return;
				}
			}
			Finish(true);
		} else if (a_button == 1) {
			Cancel();
		}
	}

	void OnWheel(float a_dir)
	{
		if (g_preview) {
			g_preview->turn += (a_dir > 0 ? 1.0f : -1.0f) * Config::Get().rotateStep * kPi / 180.0f;
		}
	}
}
