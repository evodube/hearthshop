// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Placement.h"

#include "Config.h"
#include "Customers.h"
#include "Display.h"
#include "EspIds.h"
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
		bool                   g_editing = false;
		int                    g_cat = 0;
		int                    g_choice = 0;
		bool                   g_controlsOff = false;

		constexpr float kPi = 3.14159265f;

		RE::TESBoundObject* CatalogBase(int a_i)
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

		void Finish(bool a_keep)
		{
			if (!g_preview) {
				return;
			}
			auto  p = *g_preview;
			auto* ref = World::ByID(p.ref);
			g_preview.reset();
			Controls(false);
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

		void RemovePiece(RE::TESObjectREFR* a_ref)
		{
			auto* s = Shops::Current();
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!s || !a_ref || !player) {
				return;
			}
			// what's on it comes back to you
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
			Display::Clear(a_ref->GetFormID());
			s->furniture.erase(std::remove(s->furniture.begin(), s->furniture.end(), a_ref->GetFormID()), s->furniture.end());
			World::Remove(a_ref);
			Customers::LayoutChanged();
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
		World::Notify(a_purpose == Purpose::Building ? "Look where it should stand. Click to build, right-click to cancel." :
		                                               "Click to put it down, right-click to cancel. The wheel turns it.");
		return true;
	}

	bool Active() { return g_preview.has_value(); }
	void Cancel() { Finish(false); }

	bool Editing() { return g_editing; }

	void SetEditing(bool a_on)
	{
		if (a_on && !Shops::Current()) {
			World::Notify("Stand in your shop (or at your stall) to arrange it");
			return;
		}
		if (a_on && !EspIds::kGenerated) {
			World::Notify("Hearthshop.esp hasn't been built for this version yet");
			return;
		}
		if (!a_on) {
			Cancel();
		}
		g_editing = a_on;
		if (a_on) {
			Customers::LayoutChanged();
			World::Notify(fmt::format("Arranging the shop. {} again when you're done.", Config::KeyName(Config::Get().editKey)));
		}
	}

	int Category() { return g_cat; }
	int Choice() { return g_choice; }

	std::vector<int> InCategory(int a_cat)
	{
		std::vector<int> out;
		for (int i = 0; i < static_cast<int>(std::size(EspIds::kCatalog)); ++i) {
			if (EspIds::kCatalog[i].id && static_cast<int>(EspIds::kCatalog[i].cat) == a_cat && CatalogBase(i)) {
				out.push_back(i);
			}
		}
		return out;
	}

	RE::TESObjectREFR* LookedAt()
	{
		auto* pick = RE::CrosshairPickData::GetSingleton();
		if (!pick) {
			return nullptr;
		}
		auto  ptr = pick->GetActiveTarget().get();
		auto* r = ptr.get();
		if (!r) {
			return nullptr;
		}
		RE::FormID shelf = 0;
		if (Display::IsCopy(r, &shelf)) {
			r = World::ByID(shelf);  // a copy on a shelf: the shelf
		}
		return OwnedPiece(r) ? r : nullptr;
	}

	bool LayoutBlocked() { return Customers::LayoutBlocked(); }

	std::string Hint()
	{
		const auto& c = Config::Get();
		if (g_preview) {
			return fmt::format("Click: put it down    Right-click: cancel    Wheel / {} {}: turn", Config::KeyName(c.rotateLeftKey), Config::KeyName(c.rotateRightKey));
		}
		if (LookedAt()) {
			return fmt::format("{}: move it    {}: take it away    Enter: add the chosen piece", Config::KeyName(c.moveKey), Config::KeyName(c.removeKey));
		}
		return fmt::format("Up / Down: choose    Left / Right: kind    Enter: add it    {}: done", Config::KeyName(c.editKey));
	}

	void Tick(float)
	{
		if (g_editing && !Shops::Current()) {
			SetEditing(false);  // walked out
		}
		if (!g_preview) {
			return;
		}
		auto* ref = World::ByID(g_preview->ref);
		if (!ref) {
			g_preview.reset();
			Controls(false);
			return;
		}
		RE::NiPoint3 pos;
		float        yaw = 0.0f;
		g_preview->valid = Aim(*g_preview, ref, pos, yaw);
		World::MoveRef(ref, pos, yaw);
	}

	void OnKey(int a_scan)
	{
		const auto& c = Config::Get();
		if (g_preview) {
			const float step = c.rotateStep * kPi / 180.0f;
			if (a_scan == c.rotateLeftKey) {
				g_preview->turn -= step;
			} else if (a_scan == c.rotateRightKey) {
				g_preview->turn += step;
			} else if (a_scan == 0x01) {  // Esc
				Cancel();
			}
			return;
		}
		if (!g_editing) {
			return;
		}
		const int cats = static_cast<int>(EspIds::Cat::Count);
		auto      list = InCategory(g_cat);
		switch (a_scan) {
		case 0xC8:  // Up
			g_choice = list.empty() ? 0 : (g_choice + static_cast<int>(list.size()) - 1) % static_cast<int>(list.size());
			break;
		case 0xD0:  // Down
			g_choice = list.empty() ? 0 : (g_choice + 1) % static_cast<int>(list.size());
			break;
		case 0xCB:  // Left
			g_cat = (g_cat + cats - 1) % cats;
			g_choice = 0;
			break;
		case 0xCD:  // Right
			g_cat = (g_cat + 1) % cats;
			g_choice = 0;
			break;
		case 0x1C:  // Enter
			if (!list.empty()) {
				const int i = list[std::clamp(g_choice, 0, static_cast<int>(list.size()) - 1)];
				if (auto* s = Shops::Current()) {
					Begin(Purpose::Furniture, CatalogBase(i), s->kind, i);
				}
			}
			break;
		default:
			if (a_scan == c.moveKey) {
				if (auto* r = LookedAt()) {
					if (auto* s = Shops::Current()) {
						Begin(Purpose::Move, r->GetBaseObject(), s->kind, -1, r->GetFormID());
					}
				}
			} else if (a_scan == c.removeKey) {
				if (auto* r = LookedAt()) {
					RemovePiece(r);
				}
			}
			break;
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
