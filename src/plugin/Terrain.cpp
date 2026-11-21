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
// So: a hook on the one call to 18332 changes the heights it read before anything is built from them. Ground that's
// loaded and out of date is dropped with 18333 once its cell is out of play (buffered, not attached), so the game
// reads it again (shaped) when it comes back. Ground in play is never rebuilt: the game builds land collision on
// worker threads within its cell loading, and doing that outside it hung the game.
//
// None of it is looked up by address: the game's code is searched when the game starts, so it works on any version
// built the same way (checked against 1.5.97 and 1.7.104, where these functions are the same instruction for
// instruction). The read is the only call in the game followed by "movzx ebp, al; or dword ptr [rdi+28h], 8" (setting
// the land's loaded flag); just before it, "mov rcx, rdi; call" makes the data, and that function's first call is the
// unload (which clears that flag and frees loadedData). LoadVertices is the function the read is in.
namespace Terrain
{
	namespace
	{
		using ReadFn = bool (*)(RE::TESObjectLAND*);
		using UnloadFn = bool (*)(RE::TESObjectLAND*);
		using LoadFn = bool (*)(RE::TESObjectLAND*, bool, bool);
		ReadFn   g_read = nullptr;
		UnloadFn g_unload = nullptr;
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

		std::uintptr_t CallTarget(std::uintptr_t a_call)
		{
			return a_call + 5 + *reinterpret_cast<const std::int32_t*>(a_call + 1);
		}

		bool Has(const std::uint8_t* a_at, std::size_t a_len, std::initializer_list<std::uint8_t> a_bytes)
		{
			const std::vector<std::uint8_t> want(a_bytes);
			for (std::size_t i = 0; i + want.size() <= a_len; ++i) {
				if (std::memcmp(a_at + i, want.data(), want.size()) == 0) {
					return true;
				}
			}
			return false;
		}

		// (no C++ objects here: SEH)
		bool SafeUnload(RE::TESObjectLAND* a_land)
		{
			__try {
				g_unload(a_land);  // read again (and shaped) when the cell is next loaded
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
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
				float               z = s.pos.z + 2.0f;  // a stall stands on the ground
				if (const auto* f = Shops::Forms(s.kind)) {
					base = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(f->building));
					z = s.pos.z + f->doorZ;  // level with the doorstep
				} else if (const auto* st = Shops::StallFormsOf(s.kind)) {
					base = RE::TESForm::LookupByID<RE::TESBoundObject>(World::Ours(st->stall));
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
				p.z = z;
				out.push_back(p);
			}
			return out;
		}

		// Lands whose ground is out of date (a shop came, went or moved), waiting until they're out of play to be
		// read again: ground in play is never touched (its collision is built by the game's cell loading, on worker
		// threads, and pulling it out from under the running world can hang the game)
		std::set<RE::FormID> g_pending;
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
		const std::uintptr_t make = CallTarget(site - 8);
		// its first call: the unload (and dword ptr [rsi+28h], ~8 ... mov qword ptr [rsi+40h], 0)
		std::uintptr_t unload = 0;
		for (std::uintptr_t p = make; p < make + 0x80; ++p) {
			if (*reinterpret_cast<const std::uint8_t*>(p) == 0xE8) {
				const auto t = CallTarget(p);
				if (t >= text.address() && t < text.address() + size) {
					unload = t;
					break;
				}
			}
		}
		const auto* u = reinterpret_cast<const std::uint8_t*>(unload);
		if (!unload || !Has(u, 0x50, { 0x83, 0x66, 0x28, 0xF7 }) || !Has(u, 0x80, { 0x48, 0xC7, 0x46, 0x40, 0x00, 0x00, 0x00, 0x00 })) {
			spdlog::warn("Ground shaping: the land unload wasn't found on this version; off");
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
		g_unload = reinterpret_cast<UnloadFn>(unload);
		g_read = reinterpret_cast<ReadFn>(SKSE::GetTrampoline().write_call<5>(site, &ReadHook));
		g_active = true;
		const auto base = REL::Module::get().base();
		spdlog::info("Ground shaping: on (LoadVertices {:X}, read at +{:X}, unload {:X})", imageBase + rf->BeginAddress - base,
			site - (imageBase + rf->BeginAddress), unload - base);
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

		void ResetHop()
		{
			g_hop = Hop::kIdle;
			g_backMarker = 0;
		}

		void DropPending(bool a_all)
		{
			for (auto it = g_pending.begin(); it != g_pending.end();) {
				auto* land = RE::TESForm::LookupByID<RE::TESObjectLAND>(*it);
				auto* cell = land ? land->parentCell : nullptr;
				if (!land || !cell || !land->loadedData) {
					it = g_pending.erase(it);  // (read fresh, and shaped, when it's loaded)
					continue;
				}
				if (cell->cellState.get() != RE::TESObjectCELL::CellState::kUnattached) {
					++it;  // in play, or on its way in or out: later
					continue;
				}
				if (!SafeUnload(land)) {
					spdlog::error("Ground shaping: dropping cell {:08X}'s ground failed", cell->GetFormID());
				}
				it = g_pending.erase(it);
			}
			(void)a_all;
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
						World::Notify("The ground settles round it the next time this area loads (step inside and back out)");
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
					DropPending(true);
					if (!g_pending.empty() && g_hopTime < 3.0f) {
						return;  // (the cells outside still letting go)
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
			World::Notify("The ground settles round it the next time this area loads (step inside and back out)");
		}
	}

	void Tick(float a_dt)
	{
		HopTick(a_dt);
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
		// pending lands: once their cell is out of play (loaded, unattached), their data is dropped to be read again
		static float s_poll = 0.0f;
		if ((s_poll += a_dt) < 0.5f || g_pending.empty()) {
			return;
		}
		s_poll = 0.0f;
		DropPending(false);
	}

	namespace
	{
		void ResetHop();
	}

	void Clear()
	{
		ResetHop();
		g_pending.clear();
		{
			std::lock_guard lk(g_padsMtx);
			g_pads.clear();
		}
		std::lock_guard lk(g_shapedMtx);
		g_shaped.clear();
	}

	int Refresh()
	{
		if (!g_active) {
			return 0;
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
				needs = needs || (p.worldspace == ws->GetFormID() && Touches(p, blend, xy->cellX, xy->cellY));
			}
			bool was = false;
			{
				std::lock_guard lk(g_shapedMtx);
				was = g_shaped.contains(land->GetFormID());
			}
			if (needs || was) {
				g_pending.insert(land->GetFormID());
				inPlay += cell->IsAttached() ? 1 : 0;
			}
		}
		if (!g_pending.empty()) {
			spdlog::info("Ground shaping: {} shop pad(s); {} cell(s) to be read again ({} in play now)", pads.size(), g_pending.size(), inPlay);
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
