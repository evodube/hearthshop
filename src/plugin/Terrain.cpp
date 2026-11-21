// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Terrain.h"

#include "Config.h"
#include "EspIds.h"
#include "Shops.h"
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
// So: a hook on the one call to 18332 changes the heights it read before anything is built from them; and to change
// ground that's loaded, 18333 then LoadVertices again, as a cell's unload and load would.
namespace Terrain
{
	namespace
	{
		using ReadFn = bool (*)(RE::TESObjectLAND*);
		ReadFn g_read = nullptr;
		bool   g_active = false;

		std::mutex               g_padsMtx;  // (lands may be read off the main thread)
		std::vector<Pad>         g_pads;
		std::set<RE::FormID>     g_shaped;   // lands whose heights were changed when they were last read
		std::mutex               g_shapedMtx;

		constexpr float kCell = 4096.0f;
		constexpr float kQuad = 2048.0f;
		constexpr float kStep = 128.0f;
		constexpr int   kSide = 17;
		constexpr float kUnder = 6.0f;  // the ground stays this far below the doorstep (no flicker with the floor)

		float CenterOf(RE::TESObjectLAND::LoadedLandData* a_ld) { return *reinterpret_cast<float*>(&a_ld->unk49C0); }

		float Smooth(float a_t)
		{
			a_t = std::clamp(a_t, 0.0f, 1.0f);
			return a_t * a_t * (3.0f - 2.0f * a_t);
		}

		// How much of a pad a point of ground takes: 1 under the building, down to 0 a blend's distance away
		float Weight(const Pad& a_p, float a_x, float a_y, float a_blend)
		{
			const float s = std::sin(a_p.yaw), c = std::cos(a_p.yaw);
			const float dx = a_x - a_p.pos.x, dy = a_y - a_p.pos.y;
			const float lx = dx * c - dy * s, ly = dx * s + dy * c;  // into the building's axes (Shops' Offset, undone)
			const float ox = (std::max)({ a_p.minX - lx, 0.0f, lx - a_p.maxX });
			const float oy = (std::max)({ a_p.minY - ly, 0.0f, ly - a_p.maxY });
			const float d = std::sqrt(ox * ox + oy * oy);
			if (d <= 0.0f) {
				return 1.0f;
			}
			return a_blend > 0.0f ? Smooth(1.0f - d / a_blend) : 0.0f;
		}

		// The pad's reach, in world units (a circle round it, for quick tests)
		float Reach(const Pad& a_p, float a_blend)
		{
			const float hx = (std::max)(std::fabs(a_p.minX), std::fabs(a_p.maxX));
			const float hy = (std::max)(std::fabs(a_p.minY), std::fabs(a_p.maxY));
			return std::sqrt(hx * hx + hy * hy) + a_blend + kStep;
		}

		bool Touches(const Pad& a_p, float a_blend, int a_cx, int a_cy)
		{
			const float r = Reach(a_p, a_blend);
			const float x0 = a_cx * kCell, y0 = a_cy * kCell;
			const float nx = std::clamp(a_p.pos.x, x0, x0 + kCell), ny = std::clamp(a_p.pos.y, y0, y0 + kCell);
			return (nx - a_p.pos.x) * (nx - a_p.pos.x) + (ny - a_p.pos.y) * (ny - a_p.pos.y) <= r * r;
		}

		// The heights the game just read, shaped round the shops standing on them
		void Shape(RE::TESObjectLAND* a_land)
		{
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
			const float blend = Config::Get().groundBlend;
			std::vector<Pad> pads;
			{
				std::lock_guard lk(g_padsMtx);
				for (const auto& p : g_pads) {
					if (p.worldspace == ws->GetFormID() && Touches(p, blend, cx, cy)) {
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
					bool        any = false;
					for (int n = 0; n < kSide * kSide; ++n) {
						const float wx = qx + (n % kSide) * kStep, wy = qy + (n / kSide) * kStep;
						float       h = ld->heights[q][n] + mid;
						const float was = h;
						for (const auto& p : pads) {
							if (const float w = Weight(p, wx, wy, blend); w > 0.0f) {
								h += (p.z - kUnder - h) * w;
							}
						}
						if (h != was) {
							ld->heights[q][n] = h - mid;
							lo = (std::min)(lo, h);
							hi = (std::max)(hi, h);
							any = true;
						}
					}
					if (!any) {
						continue;
					}
					changed = true;
					// the light on it: normals from the new slope (within the quadrant; one-sided at its edges)
					auto H = [&](int r, int c) { return ld->heights[q][std::clamp(r, 0, kSide - 1) * kSide + std::clamp(c, 0, kSide - 1)]; };
					for (int r = 0; r < kSide; ++r) {
						for (int c = 0; c < kSide; ++c) {
							const float sx = (c > 0 && c < kSide - 1) ? 2.0f * kStep : kStep;
							const float sy = (r > 0 && r < kSide - 1) ? 2.0f * kStep : kStep;
							float       nx = -(H(r, c + 1) - H(r, c - 1)) / sx;
							float       ny = -(H(r + 1, c) - H(r - 1, c)) / sy;
							float       nz = 1.0f;
							const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
							nx /= len, ny /= len, nz /= len;
							auto& out = ld->normals[q][r * kSide + c];
							out.x = static_cast<std::int8_t>(std::lround(nx * 127.0f));
							out.y = static_cast<std::int8_t>(std::lround(ny * 127.0f));
							out.z = static_cast<std::int8_t>(std::lround(nz * 127.0f));
						}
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

		void UnloadData(RE::TESObjectLAND* a_land)
		{
			using func_t = bool (*)(RE::TESObjectLAND*);
			static REL::Relocation<func_t> func{ REL::ID(18333) };
			func(a_land);
		}

		// (no C++ objects here: SEH)
		bool SafeReload(RE::TESObjectLAND* a_land, bool a_attached)
		{
			__try {
				UnloadData(a_land);
				if (a_attached) {
					a_land->LoadVertices(true, true);  // read (and shaped) again, its mesh and collision rebuilt
				}
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		std::vector<Pad> PadsFromShops()
		{
			std::vector<Pad> out;
			for (const auto& s : Shops::All()) {
				if (s.packed) {
					continue;
				}
				auto* b = World::ByID(s.building);
				auto* base = b ? b->GetBaseObject() : nullptr;
				if (!b || !base || b->IsDisabled()) {
					continue;
				}
				Pad p;
				p.worldspace = s.worldspace;
				p.pos = b->GetPosition();
				p.yaw = b->GetAngleZ();
				const auto& bd = base->boundData;
				p.minX = bd.boundMin.x, p.minY = bd.boundMin.y, p.maxX = bd.boundMax.x, p.maxY = bd.boundMax.y;
				if (const auto* f = Shops::Forms(s.kind)) {
					p.z = p.pos.z + f->doorZ;  // level with the doorstep
				} else {
					p.z = p.pos.z + 2.0f;       // a stall stands on the ground
				}
				out.push_back(p);
			}
			return out;
		}
	}

	bool Install()
	{
		if (!REL::Module::IsSE()) {
			spdlog::info("Ground shaping: not on this game version yet (Skyrim SE 1.5.97 only)");
			return false;
		}
		// the call to 18332 in LoadVertices: E8 ?? ?? ?? ??, then movzx ebp, al; or dword ptr [rdi+28h], 8
		REL::Relocation<std::uintptr_t> fn{ RELOCATION_ID(18331, 18747) };
		const auto*                     b = reinterpret_cast<const std::uint8_t*>(fn.address());
		static constexpr std::uint8_t   kAfter[] = { 0x0F, 0xB6, 0xE8, 0x83, 0x4F, 0x28, 0x08 };
		std::uintptr_t                  site = 0;
		for (std::size_t i = 0; i + 12 < 0x180; ++i) {
			if (b[i] == 0xE8 && std::memcmp(b + i + 5, kAfter, sizeof kAfter) == 0) {
				site = fn.address() + i;
				break;
			}
		}
		if (!site) {
			spdlog::warn("Ground shaping: the land reading call wasn't where expected; off");
			return false;
		}
		g_read = reinterpret_cast<ReadFn>(SKSE::GetTrampoline().write_call<5>(site, &ReadHook));
		g_active = true;
		spdlog::info("Ground shaping: hooked (LoadVertices+{:X})", site - fn.address());
		return true;
	}

	bool Active() { return g_active; }

	void Tick(float a_dt)
	{
		static bool  s_shape = Config::Get().shapeGround;
		static float s_blend = Config::Get().groundBlend;
		static float s_wait = -1.0f;
		if (s_shape != Config::Get().shapeGround || s_blend != Config::Get().groundBlend) {
			s_shape = Config::Get().shapeGround;
			s_blend = Config::Get().groundBlend;
			s_wait = 0.6f;  // (a slider being dragged: once it settles)
		}
		if (s_wait >= 0.0f) {
			s_wait -= a_dt;
			if (s_wait < 0.0f) {
				Refresh();
			}
		}
	}

	void Clear()
	{
		{
			std::lock_guard lk(g_padsMtx);
			g_pads.clear();
		}
		std::lock_guard lk(g_shapedMtx);
		g_shaped.clear();
	}

	void Refresh()
	{
		if (!g_active) {
			return;
		}
		auto pads = Config::Get().shapeGround ? PadsFromShops() : std::vector<Pad>{};
		const float blend = Config::Get().groundBlend;
		{
			std::lock_guard lk(g_padsMtx);
			g_pads = pads;
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* ws = player ? player->GetWorldspace() : nullptr;
		if (!ws) {
			return;  // indoors: the ground outside is read again when you go out
		}
		int reloaded = 0, dropped = 0;
		for (auto& entry : ws->cellMap) {
			auto* cell = entry.second;
			auto* land = cell ? cell->GetLand() : nullptr;
			auto* xy = cell ? cell->GetCoordinates() : nullptr;
			if (!land || !land->loadedData || !xy) {
				continue;
			}
			bool needs = false;
			for (const auto& p : pads) {
				needs = needs || (p.worldspace == ws->GetFormID() && Touches(p, blend, xy->cellX, xy->cellY));
			}
			bool was = false;
			{
				std::lock_guard lk(g_shapedMtx);
				was = g_shaped.contains(land->GetFormID());
			}
			if (!needs && !was) {
				continue;
			}
			const bool attached = cell->IsAttached();
			if (!SafeReload(land, attached)) {
				spdlog::error("Ground shaping: reloading cell {},{} failed", xy->cellX, xy->cellY);
			} else if (attached) {
				++reloaded;
			} else {
				++dropped;  // read again when it's next loaded
			}
		}
		if (reloaded || dropped) {
			spdlog::info("Ground shaping: {} shop pad(s); {} cell(s) of ground rebuilt, {} to be read again", pads.size(), reloaded, dropped);
		}
	}
}
