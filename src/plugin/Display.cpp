// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Display.h"
#include "Goods.h"

#include "Shops.h"
#include "Perf.h"
#include "World.h"

namespace Display
{
	namespace
	{
		struct Copy
		{
			RE::FormID   ref = 0;
			RE::FormID   base = 0;  // what it's a copy of
			RE::NiPoint3 pos;
			RE::NiPoint3 angle;
			bool         settled = false;
			int          tries = 0;
		};
		std::map<RE::FormID, std::vector<Copy>> g_copies;  // shelf -> its copies
		std::set<RE::FormID>                    g_stale;   // copies from an earlier session, removed once they exist

		// ---- the surfaces of a piece of furniture: probed from above on a grid in its own axes, so any mesh works (a
		// shelf's boards, a table top, a round table, a counter with a gap)
		struct Surface
		{
			float                     z = 0.0f;         // world height of the top
			int                       nx = 0, ny = 0;   // cells
			float                     x0 = 0, y0 = 0;   // local corner of cell 0
			float                     cs = 4.0f;        // cell size
			std::vector<std::uint8_t> ok;               // the surface is there (at this height)
			std::vector<float>        room;             // headroom above it (to the next thing of the furniture's)
			std::vector<std::uint8_t> used;             // taken by a copy

			bool Free(int a_ix, int a_iy, int a_w, int a_d, float a_h) const
			{
				if (a_ix < 0 || a_iy < 0 || a_ix + a_w > nx || a_iy + a_d > ny) {
					return false;
				}
				for (int j = a_iy; j < a_iy + a_d; ++j) {
					for (int i = a_ix; i < a_ix + a_w; ++i) {
						const int k = j * nx + i;
						if (!ok[k] || used[k] || room[k] < a_h) {
							return false;
						}
					}
				}
				return true;
			}
			void Take(int a_ix, int a_iy, int a_w, int a_d)
			{
				for (int j = a_iy; j < a_iy + a_d; ++j) {
					for (int i = a_ix; i < a_ix + a_w; ++i) {
						used[j * nx + i] = 1;
					}
				}
			}
		};

		struct Probed
		{
			RE::NiPoint3         pos;
			float                yaw = 0.0f;
			std::vector<Surface> surfaces;
		};
		std::map<RE::FormID, Probed> g_probed;  // (the furniture doesn't change shape: probed once where it stands)

		std::vector<Surface> FindSurfaces(RE::TESObjectREFR* a_shelf)
		{
			Perf::Timed t("probing a shelf's surfaces");
			std::vector<Surface> out;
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
			const float cs = std::clamp((std::max)(bx1 - bx0, by1 - by0) / 40.0f, 2.5f, 6.0f);
			const int   nx = std::clamp(static_cast<int>((bx1 - bx0) / cs), 1, 64);
			const int   ny = std::clamp(static_cast<int>((by1 - by0) / cs), 1, 64);
			// every upward face of the furniture under each cell, with the headroom above it
			struct Face
			{
				float z, room;
			};
			std::vector<std::vector<Face>> cells(static_cast<std::size_t>(nx) * ny);
			for (int j = 0; j < ny; ++j) {
				for (int i = 0; i < nx; ++i) {
					const float lx = bx0 + (i + 0.5f) * cs, ly = by0 + (j + 0.5f) * cs;
					float       top = bz1 + 4.0f;
					float       above = 1e9f;  // the last thing of the furniture's the ray went through
					for (int k = 0; k < 16 && top > bz0; ++k) {
						World::Hit h;
						if (!World::Ray(toWorld(lx, ly, top), toWorld(lx, ly, bz0 - 2.0f), h)) {
							break;
						}
						if (h.ref != a_shelf) {
							top = h.point.z - origin.z - 0.5f;  // (something else on it, goods, a customer: on down past it)
							continue;
						}
						if (h.normal.z > 0.8f) {
							cells[j * nx + i].push_back({ h.point.z, above - h.point.z });
						}
						above = h.point.z;
						top = h.point.z - origin.z - 2.0f;  // on below its thickness
					}
				}
			}
			// heights found under many cells are surfaces
			std::vector<std::pair<float, int>> levels;
			for (const auto& faces : cells) {
				for (const auto& f : faces) {
					bool merged = false;
					for (auto& [z, n] : levels) {
						if (std::fabs(z - f.z) < 2.5f) {
							z = (z * n + f.z) / (n + 1);
							++n;
							merged = true;
							break;
						}
					}
					if (!merged) {
						levels.push_back({ f.z, 1 });
					}
				}
			}
			std::sort(levels.begin(), levels.end());
			for (const auto& [z, n] : levels) {
				if (n < (std::max)(6, nx * ny / 30)) {
					continue;  // a ridge, a bracket, a knob
				}
				Surface sf;
				sf.z = z;
				sf.nx = nx, sf.ny = ny, sf.x0 = bx0, sf.y0 = by0, sf.cs = cs;
				sf.ok.assign(cells.size(), 0);
				sf.room.assign(cells.size(), 0.0f);
				sf.used.assign(cells.size(), 0);
				for (std::size_t k = 0; k < cells.size(); ++k) {
					for (const auto& f : cells[k]) {
						if (std::fabs(f.z - z) < 2.5f) {
							sf.ok[k] = 1;
							sf.room[k] = f.room;
						}
					}
				}
				out.push_back(std::move(sf));
			}
			return out;
		}

		const std::vector<Surface>* SurfacesOf(RE::TESObjectREFR* a_shelf)
		{
			auto&       p = g_probed[a_shelf->GetFormID()];
			const auto  pos = a_shelf->GetPosition();
			const float yaw = a_shelf->GetAngleZ();
			if (p.surfaces.empty() || p.pos.GetDistance(pos) > 0.5f || std::fabs(p.yaw - yaw) > 0.001f) {
				p.pos = pos;
				p.yaw = yaw;
				p.surfaces = FindSurfaces(a_shelf);
			}
			return &p.surfaces;
		}

		// ---- an item as it would lie: its bounds turned (a turn about Z, and tall thin things laid down)
		struct Pose
		{
			RE::NiPoint3 angle;          // its own turn, in the furniture's axes (x: tipped, z: turned)
			float        ax0, ay0, az0;  // the turned bounds' low corner (relative to its origin)
			float        w, d, h;        // the turned bounds' size
		};

		Pose PoseOf(const RE::TESBoundObject* a_item, float a_tip, float a_turn)
		{
			const auto&   bd = a_item->boundData;
			RE::NiMatrix3 m;
			m.EulerAnglesToAxesZXY(a_tip, 0.0f, a_turn);
			float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
			for (int k = 0; k < 8; ++k) {
				const float v[3] = { static_cast<float>((k & 1) ? bd.boundMax.x : bd.boundMin.x),
					static_cast<float>((k & 2) ? bd.boundMax.y : bd.boundMin.y), static_cast<float>((k & 4) ? bd.boundMax.z : bd.boundMin.z) };
				for (int r = 0; r < 3; ++r) {
					const float t = m.entry[r][0] * v[0] + m.entry[r][1] * v[1] + m.entry[r][2] * v[2];
					lo[r] = (std::min)(lo[r], t);
					hi[r] = (std::max)(hi[r], t);
				}
			}
			return { RE::NiPoint3(a_tip, 0.0f, a_turn), lo[0], lo[1], lo[2], (std::max)(1.0f, hi[0] - lo[0]), (std::max)(1.0f, hi[1] - lo[1]),
				(std::max)(1.0f, hi[2] - lo[2]) };
		}

		// How an item is shown: a few side by side, or a stack (flat things: ingots, books, plates, folded cloth)
		struct Showing
		{
			int  copies = 1;  // side by side (or stacks)
			int  layers = 1;  // in each stack
		};

		Showing ShowingOf(const Pose& a_flat, int a_count)
		{
			Showing s;
			const bool flat = a_flat.h <= 14.0f && a_flat.h <= 0.6f * (std::min)(a_flat.w, a_flat.d);
			const bool little = (std::max)({ a_flat.w, a_flat.d, a_flat.h }) <= 24.0f;
			if (flat) {
				s.layers = (std::min)(a_count, 6);
				s.copies = a_count > 6 ? 2 : 1;
			} else if (little) {
				s.copies = (std::min)(a_count, 3);
			}
			return s;
		}
	}

	namespace
	{
		std::set<RE::FormID> s_open;      // cases whose lid is up
		// (put up by a customer browsing it, not by you: theirs to put down again. Opened by you, or one of theirs
		// touched by you, it's yours: a customer done at it had shut it on you, and one at it had put up again the lid
		// you'd just shut, and the next press of yours seemed to do the opposite)
		std::set<RE::FormID>                                                   s_forCustomer;
		std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> s_shutByYou;
		std::unordered_map<RE::FormID, const RE::NiAVObject*>                 s_lidRoot;  // (the 3D its lid was put up on)
	}

	bool IsLidOpen(const RE::TESObjectREFR* a_case) { return a_case && s_open.count(a_case->GetFormID()) != 0; }
	bool LidUpForCustomer(const RE::TESObjectREFR* a_case) { return a_case && s_forCustomer.count(a_case->GetFormID()) != 0; }
	bool LidShutByYouLately(const RE::TESObjectREFR* a_case)
	{
		const auto it = a_case ? s_shutByYou.find(a_case->GetFormID()) : s_shutByYou.end();
		return it != s_shutByYou.end() && std::chrono::steady_clock::now() - it->second < std::chrono::seconds(15);
	}

	bool ToggleLid(RE::TESObjectREFR* a_case, bool a_byYou)
	{
		if (!HasLid(a_case)) {
			return false;
		}
		const auto id = a_case->GetFormID();
		if (s_open.count(id)) {
			a_case->PlayAnimation("Open", "Close");
			s_open.erase(id);
			s_lidRoot.erase(id);
			if (a_byYou) {
				s_shutByYou[id] = std::chrono::steady_clock::now();
			}
		} else {
			a_case->PlayAnimation("Close", "Open");
			s_open.insert(id);
			s_lidRoot[id] = a_case->Get3D();
			if (a_byYou) {
				s_shutByYou.erase(id);
			}
		}
		if (a_byYou || !s_open.count(id)) {
			s_forCustomer.erase(id);
		} else {
			s_forCustomer.insert(id);
		}
		return true;
	}

	void KeepLids()
	{
		// (its 3D loaded again, the cell left and come back to, or a save loaded: drawn closed, and taken to be up. The
		// next press put it "down", and nothing moved)
		for (const auto id : s_open) {
			auto* r = World::ByID(id);
			if (!r || !r->Is3DLoaded()) {
				continue;
			}
			auto* root = r->Get3D();
			auto  it = s_lidRoot.find(id);
			if (it == s_lidRoot.end()) {
				s_lidRoot[id] = root;
			} else if (it->second != root) {
				r->PlayAnimation("Close", "Open");
				it->second = root;
			}
		}
	}

	bool BoardAt(RE::TESObjectREFR* a_shelf, const RE::NiPoint3& a_point, Board& a_out)
	{
		if (!a_shelf || !a_shelf->Is3DLoaded()) {
			return false;
		}
		const auto* surfaces = SurfacesOf(a_shelf);
		if (!surfaces || surfaces->empty()) {
			return false;
		}
		Board b;
		b.shelf = a_shelf->GetFormID();
		b.origin = a_shelf->GetPosition();
		b.yaw = a_shelf->GetAngleZ();
		b.ToLocal(a_point, b.lx, b.ly);
		// the highest board at or just under the point that's there under it (or a cell or two off)
		const Surface* best = nullptr;
		int            bi = 0, bj = 0;
		for (const auto& sf : *surfaces) {
			if (sf.z > a_point.z + 4.0f || (best && sf.z <= best->z)) {
				continue;
			}
			const int i0 = static_cast<int>(std::floor((b.lx - sf.x0) / sf.cs)), j0 = static_cast<int>(std::floor((b.ly - sf.y0) / sf.cs));
			bool      found = false;
			for (int r = 0; r <= 2 && !found; ++r) {
				for (int dj = -r; dj <= r && !found; ++dj) {
					for (int di = -r; di <= r && !found; ++di) {
						const int i = i0 + di, j = j0 + dj;
						if (i >= 0 && j >= 0 && i < sf.nx && j < sf.ny && sf.ok[j * sf.nx + i]) {
							best = &sf;
							bi = i, bj = j;
							found = true;
						}
					}
				}
			}
		}
		if (!best) {
			return false;
		}
		const auto& sf = *best;
		// how far it runs: across gaps up to a hand's width (a slatted board is one board)
		const int gap = (std::max)(1, static_cast<int>(std::ceil(10.0f / sf.cs)));
		auto      okAt = [&](int i, int j) { return i >= 0 && j >= 0 && i < sf.nx && j < sf.ny && sf.ok[j * sf.nx + i]; };
		// (along it: any row of its depth at that column will do, so a gap in one slat doesn't stop it)
		auto colOk = [&](int i) {
			for (int j = 0; j < sf.ny; ++j) {
				if (okAt(i, j)) {
					return true;
				}
			}
			return false;
		};
		auto rowOk = [&](int j) {
			for (int di = -2; di <= 2; ++di) {
				if (okAt(bi + di, j)) {
					return true;
				}
			}
			return false;
		};
		auto reach = [&](int a_from, int a_step, int a_lim, auto&& a_ok) {
			int last = a_from, miss = 0;
			for (int k = a_from + a_step; k != a_lim; k += a_step) {
				if (a_ok(k)) {
					last = k;
					miss = 0;
				} else if (++miss > gap) {
					break;
				}
			}
			return last;
		};
		const int il = reach(bi, -1, -1, colOk), ir = reach(bi, 1, sf.nx, colOk);
		const int jl = reach(bj, -1, -1, rowOk), jr = reach(bj, 1, sf.ny, rowOk);
		b.z = sf.z;
		b.x0 = sf.x0 + il * sf.cs, b.x1 = sf.x0 + (ir + 1) * sf.cs;
		b.y0 = sf.y0 + jl * sf.cs, b.y1 = sf.y0 + (jr + 1) * sf.cs;
		a_out = b;
		return true;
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
		Perf::Timed t("laying out a shelf");
		if (!a_shelf) {
			return;
		}
		if (!kLayout || !a_shelf->Is3DLoaded() || a_shelf->IsDisabled() || !Shops::ForSale(a_shelf)) {
			Clear(a_shelf->GetFormID());
			return;  // laid out when its cell loads (storage never is)
		}
		const auto* probed = SurfacesOf(a_shelf);
		if (!probed || probed->empty()) {
			Clear(a_shelf->GetFormID());
			spdlog::info("Display: no surfaces found on {:08X} ({}), nothing shown", a_shelf->GetFormID(),
				a_shelf->GetBaseObject() ? a_shelf->GetBaseObject()->GetName() : "?");
			return;
		}
		auto surfaces = *probed;  // (this layout's copy: what's taken)
		if (HasLid(a_shelf) && surfaces.size() > 1) {
			surfaces.resize(1);  // a display case: inside, on its floor (never on the glass)
		}
		// what's in it, the biggest first (so they get the room; small things fill in round them)
		std::vector<std::pair<RE::TESBoundObject*, int>> items;
		auto*       gold = World::Gold();
		const auto* owner = [&]() -> const Shops::Shop* {
			for (const auto& s : Shops::All()) {
				if (s.stock == a_shelf->GetFormID() || std::find(s.furniture.begin(), s.furniture.end(), a_shelf->GetFormID()) != s.furniture.end()) {
					return &s;
				}
			}
			return nullptr;
		}();
		for (auto& [item, data] : a_shelf->GetInventory()) {
			if (item && item != gold && data.first > 0 && (!owner || sim::Sells(owner->kind, Shops::CatOf(item)))) {
				items.push_back({ item, data.first });
			}
		}
		auto area = [](const RE::TESBoundObject* a) {
			const auto& b = a->boundData;
			return static_cast<float>(b.boundMax.x - b.boundMin.x) * static_cast<float>(b.boundMax.y - b.boundMin.y);
		};
		std::sort(items.begin(), items.end(), [&](const auto& a, const auto& b) { return area(a.first) > area(b.first); });

		constexpr float kPi = 3.14159265f;
		constexpr float kGap = 1.0f;
		const auto      origin = a_shelf->GetPosition();
		const float     yaw = a_shelf->GetAngleZ();
		const float     sy = std::sin(yaw), cy = std::cos(yaw);
		struct Want
		{
			RE::TESBoundObject* item;
			RE::NiPoint3        pos, angle;
		};
		std::vector<Want> wants;
		int               shown = 0, skipped = 0;
		for (const auto& [item, count] : items) {
			const Pose flat = PoseOf(item, 0.0f, 0.0f);
			// tall thin things (a sword, a staff) lie down
			const float tip = (flat.h > 1.6f * (std::max)(flat.w, flat.d) && flat.h > 30.0f) ? kPi * 0.5f : 0.0f;
			// lengthways along the furniture first, then across
			Pose poses[2] = { PoseOf(item, tip, 0.0f), PoseOf(item, tip, kPi * 0.5f) };
			if (poses[1].w > poses[0].w) {
				std::swap(poses[0], poses[1]);
			}
			const Showing how = ShowingOf(poses[0], count);
			bool          placedAny = false;
			for (int copy = 0; copy < how.copies; ++copy) {
				bool placed = false;
				for (auto& sf : surfaces) {
					for (const auto& pose : poses) {
						const int   cw = static_cast<int>(std::ceil((pose.w + kGap) / sf.cs));
						const int   cd = static_cast<int>(std::ceil((pose.d + kGap) / sf.cs));
						const int   layers = (std::max)(1, how.layers);
						const float need = pose.h * layers + 0.5f;
						// back to front, left to right: the first place it fits, all of it on the surface
						for (int iy = sf.ny - cd; iy >= 0 && !placed; --iy) {
							for (int ix = 0; ix + cw <= sf.nx && !placed; ++ix) {
								if (!sf.Free(ix, iy, cw, cd, need)) {
									continue;
								}
								sf.Take(ix, iy, cw, cd);
								// centred in the cells it takes, by its turned bounds (not its origin)
								const float lx = sf.x0 + ix * sf.cs + (cw * sf.cs - pose.w) * 0.5f - pose.ax0;
								const float ly = sf.y0 + iy * sf.cs + (cd * sf.cs - pose.d) * 0.5f - pose.ay0;
								for (int layer = 0; layer < layers; ++layer) {
									const RE::NiPoint3 pos(origin.x + lx * cy + ly * sy, origin.y - lx * sy + ly * cy,
										sf.z - pose.az0 + layer * pose.h + 0.3f);
									wants.push_back({ item, pos, RE::NiPoint3(pose.angle.x, 0.0f, yaw + pose.angle.z) });
									++shown;
								}
								placed = true;
							}
						}
						if (placed) {
							break;
						}
					}
					if (placed) {
						break;
					}
				}
				placedAny = placedAny || placed;
				if (!placed) {
					break;  // no room for another
				}
			}
			skipped += placedAny ? 0 : 1;
		}
		if (skipped) {
			spdlog::info("Display: {:08X}: {} shown, {} kind(s) of item with no room", a_shelf->GetFormID(), shown, skipped);
		}
		// what's already standing where it should stays; only the differences are made or taken away (making a copy
		// loads its model: laying the whole shelf out again each time it was opened and closed was the lag)
		auto&             list = g_copies[a_shelf->GetFormID()];
		std::vector<Copy> keep;
		std::vector<bool> kept(list.size(), false);
		for (const auto& w : wants) {
			bool reused = false;
			for (std::size_t k = 0; k < list.size(); ++k) {
				const auto& c = list[k];
				if (!kept[k] && c.base == w.item->GetFormID() && c.pos.GetDistance(w.pos) < 0.5f && std::fabs(c.angle.x - w.angle.x) < 0.01f &&
					std::fabs(c.angle.z - w.angle.z) < 0.01f && World::ByID(c.ref)) {
					kept[k] = true;
					keep.push_back(c);
					reused = true;
					break;
				}
			}
			if (reused) {
				continue;
			}
			auto* c = World::Place(a_shelf, w.item, false);
			if (!c) {
				continue;
			}
			c->SetActivationBlocked(true);  // can't be taken: the furniture is where they're bought and put back
			World::MoveRefAngled(c, w.pos, w.angle);
			keep.push_back({ c->GetFormID(), w.item->GetFormID(), w.pos, w.angle, false, 0 });
		}
		for (std::size_t k = 0; k < list.size(); ++k) {
			if (!kept[k]) {
				World::Remove(World::ByID(list[k].ref));
			}
		}
		list = std::move(keep);
	}

	void RefreshCell(RE::TESObjectCELL* a_cell)
	{
		Perf::Timed t("laying out every shelf in the room");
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

	bool HasLid(const RE::TESObjectREFR* a_ref)
	{
		const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		const auto* model = base ? base->As<RE::TESModel>() : nullptr;
		if (!model || !model->GetModel()) {
			return false;
		}
		std::string m = model->GetModel();
		std::transform(m.begin(), m.end(), m.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
		return m.find("displaycase") != std::string::npos || m.find("daggercase") != std::string::npos;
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

	namespace
	{
		std::mutex                       g_dirtyMtx;
		std::map<RE::FormID, float>      g_dirty;  // shelf -> seconds since its contents last changed

		void ReturnIfNotSold(RE::FormID a_shelf, RE::FormID a_item, int a_count)
		{
			auto* shelf = World::ByID(a_shelf);
			auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(a_item);
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!shelf || !item || !player || !Shops::ForSale(shelf)) {
				return;
			}
			for (const auto& s : Shops::All()) {
				const bool ours = s.stock == a_shelf || std::find(s.furniture.begin(), s.furniture.end(), a_shelf) != s.furniture.end();
				if (!ours || sim::Sells(s.kind, Shops::CatOf(item))) {
					continue;
				}
				Goods::ExpectTaken(item->GetFormID(), a_count);
				shelf->RemoveItem(item, a_count, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, player);
				World::Notify(Lang::F("{shop} deals in {goods}: {item} is back in your pack", fmt::arg("shop", s.name), fmt::arg("goods", Lang::T(sim::TradeName(s.kind))),
					fmt::arg("item", item->GetName())));
				return;
			}
		}

		bool IsShelf(RE::FormID a_id)
		{
			if (!a_id) {
				return false;
			}
			for (const auto& s : Shops::All()) {
				if (s.stock == a_id || std::find(s.furniture.begin(), s.furniture.end(), a_id) != s.furniture.end()) {
					return true;
				}
			}
			return false;
		}

		// whatever moves things in or out (the container menu, QuickLoot's take-all, a customer, a script)
		class ContainerSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_e, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				Perf::Timed t("a container change");
				if (a_e) {
					std::lock_guard lk(g_dirtyMtx);
					for (const auto id : { a_e->oldContainer, a_e->newContainer }) {
						if (IsShelf(id)) {
							g_dirty[id] = 0.0f;
						}
					}
					// taken into your pack from the shop (a good picked up, a thing out of a shelf): into the Shop Chest
					if (a_e->newContainer == 0x14 && a_e->baseObj && a_e->itemCount > 0) {
						const auto       taken = a_e->reference.get();
						const RE::FormID ref = taken ? taken->GetFormID() : 0;
						// (or off the floor, a table, anywhere in the shop: picked up there, it's the shop's. The very
						// reference picked up is often gone by the time this is told: no good to know it by)
						if (ref || IsShelf(a_e->oldContainer) || a_e->oldContainer == 0) {
							Goods::Taken(a_e->oldContainer, ref, a_e->baseObj, a_e->itemCount);
						}
					}
					// the player put something on a shelf the shop doesn't deal in: it comes back
					if (kLayout && a_e->oldContainer == 0x14 && IsShelf(a_e->newContainer) && a_e->baseObj && a_e->itemCount > 0) {
						const RE::FormID shelf = a_e->newContainer, item = a_e->baseObj;
						const int        n = a_e->itemCount;
						SKSE::GetTaskInterface()->AddTask([shelf, item, n]() { ReturnIfNotSold(shelf, item, n); });
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	void Install()
	{
		if (auto* src = RE::ScriptEventSourceHolder::GetSingleton()) {
			static ContainerSink s_sink;
			src->AddEventSink<RE::TESContainerChangedEvent>(&s_sink);
		}
	}

	void Tick(float a_dt)
	{
		Perf::Timed t("shelves (each frame)");
		// shelves whose contents changed: laid out again once things settle (a take-all is many changes), and not while
		// their inventory is open (closing it lays them out)
		{
			std::vector<RE::FormID> due;
			{
				std::lock_guard lk(g_dirtyMtx);
				for (auto it = g_dirty.begin(); it != g_dirty.end();) {
					it->second += a_dt;
					if (it->second >= 0.25f) {
						due.push_back(it->first);
						it = g_dirty.erase(it);
					} else {
						++it;
					}
				}
			}
			auto* ui = RE::UI::GetSingleton();
			for (const auto id : due) {
				if (ui && ui->IsMenuOpen(RE::ContainerMenu::MENU_NAME)) {
					RE::NiPointer<RE::TESObjectREFR> open;
					RE::LookupReferenceByHandle(RE::ContainerMenu::GetTargetRefHandle(), open);
					if (open && open->GetFormID() == id) {
						continue;
					}
				}
				Refresh(World::ByID(id));
			}
		}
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
					World::Freeze(r);
					World::MoveRefAngled(r, c.pos, c.angle);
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
