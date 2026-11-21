// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Display.h"

#include "Shops.h"
#include "World.h"

namespace Display
{
	namespace
	{
		struct Copy
		{
			RE::FormID   ref = 0;
			RE::NiPoint3 pos;
			RE::NiPoint3 angle;
			bool         settled = false;
			int          tries = 0;
		};
		std::map<RE::FormID, std::vector<Copy>> g_copies;  // shelf -> its copies
		std::set<RE::FormID>                    g_stale;   // copies from an earlier session, removed once they exist

		struct Board
		{
			float z = 0;                 // the board's top (world)
			float x0 = 0, x1 = 0;        // its length, in the shelf's own X (local)
			float y = 0;                 // where along the depth things sit (local)
			float room = 1e9f;           // height to the board above
		};

		// The shelf's boards: rays straight down at points across its footprint; each hit on the shelf itself is a
		// surface. Levels found in more than a few columns are boards.
		std::vector<Board> FindBoards(RE::TESObjectREFR* a_shelf)
		{
			std::vector<Board> out;
			auto* base = a_shelf->GetBaseObject();
			if (!base) {
				return out;
			}
			const auto&  bd = base->boundData;
			const float  scale = a_shelf->GetScale();
			const float  bx0 = bd.boundMin.x * scale, bx1 = bd.boundMax.x * scale;
			const float  by0 = bd.boundMin.y * scale, by1 = bd.boundMax.y * scale;
			const float  bz0 = bd.boundMin.z * scale, bz1 = bd.boundMax.z * scale;
			const auto   origin = a_shelf->GetPosition();
			const float  yaw = a_shelf->GetAngleZ();
			const float  s = std::sin(yaw), c = std::cos(yaw);
			auto toWorld = [&](float lx, float ly, float lz) {
				return RE::NiPoint3(origin.x + lx * c + ly * s, origin.y - lx * s + ly * c, origin.z + lz);
			};
			// the middle of the depth, a little to the front: where goods are set down
			const float ly = by0 + (by1 - by0) * 0.55f;
			const int   cols = std::clamp(static_cast<int>((bx1 - bx0) / 6.0f), 4, 48);
			struct Level
			{
				float z;
				int   n;
				float x0, x1;
			};
			std::vector<Level> levels;
			for (int i = 0; i < cols; ++i) {
				const float lx = bx0 + (bx1 - bx0) * (i + 0.5f) / cols;
				float       top = bz1 + 4.0f;
				for (int k = 0; k < 12 && top > bz0; ++k) {
					World::Hit h;
					const auto from = toWorld(lx, ly, top);
					const auto to = toWorld(lx, ly, bz0 - 2.0f);
					if (!World::Ray(from, to, h)) {
						break;
					}
					if (h.ref == a_shelf && h.normal.z > 0.8f) {
						const float hz = h.point.z;
						bool        merged = false;
						for (auto& L : levels) {
							if (std::fabs(L.z - hz) < 2.5f) {
								L.z = (L.z * L.n + hz) / (L.n + 1);
								++L.n;
								L.x0 = (std::min)(L.x0, lx);
								L.x1 = (std::max)(L.x1, lx);
								merged = true;
								break;
							}
						}
						if (!merged) {
							levels.push_back({ hz, 1, lx, lx });
						}
					}
					top = h.point.z - origin.z - 3.0f;  // on below the board's thickness
				}
			}
			std::sort(levels.begin(), levels.end(), [](const Level& a, const Level& b) { return a.z < b.z; });
			for (std::size_t i = 0; i < levels.size(); ++i) {
				const auto& L = levels[i];
				if (L.n < (std::max)(2, cols / 5)) {
					continue;  // a ridge or a bracket, not a board
				}
				Board b;
				b.z = L.z;
				b.x0 = L.x0 + 3.0f;
				b.x1 = L.x1 - 3.0f;
				b.y = ly;
				out.push_back(b);
			}
			for (std::size_t i = 0; i < out.size(); ++i) {
				out[i].room = i + 1 < out.size() ? out[i + 1].z - out[i].z - 1.5f : 1e9f;
			}
			// the bottom one on the floor of a cabinet-less shelf is usually the floor itself: keep it, it's still a board
			return out;
		}

		// A copy's size from its base object's bounds (its own axes)
		void SizeOf(const RE::TESBoundObject* a_item, float& a_w, float& a_h, float& a_zmin)
		{
			const auto& bd = a_item->boundData;
			a_w = (std::max)(4.0f, static_cast<float>(bd.boundMax.x - bd.boundMin.x));
			a_h = (std::max)(2.0f, static_cast<float>(bd.boundMax.z - bd.boundMin.z));
			a_zmin = bd.boundMin.z;
			// long things (weapons) lie along the board: their longest flat side is their width
			const float d = static_cast<float>(bd.boundMax.y - bd.boundMin.y);
			if (d > a_w * 1.5f) {
				a_w = (std::min)(a_w, d);
			}
		}

		// how many of a stack are worth showing
		int Shown(const RE::TESBoundObject* a_item, int a_count)
		{
			switch (a_item->GetFormType()) {
			case RE::FormType::Weapon:
			case RE::FormType::Armor:
			case RE::FormType::Book:
				return (std::min)(a_count, 2);
			default:
				return (std::min)(a_count, 4);
			}
		}
	}

	void Clear(RE::FormID a_shelf)
	{
		auto it = g_copies.find(a_shelf);
		if (it == g_copies.end()) {
			return;
		}
		for (const auto& c : it->second) {
			World::Remove(World::ByID(c.ref));
		}
		g_copies.erase(it);
	}

	void Refresh(RE::TESObjectREFR* a_shelf)
	{
		if (!a_shelf) {
			return;
		}
		Clear(a_shelf->GetFormID());
		if (!a_shelf->Is3DLoaded() || a_shelf->IsDisabled()) {
			return;  // laid out when its cell loads
		}
		auto boards = FindBoards(a_shelf);
		if (boards.empty()) {
			spdlog::info("Display: no boards found on {:08X} ({}), nothing shown", a_shelf->GetFormID(),
				a_shelf->GetBaseObject() ? a_shelf->GetBaseObject()->GetName() : "?");
			return;
		}
		// what's in it, biggest kinds first (weapons and armour on the low boards, small things up top)
		std::vector<std::pair<RE::TESBoundObject*, int>> items;
		auto* gold = World::Gold();
		for (auto& [item, data] : a_shelf->GetInventory()) {
			if (item && item != gold && data.first > 0) {
				items.push_back({ item, data.first });
			}
		}
		std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
			const auto& ba = a.first->boundData;
			const auto& bb = b.first->boundData;
			return (ba.boundMax.z - ba.boundMin.z) > (bb.boundMax.z - bb.boundMin.z);
		});
		const auto  origin = a_shelf->GetPosition();
		const float yaw = a_shelf->GetAngleZ();
		const float s = std::sin(yaw), c = std::cos(yaw);
		std::size_t bi = 0;
		float       cursor = boards.empty() ? 0.0f : boards[0].x0;
		auto&       list = g_copies[a_shelf->GetFormID()];
		for (const auto& [item, count] : items) {
			float w = 0, h = 0, zmin = 0;
			SizeOf(item, w, h, zmin);
			for (int n = 0; n < Shown(item, count); ++n) {
				// the next board with room for it
				while (bi < boards.size() && (cursor + w > boards[bi].x1 || h > boards[bi].room)) {
					++bi;
					if (bi < boards.size()) {
						cursor = boards[bi].x0;
					}
				}
				if (bi >= boards.size()) {
					break;
				}
				const auto& b = boards[bi];
				const float lx = cursor + w * 0.5f;
				cursor += w + 1.5f;
				const RE::NiPoint3 pos(origin.x + lx * c + b.y * s, origin.y - lx * s + b.y * c, b.z - zmin + 0.3f);
				auto*              copy = World::Place(a_shelf, item, false);
				if (!copy) {
					continue;
				}
				const RE::NiPoint3 ang(0.0f, 0.0f, yaw);
				copy->SetActivationBlocked(true);  // can't be taken: the shelf is where they're bought and put back
				World::MoveRef(copy, pos, yaw);
				list.push_back({ copy->GetFormID(), pos, ang, false, 0 });
			}
		}
	}

	void RefreshCell(RE::TESObjectCELL* a_cell)
	{
		if (!a_cell) {
			return;
		}
		for (auto& s : Shops::All()) {
			std::vector<RE::FormID> shelves = s.furniture;
			if (s.stock) {
				shelves.push_back(s.stock);
			}
			for (const auto id : shelves) {
				auto* ref = World::ByID(id);
				auto* base = ref ? ref->GetBaseObject() : nullptr;
				if (ref && base && base->Is(RE::FormType::Container) && ref->GetParentCell() == a_cell) {
					Refresh(ref);
				}
			}
		}
	}

	bool IsCopy(const RE::TESObjectREFR* a_ref, RE::FormID* a_shelf)
	{
		if (!a_ref) {
			return false;
		}
		const auto id = a_ref->GetFormID();
		for (const auto& [shelf, list] : g_copies) {
			for (const auto& c : list) {
				if (c.ref == id) {
					if (a_shelf) {
						*a_shelf = shelf;
					}
					return true;
				}
			}
		}
		return false;
	}

	void Tick()
	{
		// copies from before the load: gone as soon as the game has them
		for (auto it = g_stale.begin(); it != g_stale.end();) {
			if (auto* r = World::ByID(*it)) {
				World::Remove(r);
				it = g_stale.erase(it);
			} else {
				++it;
			}
		}
		// new copies: held still (keyframed) once their 3D is in, so they don't fall off or get knocked about
		for (auto& [shelf, list] : g_copies) {
			for (auto& c : list) {
				if (c.settled) {
					continue;
				}
				auto* r = World::ByID(c.ref);
				if (!r || ++c.tries > 600) {
					c.settled = true;
					continue;
				}
				if (r->Is3DLoaded()) {
					r->SetMotionType(RE::hkpMotion::MotionType::kKeyframed, false);
					World::MoveRef(r, c.pos, c.angle.z);
					c.settled = true;
				}
			}
		}
	}

	// 'DISP' version 1: every copy's form ID (they're created references, not persistent: removed on load, laid out again)
	void Save(SKSE::SerializationInterface* a_i)
	{
		if (!a_i->OpenRecord('DISP', 1)) {
			return;
		}
		std::uint32_t n = 0;
		for (const auto& [shelf, list] : g_copies) {
			n += static_cast<std::uint32_t>(list.size());
		}
		a_i->WriteRecordData(&n, sizeof(n));
		for (const auto& [shelf, list] : g_copies) {
			for (const auto& c : list) {
				a_i->WriteRecordData(&c.ref, sizeof(c.ref));
			}
		}
	}

	void LoadRecord(SKSE::SerializationInterface* a_i, std::uint32_t a_version)
	{
		g_copies.clear();
		if (a_version != 1) {
			return;
		}
		std::uint32_t n = 0;
		if (a_i->ReadRecordData(&n, sizeof(n)) != sizeof(n) || n > 100000) {
			return;
		}
		for (std::uint32_t k = 0; k < n; ++k) {
			RE::FormID old = 0, now = 0;
			if (a_i->ReadRecordData(&old, sizeof(old)) != sizeof(old)) {
				break;
			}
			if (a_i->ResolveFormID(old, now) && now) {
				g_stale.insert(now);
			}
		}
	}

	void Revert()
	{
		g_copies.clear();
		g_stale.clear();
	}
}
