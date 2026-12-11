// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Terrain.h"

#include "Config.h"
#include "EspIds.h"
#include "Shops.h"
#include "Perf.h"
#include "World.h"

// How the game keeps a cell's ground (Skyrim SE 1.5.97, read from SkyrimSE.exe):
//
//   TESObjectLAND::LoadVertices (18331): if the land's data isn't loaded, 18365 makes TESObjectLAND::loadedData, then
//   18332 reads the plugin's LAND record into it: heights[4][289] are the four quadrants (2048 units square) of the
//   cell, 17 x 17 points 128 units apart, row-major with rows going north (+Y) and columns east (+X); each height is
//   relative to a float at loadedData+0x49C0 (the middle of the cell's lowest and highest points; heightExtents holds
//   those two, absolute). Then 18334 builds the four quadrants' meshes and the cell's collision (a heightfield made
//   from the same heights) and puts them in the world.
//   18333 is the other way: the collision out of the world, the meshes off, loadedData freed (cell detach does this).
//
// So: a hook on the one call to 18332 changes the heights it read before anything is built from them. That's all
// Hearthshop ever does to the ground: it never unloads or rebuilds it itself (rebuilding ground in play hung the
// game; dropping a buffered cell's ground crashed it on the way back, as the grid re-attaches buffered cells' ground
// from what's in memory, 15724). Out-of-date ground is read again when the game loads its cell fresh: after a game
// is loaded, once the cell has left the cell buffer, or right away with a hop into a small room and back, the buffer
// purged meanwhile (TES::PurgeBufferedCells, the console's pcb) so the cells come back loaded fresh.
//
// None of it is looked up by address: the game's code is searched when the game starts, so it works on any version
// built the same way (checked against 1.5.97 and 1.7.104, where these functions are the same instruction for
// instruction). The read is the only call in the game followed by "movzx ebp, al; or dword ptr [rdi+28h], 8" (setting
// the land's loaded flag), just after "mov rcx, rdi; call (makes the data); mov rcx, rdi". LoadVertices is the
// function the read is in.
namespace Terrain
{
	namespace
	{
		using ReadFn = bool (*)(RE::TESObjectLAND*);
		using LoadFn = bool (*)(RE::TESObjectLAND*, bool, bool);
		ReadFn   g_read = nullptr;
		LoadFn   g_load = nullptr;
		bool     g_active = false;

		std::mutex               g_padsMtx;  // (lands may be read off the main thread)
		std::vector<Pad>         g_pads;
		std::set<RE::FormID>     g_shaped;   // lands whose heights were changed when they were last read
		std::mutex               g_shapedMtx;

		constexpr float kCell = 4096.0f;
		constexpr float kQuad = 2048.0f;
		constexpr float kStep = 128.0f;
		constexpr int   kSide = 17;
		constexpr float kUnder = 3.0f;  // the ground stays this far below the doorstep (no flicker with the floor)

		float CenterOf(RE::TESObjectLAND::LoadedLandData* a_ld) { return *reinterpret_cast<float*>(&a_ld->unk49C0); }

		// eases in and out (no crease where the slope starts or ends)
		float Smooth(float a_t)
		{
			a_t = std::clamp(a_t, 0.0f, 1.0f);
			return a_t * a_t * a_t * (a_t * (a_t * 6.0f - 15.0f) + 10.0f);
		}

		// How much of a pad a point of ground takes, 1 down to 0 a distance past a box: eased over the shop's own reach
		// (5 m at most), and the land beyond it never touched
		float Falloff(float a_d, float a_reach)
		{
			if (a_d <= 0.0f) {
				return 1.0f;
			}
			return a_reach > 0.0f ? Smooth(1.0f - a_d / a_reach) : 0.0f;
		}

		void ToLocal(const Pad& a_p, float a_x, float a_y, float& a_lx, float& a_ly)
		{
			const float s = std::sin(a_p.yaw), c = std::cos(a_p.yaw);
			const float dx = a_x - a_p.pos.x, dy = a_y - a_p.pos.y;
			a_lx = dx * c - dy * s, a_ly = dx * s + dy * c;  // into the building's axes (Shops' Offset, undone)
		}

		// The building: 1 under it and on a level ring 2.5 m wide all round it (half its reach, if that's less), then
		// sloped back into the land over the rest of its reach
		constexpr float kRing = 175.0f;  // 2.5 m
		float           RingOf(const Pad& a_p) { return (std::min)(kRing, a_p.reach * 0.5f); }
		float WeightAt(const Pad& a_p, float a_x, float a_y)
		{
			float lx, ly;
			ToLocal(a_p, a_x, a_y, lx, ly);
			const float ox = (std::max)({ a_p.minX - lx, 0.0f, lx - a_p.maxX });
			const float oy = (std::max)({ a_p.minY - ly, 0.0f, ly - a_p.maxY });
			const float ring = RingOf(a_p);
			return Falloff(std::sqrt(ox * ox + oy * oy) - ring, a_p.reach - ring);
		}

		// A doorstep: 1 on a step's width (a door's, and a bit) out to one ground point (128) in front of the door, then eased
		constexpr float kStepHalfWidth = 96.0f;
		float DoorWeightAt(const Pad& a_p, const Pad::Door& a_d, float a_x, float a_y)
		{
			float lx, ly;
			ToLocal(a_p, a_x, a_y, lx, ly);
			const float ox = std::sin(a_d.out), oy = std::cos(a_d.out);
			const float rx = lx - a_d.x, ry = ly - a_d.y;
			const float along = rx * ox + ry * oy, across = rx * oy - ry * ox;
			const float len = (std::min)(kStep, a_p.reach);  // (all of it within the reach: 5 m past the walls at most)
			const float da = (std::max)({ -16.0f - along, 0.0f, along - len });
			const float dc = (std::max)(0.0f, std::fabs(across) - kStepHalfWidth);
			return Falloff(std::sqrt(da * da + dc * dc), a_p.reach - len);
		}

		// The weights the ground's points take: each averaged over the ground round its point (a box as wide as the
		// space between two points). The land only has a point every 128 units, and a shop's edge (turned any way) cut
		// across them sharply: its end was a row of lumps and dips, a saw's edge. Averaged, the edge lands softly
		// between the points whichever way the shop is turned
		template <class F>
		float Softened(F&& a_at, float a_x, float a_y)
		{
			constexpr float o = kStep * 0.5f;
			constexpr float k[3] = { 0.25f, 0.5f, 0.25f };  // (a tent: the middle counts most)
			float           sum = 0.0f;
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					sum += k[i] * k[j] * a_at(a_x + (i - 1) * o, a_y + (j - 1) * o);
				}
			}
			return sum;
		}

		float Weight(const Pad& a_p, float a_x, float a_y)
		{
			return Softened([&](float x, float y) { return WeightAt(a_p, x, y); }, a_x, a_y);
		}

		float DoorWeight(const Pad& a_p, const Pad::Door& a_d, float a_x, float a_y)
		{
			return Softened([&](float x, float y) { return DoorWeightAt(a_p, a_d, x, y); }, a_x, a_y);
		}

		// The pad's reach, in world units (a circle round it, for quick tests)
		float Reach(const Pad& a_p)
		{
			const float hx = (std::max)(std::fabs(a_p.minX), std::fabs(a_p.maxX));
			const float hy = (std::max)(std::fabs(a_p.minY), std::fabs(a_p.maxY));
			return std::sqrt(hx * hx + hy * hy) + a_p.reach + kStep;
		}

		bool Touches(const Pad& a_p, int a_cx, int a_cy)
		{
			const float r = Reach(a_p);
			const float x0 = a_cx * kCell, y0 = a_cy * kCell;
			const float nx = std::clamp(a_p.pos.x, x0, x0 + kCell), ny = std::clamp(a_p.pos.y, y0, y0 + kCell);
			return (nx - a_p.pos.x) * (nx - a_p.pos.x) + (ny - a_p.pos.y) * (ny - a_p.pos.y) <= r * r;
		}

		// ---- the grass: it stands where the land was, not where it is now
		//
		// The game's grass isn't made from the ground's mesh: each blade's height is taken from the land as it was (and
		// a grass cache, NGIO's or the game's own, has the heights saved in it), so where a shop's ground was lowered it
		// stood in the air over a gap, and where it was raised it was buried. Every blade goes into its shape through
		// BSMultiStreamInstanceTriShape's AddInstances or AddGroup, whoever made it (the game, a cache, NGIO): those are
		// hooked, and each blade near a shop is moved to the ground as it's shaped now; under a building, it's dropped
		// out of sight. A blade is 16 halfs: x and y from the shape's origin, its height (in the world), and the rest.
		float HalfToFloat(std::uint16_t a_h)
		{
			const std::uint32_t sign = (a_h & 0x8000u) << 16;
			std::uint32_t       exp = (a_h >> 10) & 0x1Fu;
			std::uint32_t       man = a_h & 0x3FFu;
			std::uint32_t       bits;
			if (exp == 0) {
				if (man == 0) {
					bits = sign;
				} else {  // (subnormal)
					exp = 127 - 15 + 1;
					while ((man & 0x400u) == 0) {
						man <<= 1;
						--exp;
					}
					bits = sign | (exp << 23) | ((man & 0x3FFu) << 13);
				}
			} else if (exp == 31) {
				bits = sign | 0x7F800000u | (man << 13);
			} else {
				bits = sign | ((exp + 127 - 15) << 23) | (man << 13);
			}
			float f;
			std::memcpy(&f, &bits, 4);
			return f;
		}

		std::uint16_t FloatToHalf(float a_f)
		{
			std::uint32_t bits;
			std::memcpy(&bits, &a_f, 4);
			const std::uint16_t sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000u);
			const int           exp = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
			std::uint32_t       man = bits & 0x7FFFFFu;
			if (exp <= 0) {
				return sign;  // (too small: 0)
			}
			if (exp >= 31) {
				return static_cast<std::uint16_t>(sign | 0x7BFFu);  // (the largest)
			}
			man += 0x1000u;  // (rounded)
			if (man & 0x800000u) {
				return static_cast<std::uint16_t>(sign | ((exp + 1 >= 31) ? 0x7BFFu : ((exp + 1) << 10)));
			}
			return static_cast<std::uint16_t>(sign | (exp << 10) | (man >> 13));
		}

		// The ground's height at a point as it's shaped now, from its height as the land had it (the same steps as
		// Shape, without the slope); a_under: the point is under a building
		float ShapedAt(const std::vector<Pad>& a_pads, float a_x, float a_y, float a_h, bool& a_under)
		{
			float h = a_h;
			a_under = false;
			for (const auto& p : a_pads) {
				float lx, ly;
				ToLocal(p, a_x, a_y, lx, ly);
				if (lx > p.minX && lx < p.maxX && ly > p.minY && ly < p.maxY) {
					a_under = true;
				}
				h += (p.z - kUnder - h) * Weight(p, a_x, a_y);
				for (const auto& d : p.doors) {
					h += (p.z - kUnder - h) * DoorWeight(p, d, a_x, a_y);
				}
			}
			return h;
		}

		std::vector<Pad> PadsNear(float a_x0, float a_y0, float a_x1, float a_y1)
		{
			std::vector<Pad> out;
			auto*            tes = RE::TES::GetSingleton();
			auto*            ws = tes ? tes->GetRuntimeData2().worldSpace : nullptr;
			if (!ws) {
				return out;
			}
			std::lock_guard lk(g_padsMtx);
			for (const auto& p : g_pads) {
				const float r = Reach(p);
				if (p.worldspace == ws->GetFormID() && p.pos.x + r >= a_x0 && p.pos.x - r <= a_x1 && p.pos.y + r >= a_y0 &&
					p.pos.y - r <= a_y1) {
					out.push_back(p);
				}
			}
			return out;
		}

		std::atomic<int> g_grassMoved{ 0 };
		// (the grass hook's own cost, on the game's loading threads: patches, blades, time)
		std::atomic<std::uint64_t> g_grassNs{ 0 }, g_grassBlades{ 0 };
		std::atomic<std::uint32_t> g_grassBatches{ 0 };

		// The blades (a_n of a_size halfs each) moved to the shaped ground: false if none needed to be (a_out untouched)
		bool FitGrass(RE::BSMultiStreamInstanceTriShape* a_shape, std::uint32_t a_n, std::uint32_t a_size, const std::uint16_t* a_in,
			std::vector<std::uint16_t>& a_out)
		{
			if (!g_active || !a_shape || !a_in || a_n == 0 || a_size < 3 || !Config::Get().shapeGround) {
				return false;
			}
			const float ox = a_shape->local.translate.x, oy = a_shape->local.translate.y;
			// (a patch of grass far from every shop: left as it is without reading its blades. A patch reaches a cell or
			// so from its origin; every one the game loads anywhere comes through here)
			if (PadsNear(ox - 6000.0f, oy - 6000.0f, ox + 6000.0f, oy + 6000.0f).empty()) {
				return false;
			}
			float       x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
			for (std::uint32_t i = 0; i < a_n; ++i) {
				const float x = ox + HalfToFloat(a_in[i * a_size]), y = oy + HalfToFloat(a_in[i * a_size + 1]);
				x0 = (std::min)(x0, x), y0 = (std::min)(y0, y), x1 = (std::max)(x1, x), y1 = (std::max)(y1, y);
			}
			const auto pads = PadsNear(x0, y0, x1, y1);
			if (pads.empty()) {
				return false;
			}
			bool  any = false;
			auto* tes = RE::TES::GetSingleton();
			for (std::uint32_t i = 0; i < a_n; ++i) {
				const std::uint16_t* b = a_in + static_cast<std::size_t>(i) * a_size;
				const float          x = ox + HalfToFloat(b[0]), y = oy + HalfToFloat(b[1]), z = HalfToFloat(b[2]);
				bool                 under = false;
				float                to = ShapedAt(pads, x, y, z, under);
				if (under) {
					to = z - 20000.0f;  // (under a building: out of sight, below the world)
				} else if (std::fabs(to - z) < 0.5f) {
					continue;  // (out of the shops' reach, or where the land was kept as it was)
				} else if (float on = 0.0f; tes && tes->GetLandHeight(RE::NiPoint3(x, y, z + 2000.0f), on) && std::fabs(on - to) < 400.0f) {
					to = on;  // (the ground's mesh itself, where it's loaded: exactly on it between its points)
				}
				if (!any) {
					a_out.assign(a_in, a_in + static_cast<std::size_t>(a_n) * a_size);
					any = true;
				}
				a_out[static_cast<std::size_t>(i) * a_size + 2] = FloatToHalf(to);
				++g_grassMoved;
			}
			return any;
		}

		struct AddInstances
		{
			static void thunk(RE::BSMultiStreamInstanceTriShape* a_this, std::uint32_t a_count, std::uint16_t& a_data)
			{
				std::vector<std::uint16_t> fitted;
				const bool                 fit = FitGrassSafe(a_this, a_count, &a_data, fitted);
				func(a_this, a_count, fit ? fitted[0] : a_data);
			}
			// (no objects of its own here: a fault reading the blades leaves them as they were)
			static bool FitGrassSafe(RE::BSMultiStreamInstanceTriShape* a_this, std::uint32_t a_count, const std::uint16_t* a_data,
				std::vector<std::uint16_t>& a_out)
			{
				const auto t0 = std::chrono::steady_clock::now();
				const bool r = FitGrassSeh(a_this, a_count, a_data, a_out);
				g_grassNs += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
				++g_grassBatches;
				g_grassBlades += a_count;
				return r;
			}
			static bool FitGrassSeh(RE::BSMultiStreamInstanceTriShape* a_this, std::uint32_t a_count, const std::uint16_t* a_data,
				std::vector<std::uint16_t>& a_out)
			{
				__try {
					// (16 halfs a blade, the game's and NGIO's, if the shape hasn't said: a cache's group)
					const std::uint32_t size = a_this ? a_this->GetMultiStreamTrishapeRuntimeData().instanceSize : 0;
					return FitGrass(a_this, a_count, size ? size : 16, a_data, a_out);
				} __except (EXCEPTION_EXECUTE_HANDLER) {
					return false;
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct AddGroup
		{
			static std::uint32_t thunk(RE::BSMultiStreamInstanceTriShape* a_this, std::uint32_t a_count, std::uint16_t& a_data, std::uint32_t a_3,
				float a_4)
			{
				std::vector<std::uint16_t> fitted;
				const bool                 fit = AddInstances::FitGrassSafe(a_this, a_count, &a_data, fitted);
				return func(a_this, a_count, fit ? fitted[0] : a_data, a_3, a_4);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The heights the game just read, shaped round the shops standing on them
		void Shape(RE::TESObjectLAND* a_land)
		{
			Perf::Timed t("shaping a cell's ground");
			auto* ld = a_land ? a_land->loadedData : nullptr;
			auto* cell = a_land ? a_land->parentCell : nullptr;
			if (!ld || !cell || !cell->IsExteriorCell()) {
				return;
			}
			auto* ws = cell->GetRuntimeData().worldSpace;
			auto* xy = cell->GetCoordinates();
			if (!ws || !xy) {
				return;
			}
			const int   cx = xy->cellX, cy = xy->cellY;
			std::vector<Pad> pads;
			{
				std::lock_guard lk(g_padsMtx);
				for (const auto& p : g_pads) {
					if (p.worldspace == ws->GetFormID() && Touches(p, cx, cy)) {
						pads.push_back(p);
					}
				}
			}
			bool changed = false;
			if (!pads.empty()) {
				const float mid = CenterOf(ld);
				float       lo = ld->heightExtents.x, hi = ld->heightExtents.y;
				for (int q = 0; q < 4; ++q) {
					const float qx = cx * kCell + (q & 1) * kQuad, qy = cy * kCell + (q >> 1) * kQuad;
					for (int n = 0; n < kSide * kSide; ++n) {
						const float wx = qx + (n % kSide) * kStep, wy = qy + (n / kSide) * kStep;
						float       h = ld->heights[q][n] + mid;
						const float was = h;
						// the slope there, from the game's own normal (so the light only changes where the ground does,
						// and the same on both sides of every quadrant's and cell's edge)
						auto&       nrm = ld->normals[q][n];
						const float nz0 = (std::max)(1.0f, static_cast<float>(nrm.z));
						float       gx = -static_cast<float>(nrm.x) / nz0, gy = -static_cast<float>(nrm.y) / nz0;
						// h' = h + (to - h) w: its slope is the old one eased away, plus the change's own rise
						auto toward = [&](float a_to, auto&& a_weight) {
							if (a_to == h) {
								return;  // (already where it should be: the land's own shape kept)
							}
							const float w = a_weight(wx, wy);
							if (w <= 0.0f) {
								return;
							}
							constexpr float e = 8.0f;
							const float     dwx = (a_weight(wx + e, wy) - a_weight(wx - e, wy)) / (2.0f * e);
							const float     dwy = (a_weight(wx, wy + e) - a_weight(wx, wy - e)) / (2.0f * e);
							gx = gx * (1.0f - w) + (a_to - h) * dwx;
							gy = gy * (1.0f - w) + (a_to - h) * dwy;
							h += (a_to - h) * w;
						};
						for (const auto& p : pads) {
							// the building: level with its door under it and 2.5 m all round, then sloped back over its reach
							toward(p.z - kUnder, [&](float a_x, float a_y) { return Weight(p, a_x, a_y); });
							// and level with the doorstep out in front of each door, eased back the same
							for (const auto& d : p.doors) {
								toward(p.z - kUnder, [&](float a_x, float a_y) { return DoorWeight(p, d, a_x, a_y); });
							}
						}
						if (h == was) {
							continue;  // (untouched: its height and its light are the game's)
						}
						ld->heights[q][n] = h - mid;
						lo = (std::min)(lo, h);
						hi = (std::max)(hi, h);
						changed = true;
						const float len = std::sqrt(gx * gx + gy * gy + 1.0f);
						nrm.x = static_cast<std::int8_t>(std::lround(-gx / len * 127.0f));
						nrm.y = static_cast<std::int8_t>(std::lround(-gy / len * 127.0f));
						nrm.z = static_cast<std::int8_t>(std::lround(1.0f / len * 127.0f));
					}
				}
				ld->heightExtents.x = lo;
				ld->heightExtents.y = hi;
			}
			std::lock_guard lk(g_shapedMtx);
			if (changed) {
				g_shaped.insert(a_land->GetFormID());
			} else {
				g_shaped.erase(a_land->GetFormID());
			}
		}

		bool ReadHook(RE::TESObjectLAND* a_land)
		{
			const bool ok = g_read(a_land);
			if (ok && g_active && Config::Get().shapeGround) {
				__try {
					Shape(a_land);
				} __except (EXCEPTION_EXECUTE_HANDLER) {
				}
			}
			return ok;
		}

		// From the shops' own records (not their buildings, which may not be loaded yet as a game loads)
		std::vector<Pad> PadsFromShops()
		{
			std::vector<Pad> out;
			for (const auto& s : Shops::All()) {
				if (s.packed || !s.worldspace) {
					continue;
				}
				RE::TESBoundObject* base = nullptr;
				float               z = s.pos.z;
				const auto*         f = Shops::Forms(s.kind);
				if (f) {
					base = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->building));
					z = s.pos.z + Shops::GroundLevel(s.kind);  // level with the doorstep (or the foot of its stairs)
				}
				if (!base) {
					continue;
				}
				Pad p;
				p.worldspace = s.worldspace;
				p.pos = s.pos;
				p.yaw = s.yaw;
				const auto& bd = base->boundData;
				p.minX = bd.boundMin.x, p.minY = bd.boundMin.y, p.maxX = bd.boundMax.x, p.maxY = bd.boundMax.y;
				// only as far as the walls: the doors stand in them (the bounds reach out over steps and the roof's
				// overhang)
				if (f) {
					auto clip = [&](float a_x, float a_y, float a_out) {
						const float ox = std::sin(a_out), oy = std::cos(a_out);
						if (std::fabs(oy) >= std::fabs(ox)) {
							(oy > 0 ? p.maxY : p.minY) = oy > 0 ? (std::min)(p.maxY, a_y) : (std::max)(p.minY, a_y);
						} else {
							(ox > 0 ? p.maxX : p.minX) = ox > 0 ? (std::min)(p.maxX, a_x) : (std::max)(p.minX, a_x);
						}
					};
					clip(f->doorX, f->doorY, f->outYaw);
					p.doors.push_back({ f->doorX, f->doorY, f->outYaw });
					for (const auto& d : EspIds::kMoreDoors) {
						if (d.shop != 255 && Shops::Forms(s.kind) == &EspIds::kShops[d.shop]) {
							clip(d.x, d.y, d.outYaw);
							p.doors.push_back({ d.x, d.y, d.outYaw });
						}
					}
				}
				p.z = z;
				p.hi = z - kUnder;                                                       // under its floor
				p.lo = (std::min)(p.hi, s.pos.z + static_cast<float>(bd.boundMin.z) + 8.0f);  // over the foot of its walls
				p.reach = std::clamp(s.groundReach, 0.0f, Shops::kMaxGroundReach);
				out.push_back(p);
			}
			return out;
		}

	}

	bool Install()
	{
		// the read: the one call followed by movzx ebp, al; or dword ptr [rdi+28h], 8
		const auto&                   text = REL::Module::get().segment(REL::Segment::textx);
		const auto*                   code = reinterpret_cast<const std::uint8_t*>(text.address());
		const std::size_t             size = text.size();
		static constexpr std::uint8_t kAfter[] = { 0x0F, 0xB6, 0xE8, 0x83, 0x4F, 0x28, 0x08 };
		std::uintptr_t                site = 0;
		int                           hits = 0;
		for (std::size_t i = 11; i + 5 + sizeof kAfter <= size; ++i) {
			if (code[i] == 0xE8 && code[i + 5] == 0x0F && std::memcmp(code + i + 5, kAfter, sizeof kAfter) == 0) {
				site = text.address() + i;
				++hits;
			}
		}
		const auto* at = reinterpret_cast<const std::uint8_t*>(site);
		// just before it: mov rcx, rdi; call (makes the data); mov rcx, rdi; (the read)
		static constexpr std::uint8_t kRcxRdi[] = { 0x48, 0x8B, 0xCF };
		if (hits != 1 || std::memcmp(at - 3, kRcxRdi, 3) != 0 || at[-8] != 0xE8 || std::memcmp(at - 11, kRcxRdi, 3) != 0) {
			spdlog::warn("Ground shaping: the game's land loading isn't as expected on this version ({} matches); off", hits);
			return false;
		}
		// LoadVertices: the function the read is in
		DWORD64 imageBase = 0;
		const auto* rf = ::RtlLookupFunctionEntry(static_cast<DWORD64>(site), &imageBase, nullptr);
		if (!rf) {
			spdlog::warn("Ground shaping: LoadVertices' start wasn't found; off");
			return false;
		}
		g_load = reinterpret_cast<LoadFn>(imageBase + rf->BeginAddress);
		g_read = reinterpret_cast<ReadFn>(SKSE::GetTrampoline().write_call<5>(site, &ReadHook));
		g_active = true;
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSMultiStreamInstanceTriShape[0] };
			AddInstances::func = vtbl.write_vfunc(0x39, AddInstances::thunk);
			AddGroup::func = vtbl.write_vfunc(0x3C, AddGroup::thunk);
			spdlog::info("Ground shaping: grass follows it (AddInstances, AddGroup)");
		}
		const auto base = REL::Module::get().base();
		spdlog::info("Ground shaping: on (LoadVertices {:X}, read at +{:X})", imageBase + rf->BeginAddress - base,
			site - (imageBase + rf->BeginAddress));
		return true;
	}

	bool Active() { return g_active; }

	// ---- settling now: a hop into a small room and straight back, so the game reads the ground again itself
	namespace
	{
		enum class Hop
		{
			kIdle,
			kRequested,  // (starts once the game is running: not from inside a menu)
			kAway,       // in the room: the ground outside is out of play
			kBack        // on the way back
		};
		Hop          g_hop = Hop::kIdle;
		float        g_hopTime = 0.0f;
		RE::FormID   g_backMarker = 0;
		RE::NiPoint3 g_backAngle;
		bool         g_purged = false;

		void ResetHop()
		{
			g_hop = Hop::kIdle;
			g_backMarker = 0;
		}

		void HopTick(float a_dt)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || g_hop == Hop::kIdle) {
				return;
			}
			g_hopTime += a_dt;
			switch (g_hop) {
			case Hop::kRequested:
				{
					auto* room = RE::TESForm::LookupByID<RE::TESObjectREFR>(World::Ours(EspIds::kSettleMarker));
					auto* cell = player->GetParentCell();
					if (!room || !cell || !cell->IsExteriorCell() || player->IsInCombat() || player->IsOnMount()) {
						World::Notify(Lang::T("The ground settles round it the next time this area loads (step inside and back out)"));
						g_hop = Hop::kIdle;
						return;
					}
					auto* back = World::Place(player, World::XMarker());
					if (!back) {
						g_hop = Hop::kIdle;
						return;
					}
					g_backMarker = back->GetFormID();
					g_backAngle = player->GetAngle();
					spdlog::info("Ground shaping: a moment away while the ground is read again");
					g_hop = Hop::kAway;
					g_hopTime = 0.0f;
					g_purged = false;
					player->MoveTo(room);
					return;
				}
			case Hop::kAway:
				{
					auto* cell = player->GetParentCell();
					if (!cell || cell->IsExteriorCell()) {
						if (g_hopTime > 20.0f) {
							spdlog::warn("Ground shaping: never got to the room; given up");
							g_hop = Hop::kBack;  // (back to where you were)
						}
						return;
					}
					if (g_hopTime < 0.3f) {
						return;  // (settled in)
					}
					if (!g_purged) {
						// the cells outside are buffered now: unloaded for good, so they come back loaded fresh
						g_purged = true;
						if (auto* tes = RE::TES::GetSingleton()) {
							tes->PurgeBufferedCells();
						}
						return;
					}
					auto* back = World::ByID(g_backMarker);
					if (!back) {
						spdlog::error("Ground shaping: the spot to come back to is gone");
						g_hop = Hop::kIdle;
						return;
					}
					g_hop = Hop::kBack;
					g_hopTime = 0.0f;
					player->MoveTo(back);
					return;
				}
			case Hop::kBack:
				{
					auto* cell = player->GetParentCell();
					if ((!cell || !cell->IsExteriorCell()) && g_hopTime < 20.0f) {
						return;
					}
					if (cell && cell->IsExteriorCell()) {
						player->SetAngle(g_backAngle);
					}
					if (auto* back = World::ByID(g_backMarker)) {
						World::Remove(back);
					}
					g_backMarker = 0;
					g_hop = Hop::kIdle;
					return;
				}
			default:
				return;
			}
		}
	}

	void AfterChange(int a_inPlay)
	{
		if (a_inPlay <= 0 || !Config::Get().shapeGround) {
			return;
		}
		if (Config::Get().settleNow && g_hop == Hop::kIdle) {
			g_hop = Hop::kRequested;
			g_hopTime = 0.0f;
		} else if (!Config::Get().settleNow) {
			World::Notify(Lang::T("The ground settles round it the next time this area loads (step inside and back out)"));
		}
	}

	std::string Stats()
	{
		const auto ns = g_grassNs.exchange(0), blades = g_grassBlades.exchange(0);
		const auto n = g_grassBatches.exchange(0);
		static int s_moved = 0;
		const int  now = g_grassMoved.load(), moved = now - s_moved;
		s_moved = now;
		std::size_t pads = 0;
		{
			std::lock_guard lk(g_padsMtx);
			pads = g_pads.size();
		}
		return fmt::format("; the grass hook (the game's loading threads): {} patch(es), {} blade(s), {} moved, {:.2f} ms all told; {} shop "
						   "footprint(s) shaping the ground",
			n, blades, moved, ns / 1e6, pads);
	}

	void Tick(float a_dt)
	{
		HopTick(a_dt);
		static bool  s_shape = Config::Get().shapeGround;
		float reaches = 0.0f;  // (any shop's reach changed on its Business page)
		for (const auto& sh : Shops::All()) {
			reaches += sh.groundReach * static_cast<float>(sh.id + 1);
		}
		static float s_reaches = reaches;
		static float s_wait = -1.0f;
		if (s_shape != Config::Get().shapeGround || s_reaches != reaches) {
			s_shape = Config::Get().shapeGround;
			s_reaches = reaches;
			s_wait = 0.6f;  // (a slider being dragged: once it settles)
		}
		if (s_wait >= 0.0f) {
			s_wait -= a_dt;
			if (s_wait < 0.0f) {
				Refresh();
			}
		}
	}

	namespace
	{
		void ResetHop();
	}

	void Clear()
	{
		ResetHop();
		{
			std::lock_guard lk(g_padsMtx);
			g_pads.clear();
		}
		std::lock_guard lk(g_shapedMtx);
		g_shaped.clear();
	}

	int Refresh()
	{
		Perf::Timed t("ground: working out which cells change");
		if (!g_active) {
			return 0;
		}
		auto pads = Config::Get().shapeGround ? PadsFromShops() : std::vector<Pad>{};
		{
			std::lock_guard lk(g_padsMtx);
			g_pads = pads;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ws = player ? player->GetWorldspace() : nullptr;
		if (!ws) {
			return 0;
		}
		int inPlay = 0;
		for (auto& entry : ws->cellMap) {
			auto* cell = entry.second;
			auto* land = cell ? cell->GetLand() : nullptr;
			auto* xy = cell ? cell->GetCoordinates() : nullptr;
			if (!land || !land->loadedData || !xy) {
				continue;  // (read, and shaped, when it's loaded)
			}
			bool needs = false;
			for (const auto& p : pads) {
				needs = needs || (p.worldspace == ws->GetFormID() && Touches(p, xy->cellX, xy->cellY));
			}
			bool was = false;
			{
				std::lock_guard lk(g_shapedMtx);
				was = g_shaped.contains(land->GetFormID());
			}
			if (needs || was) {
				++inPlay;  // loaded with ground that's now out of date (attached or buffered)
			}
		}
		if (inPlay) {
			spdlog::info("Ground shaping: {} shop pad(s); {} loaded cell(s) out of date until they're loaded fresh ({} grass blades fitted so far)",
				pads.size(), inPlay, g_grassMoved.load());
		}
		return inPlay;
	}

	void SetPads()
	{
		if (!g_active) {
			return;
		}
		auto pads = Config::Get().shapeGround ? PadsFromShops() : std::vector<Pad>{};
		std::lock_guard lk(g_padsMtx);
		g_pads = std::move(pads);
	}
}
