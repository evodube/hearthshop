// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Placement.h"

#include "Config.h"
#include "Customers.h"
#include "Display.h"
#include "Goods.h"

#include <tuple>
#include "EspIds.h"
#include "Ledger.h"
#include "Overlay.h"
#include "Shops.h"
#include "Terrain.h"
#include "Perf.h"
#include "World.h"
#include "Workshop.h"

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
			int                 shopId = 0;    // MoveShop
			bool                fresh = false; // MoveShop: a packed shop being set up (cancel packs it again)
			float               turn = 0.0f;   // added to the facing (radians)
			float               raise = 0.0f;  // up (+) or down from the ground (units)
			float               push = 0.0f;   // further away (+) or nearer (the wheel)
			RE::NiPoint3        last;          // where it was last frame (if the ground can't be found, it stays there)
			RE::NiPoint3        oldPos;        // a moved piece's, to put back on cancel
			float               oldYaw = 0.0f;
			bool                valid = false; // the spot is usable (on the ground, inside the shop)
			bool                looking = false;  // looking around it: it stays put, the camera's free
			bool                arriving = false; // a packed shop on its way over (hidden until it's in your cell)
			float               age = 0.0f;       // seconds since placing began (a click in the first moment isn't one)
			RE::NiPoint3        heldPos;       // (where it was when looking began, and its turn and height then)
			float               heldYaw = 0.0f, heldTurn = 0.0f, heldRaise = 0.0f;
			bool                good = false;   // a good (new from storage, or one put out being moved): small, held still
			float               tilt = 0.0f;    // a good turned end over end (quarter turns about its own X: the flip key)
			float               oldTilt = 0.0f;
			float               roll = 0.0f;    // a good turned over on its side (quarter turns about its own Y: the side flip key)
			float               oldRoll = 0.0f;
			bool                onBoard = false;  // a good snapped onto a board of a shelf, table or case (this frame)
			float               slopeX = 0.0f, slopeY = 0.0f;  // a good on a slanted board: tipped to lie along it
			bool                fineTurn = false; // turned a degree at a time: its facing isn't snapped to 15 degrees
			RE::NiAVObject*     ghost = nullptr;  // (the 3D made to touch nothing: done again if it's loaded anew)
			bool                wall = false;     // made to hang on a wall (wall candles, sconces, Wall Hangers): it snaps to one
			bool                ceiling = false;  // made to hang from a ceiling (chandeliers): it snaps up to the one above
			bool                rug = false;      // a rug: on the floor itself, never on the furniture over it
			bool                outside = false;  // furnishing a shop's yard, outside
			float               scale = 1.0f;     // its size (furniture and decorations: the scale keys)
			float               wallTurn = 0.0f;  // (on a wall: turned from facing straight out)
			Display::Board      board;
			float               boardLy = 0.0f;   // (how far back on it)
			bool                still = false;  // (its physics held: keyframed, once its 3D was in)
			std::string         why;            // (a good: how its height was found this frame, for the log as it's put down)
			std::string         aimWhy;         // (what the aim and the ray down hit this frame, for the log when it jumps)
			bool                        fromStorage = false;  // (a good taken out to be placed as itself: back into storage if cancelled)
			std::optional<RE::NiPoint3> shown;      // (a good: where it shows, kept through a frame or two elsewhere)
			float                       shownYaw = 0.0f;
			std::optional<RE::NiPoint3> candidate;  // (somewhere else it's aimed: taken once it holds three frames)
			int                         candidateFrames = 0;
		};
		std::optional<Preview> g_preview;
		// how each kind of thing was last put down (its turn, its flip): the next one comes to hand the same way
		struct Turned
		{
			float turn = 0.0f, tilt = 0.0f;
			bool  fine = false;
			float scale = 1.0f;
			float roll = 0.0f;
		};
		std::map<RE::FormID, Turned> g_lastTurn;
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
		// snapping to the grid and to 15 degrees: on (Settings), unless the free key's held (fine adjustments)
		bool GridSnap() { return Config::Get().snap && !Config::IsHeld(Config::Get().freeKey); }

		// A shop is turned so its front door faces you (the way out of it, relative to the building)
		// Which way its front is turned from +Y in its model (about the vertical, clockwise from above as the game
		// turns things): taken off its facing as it's put in your hand, so its front comes to you. A shop's door; a
		// piece's front as its picture is drawn (PicturePose: shelves, cupboards, chests and clutter face -Y,
		// furniture you sit or work at +Y, a wall piece away from its wall); a good, as it is
		float DoorOut(const Preview& a_p)
		{
			if (a_p.purpose == Purpose::Building || a_p.purpose == Purpose::MoveShop) {
				const auto* f = Shops::Forms(a_p.kind);
				return f ? f->outYaw : 0.0f;
			}
			float tilt, roll, turn;
			return !a_p.good && PicturePose(a_p.base, tilt, roll, turn) ? turn : 0.0f;
		}

		// a preview put somewhere this frame: turned about the vertical, and (a good) tipped over as flipped
		void Put(const Preview& a_p, RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, float a_yaw)
		{
			if (a_p.good || std::fabs(a_p.tilt) > 0.01f || std::fabs(a_p.roll) > 0.01f) {
				World::MoveRefAngled(a_ref, a_pos, RE::NiPoint3(a_p.tilt + a_p.slopeX, a_p.roll + a_p.slopeY, a_yaw));
			} else {
				World::MoveRef(a_ref, a_pos, a_yaw);
			}
		}

		// how far below its origin its lowest point is, tipped over as it is (a flipped good stands on its top)
		// Jewelry (a necklace, a ring, a circlet): its record's box is often flat or off, and a necklace's chain hangs
		// well below its origin: sat on a case's bed by that box, it went under the bed. Its model's parts as loaded:
		// the lowest any reaches, from its origin (their bounding spheres: a little high, never under)
		bool IsJewelry(const RE::TESBoundObject* a_b)
		{
			const auto* a = a_b ? a_b->As<RE::TESObjectARMO>() : nullptr;
			using S = RE::BGSBipedObjectForm::BipedObjectSlot;
			// (not a helmet: it takes the circlet's place too)
			return a && !a->IsLightArmor() && !a->IsHeavyArmor() && !a->HasPartOf(S::kHead) && !a->HasPartOf(S::kHair) &&
			       (a->HasPartOf(S::kAmulet) || a->HasPartOf(S::kRing) || a->HasPartOf(S::kCirclet));
		}

		float JewelLow(const RE::TESBoundObject* a_b, RE::TESObjectREFR* a_ref, float a_low)
		{
			auto* root = a_ref && IsJewelry(a_b) ? a_ref->Get3D() : nullptr;
			if (!root) {
				return a_low;
			}
			const float oz = root->world.translate.z;  // (the same frame as its parts' bounds)
			float       low = a_low;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_g) {
				if (a_g && a_g->worldBound.radius > 0.0f) {
					low = (std::min)(low, a_g->worldBound.center.z - a_g->worldBound.radius - oz);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return (std::max)(low, a_low - 40.0f);  // (never more than that below its box: a stray part)
		}

		// The bottom of a good as it really is: its collision as it stands (the game's own shape for it, close round the
		// model), from its origin. The record's box often reaches lower than the thing, and seated by it things floated
		// a little over shelves, tables, counters and cases. No collision (a few things have none): jewelry by its
		// model's parts, else the box
		// ---- a thing's very lowest point: from its model's own vertices (as loaded: the game keeps a copy of each
		// shape's), turned and placed as it stands. Its collision and its record's box both only roughly follow its
		// shape: by them a tomato, a haunch of meat, a sack of flour sat in the air or sank in. Skinned and changing
		// shapes have none to read: those go by collision or box
		float HalfToF(std::uint16_t a_h)
		{
			const std::uint32_t sign = (a_h & 0x8000u) << 16;
			const std::uint32_t exp = (a_h >> 10) & 0x1Fu;
			const std::uint32_t man = a_h & 0x3FFu;
			std::uint32_t       bits = 0;
			if (exp == 0) {
				float f = static_cast<float>(man) / 1024.0f / 16384.0f;  // (subnormal: tiny)
				return (a_h & 0x8000u) ? -f : f;
			} else if (exp == 31) {
				bits = sign | 0x7F800000u;
			} else {
				bits = sign | ((exp + 112) << 23) | (man << 13);
			}
			float f;
			std::memcpy(&f, &bits, 4);
			return f;
		}

		// (plain: nothing to undo if reading the copy faults, it just says no) every point, into the model's own frame
		bool ReadPoints(const std::uint8_t* a_raw, std::uint32_t a_count, std::uint32_t a_stride, bool a_full, const float a_m[9], float a_scale,
			const float a_t[3], float* a_out)
		{
			__try {
				for (std::uint32_t i = 0; i < a_count; ++i) {
					const std::uint8_t* v = a_raw + static_cast<std::size_t>(i) * a_stride;
					float               x, y, z;
					if (a_full) {
						std::memcpy(&x, v, 4), std::memcpy(&y, v + 4, 4), std::memcpy(&z, v + 8, 4);
					} else {
						std::uint16_t h[3];
						std::memcpy(h, v, 6);
						x = HalfToF(h[0]), y = HalfToF(h[1]), z = HalfToF(h[2]);
					}
					for (int r = 0; r < 3; ++r) {
						a_out[i * 3 + r] = (a_m[r * 3] * x + a_m[r * 3 + 1] * y + a_m[r * 3 + 2] * z) * a_scale + a_t[r];
					}
				}
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		// A model's points in its own frame (its root's: the shapes' own placing within it), read once a kind (from
		// the first of it loaded), a few thousand at most. Worked out from the model's own parts, not from where its
		// 3D is in the world this frame: by that, the preview's height and its lowest point chased each other each
		// frame, and a feather on a shelf flickered
		std::map<RE::FormID, std::vector<RE::NiPoint3>> g_points;
		std::set<RE::FormID>                            g_noPoints;

		std::string g_shapesSaid;  // (the shapes read or left out, for the log once a model's read)

		void GatherPoints(RE::NiAVObject* a_o, const RE::NiTransform& a_parent, std::vector<RE::NiPoint3>& a_out, bool& a_bad, int a_depth)
		{
			if (!a_o || a_bad || a_depth > 24 || a_o->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
				return;
			}
			const RE::NiTransform w = a_depth == 0 ? RE::NiTransform() : a_parent * a_o->local;  // (the root's own: where it's put)
			if (auto* node = a_o->AsNode()) {
				for (auto& c : node->GetChildren()) {
					GatherPoints(c.get(), w, a_out, a_bad, a_depth + 1);
				}
				return;
			}
			auto* g = a_o->AsGeometry();
			auto* tri = a_o->AsTriShape();
			if (!g || !tri) {
				return;
			}
			auto& gd = g->GetGeometryRuntimeData();
			// (a glow or other effect drawn round it, and anything hidden, is no part of where it rests: a soul gem's
			// glow reached well past the gem, and on it the gem sat in the air)
			if (a_o->GetAppCulled() || (gd.shaderProperty && ::netimmerse_cast<RE::BSEffectShaderProperty*>(gd.shaderProperty.get()))) {
				g_shapesSaid += fmt::format("{}'{}' left out ({})", g_shapesSaid.empty() ? "" : ", ", a_o->name.c_str() ? a_o->name.c_str() : "",
					a_o->GetAppCulled() ? "hidden" : "an effect");
				return;
			}
			// A skinned shape (a pheasant's or a chicken's breast, made as a dead animal's part) keeps its vertices with
			// its skin: all its pieces share the first's buffer. As made (its bones as they rest)
			const std::uint8_t*  raw = gd.rendererData ? gd.rendererData->rawVertexData : nullptr;
			auto                 desc = gd.vertexDesc;
			std::uint32_t        n = tri->GetTrishapeRuntimeData().vertexCount;
			// (a skinned shape, a pheasant's or a chicken's breast made as a dead animal's part, is drawn by its bones:
			// its skin's own vertices, read in 0.16.1, gave its bottom at its origin, and on that it sat sunk in. Not read)
			if (gd.skinInstance || a_o->AsDynamicTriShape() || !raw) {
				a_bad = true;  // (a shape we can't read: its lowest unknown)
				return;
			}
			std::uint64_t bits = 0;
			std::memcpy(&bits, &desc, sizeof bits);
			const std::uint32_t stride = static_cast<std::uint32_t>(bits & 0xF) * 4;
			if (stride < 6 || n == 0) {
				return;
			}
			using A = RE::BSGraphics::Vertex;
			bool       full = desc.HasFlag(A::VF_FULLPREC);
			const bool hasUv = desc.HasFlag(A::VF_UV), hasN = desc.HasFlag(A::VF_NORMAL);
			if (const std::uint32_t next = hasUv ? desc.GetAttributeOffset(A::VA_TEXCOORD0) : hasN ? desc.GetAttributeOffset(A::VA_NORMAL) : stride;
				next >= 16) {
				full = true;
			} else if (next == 8) {
				full = false;
			}
			float m[9];
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					m[r * 3 + c] = w.rotate.entry[r][c];
				}
			}
			const float         t[3] = { w.translate.x, w.translate.y, w.translate.z };
			std::vector<float>  pts(static_cast<std::size_t>(n) * 3);
			if (!ReadPoints(raw, n, stride, full, m, w.scale, t, pts.data())) {
				a_bad = true;
				return;
			}
			const std::uint32_t step = (std::max)(1u, n / 3000u);
			for (std::uint32_t i = 0; i < n; i += step) {
				a_out.emplace_back(pts[i * 3], pts[i * 3 + 1], pts[i * 3 + 2]);
			}
		}

		const std::vector<RE::NiPoint3>* PointsOf(const RE::TESBoundObject* a_b, RE::TESObjectREFR* a_ref)
		{
			if (!a_b) {
				return nullptr;
			}
			const auto id = a_b->GetFormID();
			if (auto it = g_points.find(id); it != g_points.end()) {
				return &it->second;
			}
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			if (!root || g_noPoints.count(id)) {
				return nullptr;
			}
			std::vector<RE::NiPoint3> pts;
			bool                      bad = false;
			g_shapesSaid.clear();
			GatherPoints(root, RE::NiTransform(), pts, bad, 0);
			float lo = 1e9f, hi = -1e9f;
			for (const auto& q : pts) {
				lo = (std::min)(lo, q.z);
				hi = (std::max)(hi, q.z);
			}
			spdlog::info("[goods] {}'s model read: {} points, {:.1f} to {:.1f} up from its origin{}{}{}", a_b->GetName(), pts.size(), lo, hi,
				bad ? " (a shape it couldn't read: not used)" : "", g_shapesSaid.empty() ? "" : "; ", g_shapesSaid);
			if (bad || pts.empty()) {
				g_noPoints.insert(id);
				return nullptr;
			}
			return &(g_points[id] = std::move(pts));
		}

		// a soul gem's model standing (taller than it's long), by its model's points (once read): false if not read yet
		bool GemStands(const RE::TESBoundObject* a_b, bool& a_stands)
		{
			const auto it = a_b ? g_points.find(a_b->GetFormID()) : g_points.end();
			if (it == g_points.end() || it->second.empty()) {
				return false;
			}
			RE::NiPoint3 lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
			for (const auto& q : it->second) {
				lo = { (std::min)(lo.x, q.x), (std::min)(lo.y, q.y), (std::min)(lo.z, q.z) };
				hi = { (std::max)(hi.x, q.x), (std::max)(hi.y, q.y), (std::max)(hi.z, q.z) };
			}
			a_stands = hi.z - lo.z > (std::max)(hi.x - lo.x, hi.y - lo.y);
			return true;
		}

		// its lowest point, below its origin, turned as it'll stand (flipped, on its side, on a slope; its size)
		bool MeshLow(const RE::TESBoundObject* a_b, RE::TESObjectREFR* a_ref, float a_tilt, float a_roll, float a_scale, float& a_rel)
		{
			const auto* pts = PointsOf(a_b, a_ref);
			if (!pts) {
				return false;
			}
			RE::NiMatrix3 m;
			m.EulerAnglesToAxesZXY(a_tilt, a_roll, 0.0f);  // (the turn about the vertical leaves its height alone)
			float low = 1e9f;
			for (const auto& p : *pts) {
				low = (std::min)(low, (m.entry[2][0] * p.x + m.entry[2][1] * p.y + m.entry[2][2] * p.z) * a_scale);
			}
			if (!std::isfinite(low)) {
				return false;
			}
			a_rel = low;
			return true;
		}

		// (how GoodLow last found a good's bottom: for the log as it's put down)
		std::string g_lowHow;

		// any of its shapes drawn by bones
		bool Skinned(RE::NiAVObject* a_root)
		{
			bool skinned = false;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_g) {
				if (a_g && a_g->GetGeometryRuntimeData().skinInstance) {
					skinned = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return skinned;
		}

		void RecordOrModelBox(const RE::TESBoundObject* a_b, float a_mn[3], float a_mx[3], bool* a_model);

		// a body's own shape, where it stands now, tight round it. (GetAabbWorldspace is the broadphase's box: grown
		// round the shape for its motion. A spell tome's came 12 under it, and on that every tome sat high)
		void TightAabb(RE::bhkRigidBody* a_body, RE::hkAabb& a_box)
		{
			auto* hk = a_body ? static_cast<RE::hkpEntity*>(a_body->referencedObject.get()) : nullptr;
			const auto* shape = hk ? hk->GetShape() : nullptr;
			if (shape) {
				shape->GetAabbImpl(hk->motion.motionState.transform, 0.0f, a_box);
			} else {
				a_body->GetAabbWorldspace(a_box);
			}
		}

		float GoodLow(const RE::TESBoundObject* a_b, RE::TESObjectREFR* a_ref, float a_box, float a_tilt = 0.0f, float a_roll = 0.0f)
		{
			auto* root = a_ref ? a_ref->Get3D() : nullptr;
			// its own shape's lowest point: sat right on the board (a sane one: not far off its box)
			float meshRel = 0.0f;
			const bool mesh = MeshLow(a_b, a_ref, a_tilt, a_roll, root ? root->local.scale : 1.0f, meshRel);
			// (or its record's box nowhere near its model: the box's bottom off the model's own height by more than a
			// hand's width. A mod's Fishing Boots' box goes 117 under them, their model 0.6: by the box they sat in
			// the air over the shelf, its model's points "too far off" it)
			bool boxWrong = false;
			if (mesh) {
				PointsOf(a_b, a_ref);  // (read, if not yet)
				float bmn[3], bmx[3];
				RecordOrModelBox(a_b, bmn, bmx, &boxWrong);
			}
			if (mesh && (std::fabs(meshRel - a_box) < 60.0f || boxWrong)) {
				g_lowHow = fmt::format("its model's points at scale {:.3f} (3D {}): {:.1f} (its box: {:.1f}{})", root ? root->local.scale : 1.0f,
					root ? "in" : "not in yet", meshRel, a_box, boxWrong ? ", nowhere near its model" : "");
				return meshRel;
			}
			if (root) {
				const float inv = RE::bhkWorld::GetWorldScaleInverse();
				float       low = 1e9f, high = -1e9f;
				RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_c) {
					auto* body = a_c && a_c->body ? ::netimmerse_cast<RE::bhkRigidBody*>(a_c->body.get()) : nullptr;
					if (body) {
						RE::hkAabb box;
						TightAabb(body, box);
						alignas(16) float mn[4]{}, mx[4]{};
						_mm_store_ps(mn, box.min.quad);
						_mm_store_ps(mx, box.max.quad);
						low = (std::min)(low, mn[2] * inv);
						high = (std::max)(high, mx[2] * inv);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				const float rel = low - root->world.translate.z;
				// (a sane one: some height to it, and not far off the box: a stray part or a stale transform else)
				if (high - low > 0.5f && std::isfinite(rel) && std::fabs(rel - a_box) < 40.0f && Skinned(root)) {
					// skinned (drawn by its bones, so its model can't be read): by its collision, all there is of its shape.
					// The box of a pheasant's breast starts at its origin, and by it the breast sat sunk 3 into the board
					g_lowHow = fmt::format("its collision, {:.1f} (skinned: its model not read; its box {:.1f})", rel, a_box);
					return rel;
				}
				if (high - low > 0.5f && std::isfinite(rel) && std::fabs(rel - a_box) < 40.0f) {
					// (both its collision and its record's box reach at least as low as the thing itself: the higher of the
					// two is the nearer. A haunch of meat's collision hangs well under it, and it sat in the air on it)
					g_lowHow = fmt::format("its collision: {:.1f}, its box {:.1f}: the higher, {:.1f} ({})", rel, a_box, (std::max)(rel, a_box),
						mesh ? fmt::format("its model's points, {:.1f}, too far off its box", meshRel) : std::string("its model unreadable: skinned, or not loaded"));
					return (std::max)(rel, a_box);
				}
			}
			const float j = JewelLow(a_b, a_ref, a_box);
			g_lowHow = fmt::format("{}: {:.1f} ({}; {})", IsJewelry(a_b) ? "jewelry, its parts" : "its record's box", j,
				mesh ? fmt::format("its model's points, {:.1f}, too far off", meshRel) : std::string("its model unreadable"),
				root ? "its collision no good" : "no 3D yet");
			return j;
		}

		void ItemBox(const RE::TESBoundObject* a_b, float a_tilt, float a_turn, float a_lo[3], float a_hi[3], float a_roll = 0.0f);

		float Bottom(const Preview& a_p);

		// A piece of furniture's lowest point, from its origin: its model's own (once read), where its record's box is off
		// it. (The workstations' records, a forge, an oven, a tanning rack, are boxes round more or less than the thing:
		// stood on their box's bottom, they floated or sank into the floor)
		float FurnitureLow(const Preview& a_p, RE::TESObjectREFR* a_ref)
		{
			const float box = Bottom(a_p);
			float       mesh = 0.0f;
			if (!MeshLow(a_p.base, a_ref, a_p.tilt, a_p.roll, a_p.scale, mesh) || std::fabs(mesh - box) < 1.0f || std::fabs(mesh - box) > 200.0f) {
				return box;
			}
			static std::set<RE::FormID> s_said;
			if (s_said.insert(a_p.base->GetFormID()).second) {
				spdlog::info("Placing: {} stands on its model's lowest point, {:.1f} from its origin (its record's box says {:.1f})",
					a_p.base->GetName() ? a_p.base->GetName() : "?", mesh, box);
			}
			return mesh;
		}

		float Bottom(const Preview& a_p)
		{
			const auto& bd = a_p.base->boundData;
			if (std::fabs(a_p.tilt) < 0.01f && std::fabs(a_p.roll) < 0.01f) {
				return static_cast<float>(bd.boundMin.z) * a_p.scale;
			}
			float lo[3], hi[3];
			ItemBox(a_p.base, a_p.tilt, 0.0f, lo, hi, a_p.roll);  // (its z once flipped and turned on its side)
			return lo[2] * a_p.scale;
		}

		// Where the preview goes this frame: along the camera's line, then down to the ground
		// Where the preview goes this frame. A shop: straight ahead of you, its near side Config's distance away
		// (10 m), on the ground there. Furniture: where you look, on what's there. Both flat (only ever turned about the
		// vertical), raised or lowered by the player, pushed nearer or further with the wheel.
		// a thing's box, turned as it would stand on a board (tipped over by a_tilt, turned a_turn from the furniture)
		// A good's box: its record's, or (that box nowhere near its model, its model's points read) its model's own.
		// The Miner's Boots' record box sits 190 to one side of them and 37 up: fitted by it to a board, they found
		// none (never snapped); the Fishing Boots' reaches 117 under them
		void RecordOrModelBox(const RE::TESBoundObject* a_b, float a_mn[3], float a_mx[3], bool* a_model)
		{
			const auto& bd = a_b->boundData;
			a_mn[0] = bd.boundMin.x, a_mn[1] = bd.boundMin.y, a_mn[2] = bd.boundMin.z;
			a_mx[0] = bd.boundMax.x, a_mx[1] = bd.boundMax.y, a_mx[2] = bd.boundMax.z;
			if (a_model) {
				*a_model = false;
			}
			const auto* pts = PointsOf(a_b, nullptr);
			if (!pts || pts->empty()) {
				return;
			}
			float pl[3] = { 1e9f, 1e9f, 1e9f }, ph[3] = { -1e9f, -1e9f, -1e9f };
			for (const auto& q : *pts) {
				const float v[3] = { q.x, q.y, q.z };
				for (int r = 0; r < 3; ++r) {
					pl[r] = (std::min)(pl[r], v[r]), ph[r] = (std::max)(ph[r], v[r]);
				}
			}
			bool off = false;
			for (int r = 0; r < 3; ++r) {
				off = off || a_mn[r] > ph[r] + 30.0f || a_mx[r] < pl[r] - 30.0f || a_mn[r] < pl[r] - 60.0f || a_mx[r] > ph[r] + 60.0f;
			}
			if (off) {
				for (int r = 0; r < 3; ++r) {
					a_mn[r] = pl[r], a_mx[r] = ph[r];
				}
				if (a_model) {
					*a_model = true;
				}
			}
		}

		void ItemBox(const RE::TESBoundObject* a_b, float a_tilt, float a_turn, float a_lo[3], float a_hi[3], float a_roll)
		{
			float bmn[3], bmx[3];
			RecordOrModelBox(a_b, bmn, bmx, nullptr);
			struct
			{
				struct
				{
					float x, y, z;
				} boundMin, boundMax;
			} bd{ { bmn[0], bmn[1], bmn[2] }, { bmx[0], bmx[1], bmx[2] } };
			RE::NiMatrix3 m;
			m.EulerAnglesToAxesZXY(a_tilt, a_roll, a_turn);
			for (int r = 0; r < 3; ++r) {
				a_lo[r] = 1e9f;
				a_hi[r] = -1e9f;
			}
			for (int k = 0; k < 8; ++k) {
				const float v[3] = { static_cast<float>((k & 1) ? bd.boundMax.x : bd.boundMin.x), static_cast<float>((k & 2) ? bd.boundMax.y : bd.boundMin.y),
					static_cast<float>((k & 4) ? bd.boundMax.z : bd.boundMin.z) };
				for (int r = 0; r < 3; ++r) {
					const float t = m.entry[r][0] * v[0] + m.entry[r][1] * v[1] + m.entry[r][2] * v[2];
					a_lo[r] = (std::min)(a_lo[r], t);
					a_hi[r] = (std::max)(a_hi[r], t);
				}
			}
		}

		// a good put out on the same board, where it is along it (its middle, its width, how far back)
		struct OnBoard
		{
			float c, w, y;
			float lift = 0.0f;  // (how far its bottom stands off the board: raised or lowered with the arrow keys)
		};
		std::vector<OnBoard> GoodsOn(const Display::Board& a_b, const RE::TESObjectREFR* a_self)
		{
			std::vector<OnBoard> out;
			auto*                s = Shops::Current();
			if (!s) {
				return out;
			}
			for (const auto& g : s->goods) {
				auto* r = World::ByID(g.ref);
				auto* gb = r ? r->GetBaseObject() : nullptr;
				if (!r || !gb || r == a_self || g.on != a_b.shelf) {
					continue;
				}
				float      lo[3], hi[3];
				const auto ra = World::OurAngles(r->GetAngle());  // (its turn our way: the reference keeps the game's)
				ItemBox(gb, ra.x, ra.z - a_b.yaw, lo, hi, ra.y);
				// (its bottom by its real shape: one raised or lowered with the arrow keys is still on this board)
				const float low = GoodLow(gb, r, lo[2], ra.x, ra.y);
				const float lift = r->GetPosition().z + low - a_b.z;
				if (lift < -12.0f || lift > 30.0f) {
					continue;  // (another board, or stacked)
				}
				float gx, gy;
				a_b.ToLocal(r->GetPosition(), gx, gy);
				out.push_back({ gx + (lo[0] + hi[0]) * 0.5f, hi[0] - lo[0], gy, lift });
			}
			return out;
		}

		// A good aimed at a shelf, table or case of yours: onto the board under the crosshair, lined up with the
		// furniture (to the back of a narrow shelf), beside a good already there if it's close, or on top of one of the
		// same if it's flat (a stack)
		// The planks of a shelf's board, front to back, where a thing stands (a board read as one can be two or three
		// planks with gaps between): (from, to) in the furniture's depth. Rays straight down, past goods on it.
		std::vector<std::pair<float, float>> Planks(const Display::Board& a_b, float a_lx, RE::TESObjectREFR* a_self)
		{
			static std::map<std::tuple<RE::FormID, int, int, int, int>, std::vector<std::pair<float, float>>> s_cache;
			auto*      shelf = World::ByID(a_b.shelf);
			const auto key = std::make_tuple(a_b.shelf, static_cast<int>(a_b.z), static_cast<int>(a_lx / 12.0f),
				shelf ? static_cast<int>(shelf->GetPosition().x) : 0, shelf ? static_cast<int>(shelf->GetPosition().y) : 0);
			if (const auto it = s_cache.find(key); it != s_cache.end()) {
				return it->second;
			}
			std::vector<std::pair<float, float>> out;
			if (!shelf) {
				return out;
			}
			const float step = 1.5f;
			float       start = 0.0f;
			bool        in = false;
			for (float y = a_b.y0; y <= a_b.y1 + 0.01f; y += step) {
				const RE::NiPoint3 c = a_b.ToWorld(a_lx, y, a_b.z);
				RE::NiPoint3       from = c + RE::NiPoint3(0, 0, 10.0f);
				const RE::NiPoint3 to = c - RE::NiPoint3(0, 0, 6.0f);
				bool               on = false;
				for (int k = 0; k < 6; ++k) {
					World::Hit h;
					if (!World::Ray(from, to, h, a_self)) {
						break;
					}
					if (h.ref == shelf) {
						on = h.normal.z > 0.5f;
						break;
					}
					if (h.ref && Goods::IsGood(h.ref)) {
						from = h.point - RE::NiPoint3(0, 0, 0.5f);  // (past what's on it)
						continue;
					}
					break;
				}
				if (on && !in) {
					start = y;
					in = true;
				} else if (!on && in) {
					if (y - step - start >= 4.0f) {
						out.push_back({ start, y - step });
					}
					in = false;
				}
			}
			if (in && a_b.y1 - start >= 4.0f) {
				out.push_back({ start, a_b.y1 });
			}
			if (s_cache.size() > 512) {
				s_cache.clear();
			}
			s_cache[key] = out;
			return out;
		}

		// ---- a piece's parts (EspIds::kCompanions): a lamp post's light up at its lantern, a fire pit's flames and
		// firelight. Placed with it (turned and sized as it is), taken away when it's moved or put away
		void RemoveParts(Shops::Shop& a_s, RE::FormID a_piece)
		{
			if (const auto it = a_s.parts.find(a_piece); it != a_s.parts.end()) {
				for (const auto id : it->second) {
					World::Remove(World::ByID(id));
				}
				a_s.parts.erase(it);
			}
		}

		void PlaceParts(Shops::Shop& a_s, RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return;
			}
			RemoveParts(a_s, a_ref->GetFormID());
			std::vector<RE::FormID> made;
			const float             yaw = a_ref->GetAngleZ(), sc = a_ref->GetScale();
			const float             c = std::cos(yaw), s = std::sin(yaw);
			const auto              at = a_ref->GetPosition();
			for (const auto& k : EspIds::kCompanions) {
				if (!k.part || (k.vanilla ? k.piece : World::Ours(k.piece)) != base->GetFormID()) {
					continue;
				}
				auto* pb = RE::TESForm::LookupByID<RE::TESBoundObject>(k.partOurs ? World::Ours(k.part) : k.part);
				auto* r = pb ? World::Place(a_ref, pb, true) : nullptr;
				if (!r) {
					continue;
				}
				// (its offset in the piece's own frame: local x along (cos, -sin), local y along (sin, cos))
				const RE::NiPoint3 pos(at.x + (k.x * c + k.y * s) * sc, at.y + (-k.x * s + k.y * c) * sc, at.z + k.z * sc);
				World::MoveRefAngled(r, pos, RE::NiPoint3(0.0f, 0.0f, yaw));
				if ((k.partOurs || !pb->Is(RE::FormType::Light)) && std::fabs(sc - 1.0f) > 0.001f) {  // (our candle: a light with a model, sized with its lamp)
					r->SetScale(sc);
				}
				made.push_back(r->GetFormID());
			}
			if (!made.empty()) {
				a_s.parts[a_ref->GetFormID()] = std::move(made);
			}
		}

		// A glass case's bed where it's aimed: straight down inside the case from just under its top, past its glass
		// (the case's own faces near its top), to the first face of the case that faces up. The board: the case's
		// inside (its bounds, a little in), at that height
		bool CaseBed(RE::TESObjectREFR* a_case, const RE::NiPoint3& a_point, RE::TESObjectREFR* a_self, Display::Board& a_b)
		{
			auto* base = a_case ? a_case->GetBaseObject() : nullptr;
			if (!base || !a_case->Is3DLoaded()) {
				return false;
			}
			const auto& bd = base->boundData;
			const float sc = a_case->GetScale();
			const float in = 6.0f;
			a_b = Display::Board{};
			a_b.shelf = a_case->GetFormID();
			a_b.origin = a_case->GetPosition();
			a_b.yaw = a_case->GetAngleZ();
			a_b.x0 = bd.boundMin.x * sc + in, a_b.x1 = bd.boundMax.x * sc - in;
			a_b.y0 = bd.boundMin.y * sc + in, a_b.y1 = bd.boundMax.y * sc - in;
			if (a_b.x0 >= a_b.x1 || a_b.y0 >= a_b.y1) {
				return false;
			}
			a_b.ToLocal(a_point, a_b.lx, a_b.ly);
			a_b.lx = std::clamp(a_b.lx, a_b.x0, a_b.x1);
			a_b.ly = std::clamp(a_b.ly, a_b.y0, a_b.y1);
			const float top = a_b.origin.z + bd.boundMax.z * sc, bottom = a_b.origin.z + bd.boundMin.z * sc;
			RE::NiPoint3 from = a_b.ToWorld(a_b.lx, a_b.ly, top + 4.0f);
			const RE::NiPoint3 to = a_b.ToWorld(a_b.lx, a_b.ly, bottom - 2.0f);
			for (int k = 0; k < 10; ++k) {
				World::Hit h;
				if (!World::Ray(from, to, h, a_self)) {
					return false;
				}
				from = h.point - RE::NiPoint3(0, 0, 0.5f);
				if (h.ref != a_case) {
					continue;  // (a good already in it: on down past it)
				}
				if (h.point.z > top - 8.0f || h.normal.z < 0.5f) {
					from = h.point - RE::NiPoint3(0, 0, 1.5f);
					continue;  // its glass, or a side
				}
				a_b.z = h.point.z;
				return true;
			}
			return false;
		}

		// A weapon rack (the plank one): a weapon hangs on one of its pegs, as the model has them: one in the middle, or
		// two side by side (the middle one, or the two: not both). The weapon where the peg is, turned as it is
		bool RackSlot(Preview& a_p, RE::TESObjectREFR* a_rack, const RE::NiPoint3& a_point, RE::TESObjectREFR* a_self, RE::NiPoint3& a_out, float& a_yaw)
		{
			auto* base = a_rack ? a_rack->GetBaseObject() : nullptr;
			auto* model = base ? base->As<RE::TESModel>() : nullptr;
			if (!model || !model->GetModel() || !a_p.base || !a_p.base->Is(RE::FormType::Weapon)) {
				return false;
			}
			std::string m = model->GetModel();
			std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			auto* root = a_rack->Get3D();
			auto* s = Shops::Current();
			if (m.find("skybuildweaponrack") == std::string::npos || !root || !s) {
				return false;
			}
			static constexpr const char* kPegs[] = { "RackPivotSingle", "RackPivotDual01", "RackPivotDual02" };
			RE::NiAVObject* pegs[3]{};
			for (int i = 0; i < 3; ++i) {
				pegs[i] = root->GetObjectByName(kPegs[i]);
				if (!pegs[i]) {
					return false;
				}
			}
			// which pegs are taken (a weapon of the shop's hanging there, other than this one)
			bool taken[3]{};
			for (const auto& g : s->goods) {
				auto* r = World::ByID(g.ref);
				if (!r || r == a_self || g.on != a_rack->GetFormID()) {
					continue;
				}
				for (int i = 0; i < 3; ++i) {
					if (r->GetPosition().GetDistance(pegs[i]->world.translate) < 4.0f) {
						taken[i] = true;
					}
				}
			}
			int best = -1;
			float bestD = 1e9f;
			for (int i = 0; i < 3; ++i) {
				const bool free = !taken[i] && (i == 0 ? !taken[1] && !taken[2] : !taken[0]);
				const float d = pegs[i]->world.translate.GetDistance(a_point);
				if (free && d < bestD) {
					best = i, bestD = d;
				}
			}
			if (best < 0) {
				return false;  // (full: on the rack like anything else, if it'll stand there)
			}
			const auto ang = World::OurAnglesOf(pegs[best]->world.rotate);
			a_out = pegs[best]->world.translate;
			a_yaw = ang.z;
			a_p.slopeX = ang.x - a_p.tilt;  // (its turn the peg's, whatever flips it had in hand)
			a_p.slopeY = ang.y - a_p.roll;
			a_p.onBoard = true;
			a_p.why = fmt::format("on the weapon rack's {}", kPegs[best]);
			return true;
		}

		bool SnapGood(Preview& a_p, RE::TESObjectREFR* a_hit, const RE::NiPoint3& a_point, RE::TESObjectREFR* a_self, RE::NiPoint3& a_out, float& a_yaw)
		{
			a_p.onBoard = false;
			a_p.slopeX = a_p.slopeY = 0.0f;
			auto* s = Shops::Current();
			if (!s || !a_hit || !a_p.base) {
				return false;
			}
			float lo[3], hi[3];
			ItemBox(a_p.base, a_p.tilt, 0.0f, lo, hi, a_p.roll);
			if (Shops::Shop* gs = nullptr; Goods::IsGood(a_hit, &gs) && gs == s) {
				const float h = hi[2] - lo[2];
				const bool  flat = h <= 14.0f && h <= 0.6f * (std::min)(hi[0] - lo[0], hi[1] - lo[1]);
				const auto ha = World::OurAngles(a_hit->GetAngle());
				if (a_hit->GetBaseObject() == a_p.base && flat && std::fabs(ha.x - a_p.tilt) < 0.01f && std::fabs(ha.y - a_p.roll) < 0.01f) {
					// the top of that pile (aimed at its side you hit one lower down)
					for (bool higher = true; higher;) {
						higher = false;
						for (const auto& g : s->goods) {
							auto* r = World::ByID(g.ref);
							if (r && r != a_self && r->GetBaseObject() == a_p.base && r->GetPosition().z > a_hit->GetPosition().z + 0.5f &&
								World::Dist2D(r->GetPosition(), a_hit->GetPosition()) < 6.0f) {
								a_hit = r;
								higher = true;
							}
						}
					}
					// on top of it: a stack. Its top: its box's, or where the aim touched it if that's higher (a box in
					// the game's files can be a little shallower than the thing itself)
					float l2[3], h2[3];
					ItemBox(a_p.base, ha.x, 0.0f, l2, h2, ha.y);
					const float top = (std::max)(a_hit->GetPosition().z + h2[2], a_point.z);
					a_out = a_hit->GetPosition();
					a_out.z = top - lo[2] + 0.8f;
					a_yaw = ha.z;
					return true;
				}
				RE::FormID on = 0;
				for (const auto& g : s->goods) {
					if (g.ref == a_hit->GetFormID()) {
						on = g.on;
					}
				}
				a_hit = World::ByID(on);  // (aimed at a good: the board it's on)
			}
			if (!a_hit || std::find(s->furniture.begin(), s->furniture.end(), a_hit->GetFormID()) == s->furniture.end()) {
				return false;
			}
			if (RackSlot(a_p, a_hit, a_point, a_self, a_out, a_yaw)) {
				return true;
			}
			Display::Board b;
			const bool     glassCase = Display::HasLid(a_hit);
			if (glassCase) {
				// A glass case: on its bed, under the glass, straight down from where it's aimed (kept inside it). The
				// boards found by height had missed a sloping bed and could pick its base under it: things went under
				// the case
				if (!CaseBed(a_hit, a_point, a_self, b)) {
					return false;
				}
			} else if (!Display::BoardAt(a_hit, a_point, b)) {
				return false;
			}
			ItemBox(a_p.base, a_p.tilt, a_p.turn, lo, hi, a_p.roll);
			lo[2] = GoodLow(a_p.base, a_self, lo[2], a_p.tilt + a_p.slopeX, a_p.roll + a_p.slopeY);  // (by its real shape's lowest, not its box: sat right on the board)
			const std::string lowHow = g_lowHow;
			const float w = hi[0] - lo[0], cxo = (lo[0] + hi[0]) * 0.5f;
			auto        keepOn = [&](float a_x) {
                const float a = b.x0 - lo[0] + 0.5f, e = b.x1 - hi[0] - 0.5f;
                return a <= e ? std::clamp(a_x, a, e) : (b.x0 + b.x1) * 0.5f - cxo;
			};
			float lx = keepOn(b.lx);
			float       ly;
			const float d = hi[1] - lo[1];  // (its depth: how close beside another in the same row)
			// the free key held (Left Shift): just where it's aimed on the board, kept on it; no rows, planks, or
			// pulling in beside the next one (fine adjustments)
			const bool free = Config::IsHeld(Config::Get().freeKey);
			if (free) {
				const float a = b.y0 - lo[1] + 1.0f, e = b.y1 - hi[1] - 1.0f;
				ly = a <= e ? std::clamp(b.ly, a, e) : (b.y0 + b.y1) * 0.5f - (lo[1] + hi[1]) * 0.5f;
			} else if (!glassCase && b.y1 - b.y0 <= 70.0f) {  // (in a case: where it's aimed)
				// a shelf: two rows, back and front (the one nearer where it's aimed). A board of planks: each row down
				// the middle of its plank. One solid board: a quarter in from its back and from its front, if two fit
				const float cyo = (lo[1] + hi[1]) * 0.5f;
				auto        planks = Planks(b, lx + cxo, a_self);
				planks.erase(std::remove_if(planks.begin(), planks.end(), [](const auto& pk) { return pk.second - pk.first < 7.0f; }), planks.end());
				if (planks.size() >= 2) {
					const std::pair<float, float>* best = &planks.front();
					for (const auto& pk : planks) {
						const float m = (pk.first + pk.second) * 0.5f, bm = (best->first + best->second) * 0.5f;
						if (std::fabs(m - b.ly) < std::fabs(bm - b.ly)) {
							best = &pk;
						}
					}
					ly = (best->first + best->second) * 0.5f - cyo;
				} else {
					const float depth = b.y1 - b.y0;
					const bool  two = depth >= 2.0f * d + 8.0f;
					const float back = b.y0 + depth * (two ? 0.3f : 0.5f) - cyo;
					const float front = b.y0 + depth * 0.7f - cyo;
					ly = two && b.ly > (b.y0 + b.y1) * 0.5f ? front : back;
				}
				// all of it on the board, a little in from its back and front edges (a shelf with no back: the back
				// row's plank at the very edge had it hanging off the back)
				const float margin = (std::max)(3.0f, (b.y1 - b.y0) * 0.1f);
				const float lyMin = b.y0 + margin - lo[1], lyMax = b.y1 - margin - hi[1];
				ly = lyMin <= lyMax ? std::clamp(ly, lyMin, lyMax) : (b.y0 + b.y1) * 0.5f - cyo;
			} else if (!glassCase) {
				// A table (a board deeper than a shelf's): rows along it, as many as fit at its depth apart, spread evenly
				// from back to front (the nearest to where it's aimed); along each, places a little over its width apart
				// from the left end (the nearest), so goods put out one after another line up in a grid. Where it was a
				// free spot wherever it was aimed
				const float cyo = (lo[1] + hi[1]) * 0.5f;
				const float margin = 4.0f, gap = 6.0f;
				const float deep = (b.y1 - b.y0) - 2.0f * margin;
				const int   rows = (std::max)(1, static_cast<int>(std::floor((deep + gap) / (d + gap))));
				const float pitch = deep / static_cast<float>(rows);
				int         row = static_cast<int>(std::floor((b.ly - b.y0 - margin) / pitch));
				row = std::clamp(row, 0, rows - 1);
				ly = b.y0 + margin + pitch * (static_cast<float>(row) + 0.5f) - cyo;
				const float wide = (b.x1 - b.x0) - 2.0f * margin;
				const int   cols = (std::max)(1, static_cast<int>(std::floor((wide + gap) / (w + gap))));
				const float step = wide / static_cast<float>(cols);
				int         col = static_cast<int>(std::floor((b.lx - b.x0 - margin) / step));
				col = std::clamp(col, 0, cols - 1);
				lx = keepOn(b.x0 + margin + step * (static_cast<float>(col) + 0.5f) - cxo);
				const float a = b.y0 - lo[1] + 1.0f, e = b.y1 - hi[1] - 1.0f;
				ly = a <= e ? std::clamp(ly, a, e) : (b.y0 + b.y1) * 0.5f - cyo;
			} else {
				const float a = b.y0 - lo[1] + 1.0f, e = b.y1 - hi[1] - 1.0f;
				ly = a <= e ? std::clamp(b.ly, a, e) : (b.y0 + b.y1) * 0.5f - (lo[1] + hi[1]) * 0.5f;
			}
			// close to a good already on this board: right beside it, in line with it. In its row, or (one put just where
			// it was aimed, the free key held) on its own line where it's aimed beside it: the next ones line up with
			// that one instead of their usual row
			std::optional<float> matchLift;  // (beside another: at its height, if it was raised or lowered)
			{
				const float aimY = b.ly - (lo[1] + hi[1]) * 0.5f;  // (where it'd be, front to back, just as aimed)
				const float tol = (std::max)(d * 0.6f, 4.0f);
				std::optional<OnBoard> closest;
				float                  closestX = 1e9f;
				for (const auto& g : free ? std::vector<OnBoard>{} : GoodsOn(b, a_self)) {
					if (std::fabs(g.y - ly) > tol && std::fabs(g.y - aimY) > tol) {
						continue;  // (another row, and not the line aimed along)
					}
					const float mc = lx + cxo, touch = (g.w + w) * 0.5f + 3.0f;
					const float dx = std::fabs(mc - g.c);
					if (dx < touch + 10.0f && dx < closestX) {
						closest = g;
						closestX = dx;
					}
				}
				if (closest) {
					const float mc = lx + cxo, touch = (closest->w + w) * 0.5f + 3.0f;
					lx = keepOn(closest->c + (mc >= closest->c ? touch : -touch) - cxo);
					ly = closest->y;
					matchLift = closest->lift;
				}
			}
			a_p.onBoard = true;
			a_p.board = b;
			a_p.boardLy = ly;
			a_out = b.ToWorld(lx, ly, b.z - lo[2] + 0.3f);
			a_yaw = b.yaw + a_p.turn;
			// seated on the board just where it'll stand (a board's height is its average: tops have rims, planks), and
			// on a slanted one (a case's sloping bed) tipped to lie along it, as the surface it touches there slopes
			{
				World::Hit       dh;
				const RE::NiPoint3 c = b.ToWorld(lx + cxo, ly + (lo[1] + hi[1]) * 0.5f, b.z);
				const float up = glassCase ? 4.0f : 16.0f;  // (in a case: never from up at its glass)
				if (World::Ray(c + RE::NiPoint3(0, 0, up), c - RE::NiPoint3(0, 0, 16.0f), dh, a_self) && dh.ref == World::ByID(b.shelf) &&
					dh.normal.z > 0.5f) {
					a_out.z = dh.point.z - lo[2] + 0.3f;
					RE::NiPoint3 n = dh.normal;
					n.Unitize();
					if (n.z < 0.9976f) {  // (more than 4 degrees: a slope, not a plank's grain)
						// (the game's turns: +X tips its up toward its front, +Y tips its up toward its left)
						const float s = std::sin(a_yaw), co = std::cos(a_yaw);
						const float nf = n.x * s + n.y * co, nr = n.x * co - n.y * s;
						a_p.slopeX = std::atan2(nf, n.z);
						a_p.slopeY = std::atan2(-nr, n.z);
					}
				}
			}
			const float rayZ = a_out.z;
			// (the one beside it raised: at its height. Never one lower than the board: one sunk into it, measured at another
			// size, had each next one put lower still, -1.4, -3.0, -4.7, -6.3)
			if (matchLift && *matchLift < 1.3f) {
				matchLift.reset();
			}
			if (matchLift) {
				a_out.z = b.z + *matchLift - lo[2];
			}
			a_p.why = fmt::format("{} {:08X}, board height {:.1f}; its bottom {:.1f} below its origin by {}; seated at {:.1f} (on the "
			                      "surface found straight down: {:.1f}){}; tipped {:.2f}/{:.2f} (slope {:.2f}/{:.2f})",
				glassCase ? "a case's bed" : "a board of", b.shelf, b.z, -lo[2], lowHow, a_out.z, rayZ,
				matchLift ? fmt::format("; raised {:.1f} to match the good beside it", *matchLift) : std::string(),
				a_p.tilt, a_p.roll, a_p.slopeX, a_p.slopeY);
			return true;
		}

		// something made to hang on a wall: a wall candle or sconce, or anything under Decorations' Wall Hangers
		const EspIds::CatalogEntry* CatalogOf(const RE::TESBoundObject* a_base)
		{
			if (!a_base) {
				return nullptr;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && (e.vanilla ? e.id : World::Ours(e.id)) == a_base->GetFormID()) {
					return &e;
				}
			}
			return nullptr;
		}

		// a shop's or an inn's sign on its bracket (the bracket's end to the wall, the board standing out); the Solitude
		// ones have none: hung flat, as any wall hanger
		bool BracketSign(const EspIds::CatalogEntry* a_e)
		{
			if (!a_e || !a_e->sub || std::string_view(a_e->sub) != "Shop Signs") {
				return false;
			}
			const std::string_view n = a_e->name;
			return n != "Aromatics Sign" && n != "Fletcher Sign" && n != "Clothier Sign" && n != "Trinkets Sign";
		}

		bool IsCeilingPiece(const RE::TESBoundObject* a_base)
		{
			const auto* e = CatalogOf(a_base);
			// (a chandelier; the herb racks, hung by their ropes from the beams as in Whiterun's houses)
			return e && ((e->cat == EspIds::Cat::Light && std::string_view(e->name).find("Chandelier") != std::string_view::npos) ||
			                std::string_view(e->name) == "Herb Drying Rack" || std::string_view(e->name) == "Hanging Herb Rack" ||
			                std::string_view(e->name).starts_with("Game Hanging Ring"));  // (and the game's rings, on their rope)
		}

		bool IsRug(const RE::TESBoundObject* a_base)
		{
			const auto* e = CatalogOf(a_base);
			return e && e->sub && std::string_view(e->sub) == "Rugs";
		}

		bool IsWallPiece(const RE::TESBoundObject* a_base)
		{
			if (!a_base) {
				return false;
			}
			for (const auto& e : EspIds::kCatalog) {
				const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
				if (e.id && id == a_base->GetFormID()) {
					return (e.sub && (std::string_view(e.sub) == "Wall Hangers" || std::string_view(e.sub) == "Banners" ||
										 std::string_view(e.sub) == "Shop Signs" || std::string_view(e.sub) == "Mounted Heads")) ||
					       (e.cat == EspIds::Cat::Light && std::string_view(e.name).find("Wall") != std::string_view::npos);
				}
			}
			return false;
		}

		// flipped end over end or onto its side (the flip keys): a good, or furniture and decorations, standing, hung
		// from the ceiling, or on a wall (there turned in the wall's plane, its back kept to it: WallSpin); an actor
		// stays upright
		bool CanFlip(const Preview& a_p)
		{
			if (a_p.good) {
				return true;
			}
			if (a_p.purpose != Purpose::Furniture && a_p.purpose != Purpose::Move) {
				return false;
			}
			auto* r = World::ByID(a_p.ref);
			return !(r && r->As<RE::Actor>()) && !(a_p.base && a_p.base->Is(RE::FormType::NPC));
		}

		// how a piece comes to hand the first time: one made lying down (the Solitude barred door's model lies flat,
		// 2 m long and 10 units thick) stood up
		void PieceRest(const RE::TESBoundObject* a_base, float& a_tilt, float& a_roll)
		{
			if (!a_base) {
				return;
			}
			const auto& bd = a_base->boundData;
			const float dx = static_cast<float>(bd.boundMax.x - bd.boundMin.x), dy = static_cast<float>(bd.boundMax.y - bd.boundMin.y),
						dz = static_cast<float>(bd.boundMax.z - bd.boundMin.z);
			const auto* e = CatalogOf(a_base);
			const bool  door = e && e->sub && std::string_view(e->sub) == "Doors";
			if (door && dz * 6.0f < (std::min)(dx, dy)) {
				// (end over end, three quarter turns: its length (+Y, the top of its arch) up, as its model's own top
				// node stands it; the game drops that node's turn for the reference's, so it lay flat)
				a_tilt = kPi * 1.5f;
				a_roll = 0.0f;
			}
		}

		// Which side of a wall piece goes to the wall: (axis, sign), and how far that side is from its origin (at its
		// made size). The side its model starts right at its origin (a mounted head's, a sconce's), else its thinnest
		// side, the + one when its origin is in the middle (checked against the game's models: a wall basket's and the
		// mounted antlers' plaque face -Y, so +Y goes to the wall). Shared with its picture (PicturePose), so the picture
		// shows the side that faces the room.
		struct WallSide
		{
			int   axis;   // 0 x, 1 y
			float sign;   // +1: the + side is the back
			float at;     // that side's coordinate
			float score;  // (nearest its origin, of the deepest axis, wins)
		};
		WallSide WallBack(const RE::TESBoundObject* a_base)
		{
			const auto& bd = a_base->boundData;
			const float x0 = bd.boundMin.x, x1 = bd.boundMax.x, y0 = bd.boundMin.y, y1 = bd.boundMax.y;
			const WallSide sides[4] = { { 0, 1.0f, x1, std::fabs(x1) - 0.01f * (x1 - x0) }, { 0, -1.0f, x0, std::fabs(x0) - 0.01f * (x1 - x0) },
				{ 1, 1.0f, y1, std::fabs(y1) - 0.01f * (y1 - y0) }, { 1, -1.0f, y0, std::fabs(y0) - 0.01f * (y1 - y0) } };
			WallSide best = sides[0];
			for (const auto& s : sides) {
				if (s.score < best.score) {
					best = s;
				}
			}
			const auto* e = CatalogOf(a_base);
			if (x1 - x0 < 1.0f && y1 - y0 < 1.0f) {
				// no size in the game's files (an animated banner): its cloth, posed by its bones as it rests in its
				// model, hangs from its origin across Y, out toward -X (10 to 25 units), as the static Civil War banners
				// do: its +X side to the wall. (Before: Y into the wall, which hung the cloth straight out of it.) The
				// tall Whiterun one hangs out the other way, toward +X
				best = e && std::string_view(e->name) == "Whiterun Banner (Inside, Tall)" ? sides[1] : sides[0];
			} else if (BracketSign(e)) {
				// (a shop's or an inn's sign: its bracket at -Y, the board hanging off it out toward +Y: that end to the
				// wall, the board standing out from it, read from either side)
				best = sides[3];
			} else if (e && std::string_view(e->name) == "Wall Candles") {
				// (its model: a horn on an arm along Y, the horn at -Y, the arm's end at +Y goes into the wall; its box
				// is thinnest along X, which hung it side-on)
				best = sides[2];
			} else if (std::fabs(best.at) > 3.0f) {
				// none at its origin: the thinner axis, the side nearer it (the + side when they're as near)
				const bool xThin = (x1 - x0) < (y1 - y0);
				best = xThin ? (std::fabs(x1) <= std::fabs(x0) ? sides[0] : sides[1]) : (std::fabs(y1) <= std::fabs(y0) ? sides[2] : sides[3]);
			}
			return best;
		}

		// flat against the wall it's aimed at, facing out (WallBack: which side goes to the wall)
		bool OnWall(const Preview& a_p, const RE::NiPoint3& a_hit, const RE::NiPoint3& a_n, RE::NiPoint3& a_out, float& a_yaw, bool a_atAim)
		{
			auto best = WallBack(a_p.base);
			best.at *= a_p.scale;  // (as big as it's made)
			// turned so its back points into the wall (the game turns local (x, y) to (x c + y s, -x s + y c))
			RE::NiPoint3 n(a_n.x, a_n.y, 0.0f);
			if (n.Length() < 0.01f) {
				return false;
			}
			n.Unitize();
			float yaw;
			if (best.axis == 1) {
				yaw = best.sign > 0 ? std::atan2(-n.x, -n.y) : std::atan2(n.x, n.y);
			} else {
				yaw = best.sign > 0 ? std::atan2(n.y, -n.x) : std::atan2(-n.y, n.x);
			}
			a_yaw = yaw + a_p.wallTurn;  // (turned from facing out, as you turn it)
			a_out = a_hit + n * (std::fabs(best.at) + 0.5f);
			const auto& bd = a_p.base->boundData;
			// (its height as it's turned on the wall, by the flip keys: a quarter turn stands a wide one up)
			float zlo = static_cast<float>(bd.boundMin.z), zhi = static_cast<float>(bd.boundMax.z);
			if (std::fabs(a_p.tilt) > 0.01f || std::fabs(a_p.roll) > 0.01f) {
				float blo[3], bhi[3];
				ItemBox(a_p.base, a_p.tilt, 0.0f, blo, bhi, a_p.roll);
				if (bhi[2] - blo[2] > 0.5f) {
					zlo = blo[2];
					zhi = bhi[2];
				}
			}
			const float mid = 0.5f * (zlo + zhi) * a_p.scale;
			if (a_atAim) {
				// right where you aim on the wall, its middle on the crosshair (its origin had been: a piece hanging below
				// its hook went on lower than you aimed), kept between the floor and the ceiling there: aimed near the top
				// of the wall, it went up into the ceiling and stuck there. The arrow keys raise or lower it from there
				a_out.z = a_hit.z - mid;
				const RE::NiPoint3 off = a_hit + n * 24.0f;
				const float        lo = zlo * a_p.scale, hi = zhi * a_p.scale;
				World::Hit         cl, fl;
				if (World::Ray(off, off + RE::NiPoint3(0, 0, 1500.0f), cl, nullptr) && cl.normal.z < -0.3f) {
					a_out.z = (std::min)(a_out.z, cl.point.z - 2.0f - hi);
				}
				if (World::Ray(off, off - RE::NiPoint3(0, 0, 1500.0f), fl, nullptr) && fl.normal.z > 0.3f) {
					a_out.z = (std::max)(a_out.z, fl.point.z + 2.0f - lo);
				}
				a_out.z += a_p.raise;
				return true;
			}
			// (no wall aimed at: the wall ahead, at its middle - halfway between the floor and the ceiling there, or
			// outside, under no roof, at a sign's height)
			const RE::NiPoint3 off = a_hit + n * 24.0f;
			World::Hit         fl, cl;
			const bool         hasFloor = World::Ray(off + RE::NiPoint3(0, 0, 40.0f), off - RE::NiPoint3(0, 0, 3000.0f), fl, nullptr);
			const float        floorZ = hasFloor ? fl.point.z : a_hit.z - 120.0f;
			const bool hasCeil = World::Ray(RE::NiPoint3(off.x, off.y, floorZ + 60.0f), RE::NiPoint3(off.x, off.y, floorZ + 1200.0f), cl, nullptr) &&
			                     cl.normal.z < -0.3f;
			const float h = hasCeil ? cl.point.z - floorZ : 0.0f;
			const float middle = hasCeil && h > 180.0f && h < 800.0f ? floorZ + 0.5f * h : floorZ + 170.0f;
			a_out.z = middle - mid + a_p.raise;
			return true;
		}

		// A ray down to the ground under a shop being moved, past its own parts (its doors, a smithy's
		// forge: they go along with it, so the ray found them, set it on them, they rose with it, the ray then found the
		// ground: up and down, every frame)
		bool GroundRay(const Preview& a_p, RE::NiPoint3 a_from, const RE::NiPoint3& a_to, World::Hit& a_hit, RE::TESObjectREFR* a_ref)
		{
			std::vector<RE::TESObjectREFR*> parts;
			if (auto* s = a_p.purpose == Purpose::MoveShop ? Shops::ById(a_p.shopId) : nullptr) {
				if (auto* r = World::ByID(s->door)) {
					parts.push_back(r);
				}
				for (const auto& list : { s->moreDoors, s->extras }) {
					for (const auto id : list) {
						if (auto* r = World::ByID(id)) {
							parts.push_back(r);
						}
					}
				}
			}
			const auto  dir = a_to - a_from;
			const float len = dir.Length();
			if (len < 0.01f) {
				return false;
			}
			const auto unit = dir / len;
			for (int k = 0; k < 8; ++k) {
				if (!World::Ray(a_from, a_to, a_hit, a_ref)) {
					return false;
				}
				// (a building: only the ground itself, or a road or rock under it. A tree's crown, a bush, a cart, someone
				// standing there: the ray went down through them before, and the shop was set on top)
				auto* hb = a_hit.ref ? a_hit.ref->GetBaseObject() : nullptr;
				const bool notGround = (a_p.purpose == Purpose::Building || a_p.purpose == Purpose::MoveShop) && a_hit.ref &&
				                       (!hb || !hb->Is(RE::FormType::Static) || a_hit.normal.z < 0.6f);
				if (notGround || (a_hit.ref && std::find(parts.begin(), parts.end(), a_hit.ref) != parts.end())) {
					a_from = a_hit.point + unit * 2.0f;  // (past it)
					if ((a_to - a_from).Dot(unit) <= 0.0f) {
						return false;
					}
					continue;
				}
				return true;
			}
			return false;
		}

		bool Aim(Preview& a_p, RE::TESObjectREFR* a_ref, RE::NiPoint3& a_out, float& a_yaw)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			RE::NiPoint3 cp, cd;
			if (!player || !World::Camera(cp, cd)) {
				return false;
			}
			const bool  building = a_p.purpose == Purpose::Building || a_p.purpose == Purpose::MoveShop;
			const float py = player->GetAngleZ();
			a_yaw = py + kPi - DoorOut(a_p) + a_p.turn;  // its front (door) toward you
			RE::NiPoint3 at;
			World::Hit   aimHit;          // (what you look at, if anything: a rug goes right there on a floor)
			bool         aimedAt = false;
			if (building) {
				// the half of its footprint toward you, so it never stands on you: the bounds' biggest half size
				float half = 600.0f;
				if (a_p.base) {
					const auto& bd = a_p.base->boundData;
					half = (std::max)({ std::fabs(static_cast<float>(bd.boundMin.x)), std::fabs(static_cast<float>(bd.boundMax.x)),
						std::fabs(static_cast<float>(bd.boundMin.y)), std::fabs(static_cast<float>(bd.boundMax.y)) });
				}
				const float  d = (std::max)(200.0f, Config::Get().buildDistance + half + a_p.push);
				RE::NiPoint3 flat(std::sin(py), std::cos(py), 0.0f);  // the way you face
				at = player->GetPosition() + flat * d;
				at.z = player->GetPosition().z;
			} else {
				const float  dist = (std::max)(60.0f, Config::Get().placeDistance + a_p.push);
				World::Hit   h;
				at = cp + cd * dist;
				const bool aimed = World::Ray(cp, at, h, a_ref);
				aimHit = h;
				auto name = [](const World::Hit& a_h) {
					auto* b = a_h.ref ? a_h.ref->GetBaseObject() : nullptr;
					return b && b->GetName() && *b->GetName() ? std::string(b->GetName()) :
					       a_h.ref                             ? fmt::format("{:08X}", a_h.ref->GetFormID()) :
					       a_h.object && a_h.object->name.c_str() ? fmt::format("'{}' (no reference)", a_h.object->name.c_str()) :
					                                                std::string("something unnamed");
				};
				a_p.aimWhy = aimed ? fmt::format("aimed at {} at {:.1f},{:.1f},{:.1f}", name(h), h.point.x, h.point.y, h.point.z) : "aimed at nothing";
				aimedAt = aimed;
				if (a_p.ceiling) {
					// straight up from where it's aimed (the ceiling itself, or the floor under it) to the ceiling,
					// or the underside of a floor above: hung from it by its top
					RE::NiPoint3 from = aimed ? (h.normal.z < -0.5f ? h.point - RE::NiPoint3(0, 0, 2.0f) : h.point - cd * 4.0f + RE::NiPoint3(0, 0, 2.0f)) : at;
					World::Hit   upHit;
					if (World::Ray(from, from + RE::NiPoint3(0, 0, 3000.0f), upHit, a_ref) && upHit.normal.z < -0.3f) {
						a_out = upHit.point;
						float top = static_cast<float>(a_p.base->boundData.boundMax.z);
						if (std::fabs(a_p.tilt) > 0.01f || std::fabs(a_p.roll) > 0.01f) {
							float lo[3], hi[3];
							ItemBox(a_p.base, a_p.tilt, 0.0f, lo, hi, a_p.roll);  // (flipped: its top as it's turned)
							top = hi[2];
						}
						a_out.z -= top * a_p.scale;
						a_out.z += a_p.raise;
						if (GridSnap()) {
							a_out.x = Snap(a_out.x, 8.0f);
							a_out.y = Snap(a_out.y, 8.0f);
							if (!a_p.fineTurn) {
								a_yaw = Snap(a_yaw, kPi / 12.0f);
							}
						}
						a_p.onBoard = false;
						return true;
					}
				}
				if (a_p.wall) {
					// the wall the crosshair is on, however far (the aim reaches only the place distance, 3.7 m: standing
					// back from a wall, it missed, and the piece went on the wall ahead at its middle, wherever you
					// aimed), past a table top, a shelf's goods or someone in the way to the wall behind them; not
					// through the floor
					World::Hit   wh;
					RE::NiPoint3 from = cp;
					const auto   to = cp + cd * 3000.0f;
					const float  feet = player->GetPosition().z;
					for (int k = 0; k < 6 && World::Ray(from, to, wh, a_ref); ++k) {
						if (std::fabs(wh.normal.z) < 0.5f && !(wh.ref && wh.ref->As<RE::Actor>())) {
							if (OnWall(a_p, wh.point, wh.normal, a_out, a_yaw, true)) {
								a_p.aimWhy += "; on the wall aimed at";
								return true;  // (flat on the wall it's aimed at, where it's aimed)
							}
							break;
						}
						if (wh.normal.z > 0.5f && wh.point.z < feet + 30.0f) {
							break;  // (the floor)
						}
						if (wh.normal.z < -0.5f) {
							// the ceiling (aimed past the top of the wall): the wall under it, ahead, at the top (held
							// under the ceiling there by OnWall), not through the ceiling, nor stuck where it was
							RE::NiPoint3 flat(cd.x, cd.y, 0.0f);
							World::Hit   top;
							if (const float fl = flat.Length(); fl > 0.01f) {
								flat = flat / fl;
								const RE::NiPoint3 under = wh.point - RE::NiPoint3(0, 0, 4.0f) - flat * 40.0f;
								if (World::Ray(under, under + flat * 600.0f, top, a_ref) && std::fabs(top.normal.z) < 0.5f && OnWall(a_p, top.point, top.normal, a_out, a_yaw, true)) {
									a_p.aimWhy += "; on the top of the wall aimed past";
									return true;
								}
							}
							break;
						}
						from = wh.point + cd * 2.0f;
					}
				}
				// the free key held (Left Shift): not drawn to a wall; it goes just where it's aimed, as any piece does,
				// turned as you turn it (and up or down with the raise keys)
				if (a_p.wall && !Config::IsHeld(Config::Get().freeKey)) {
					// aimed at the floor, a table, or past everything: the wall ahead, looked for level from where you
					// stand (a wall piece goes on a wall, never on the floor)
					RE::NiPoint3 flat(cd.x, cd.y, 0.0f);
					if (const float fl = flat.Length(); fl > 0.01f) {
						flat = flat / fl;
						const RE::NiPoint3 eye = player->GetPosition() + RE::NiPoint3(0, 0, 120.0f);
						const float        reach = (std::max)(400.0f, Config::Get().placeDistance + a_p.push + 300.0f);
						World::Hit         wh;
						RE::NiPoint3       from = eye;
						for (int k = 0; k < 4 && World::Ray(from, eye + flat * reach, wh, a_ref); ++k) {
							if (std::fabs(wh.normal.z) < 0.5f && !(wh.ref && wh.ref->As<RE::Actor>())) {
								if (OnWall(a_p, wh.point, wh.normal, a_out, a_yaw, false)) {
									a_p.aimWhy += "; on the wall ahead";
									return true;
								}
								break;
							}
							from = wh.point + flat * 4.0f;  // (past a table top, a chair: on to the wall)
						}
					}
				}
				if (aimed) {
					if (a_p.good && SnapGood(a_p, h.ref, h.point, a_ref, a_out, a_yaw)) {
						a_out.z += a_p.raise;  // (the arrow keys: up off it, or down into it, as you like)
						return true;  // (on a board, beside another, or on a stack)
					}
					at = h.point - cd * 4.0f;
					// (Shift + wheel: further or nearer along the floor from where you look. The aim found the floor nearer
					// than its reach, so the reach alone had changed nothing)
					if (std::fabs(a_p.push) > 0.5f) {
						RE::NiPoint3 flat(cd.x, cd.y, 0.0f);
						if (const float fl = flat.Length(); fl > 0.01f) {
							at += flat * (a_p.push / fl);
							aimedAt = false;  // (a rug: the floor found under it there, not where the aim touched)
						}
					}
				}
				a_p.onBoard = false;
				a_p.slopeX = a_p.slopeY = 0.0f;
			}
			// the ground under it (from well above, so a hillside or a floor above the player is found too)
			World::Hit down;
			const float up = building ? 600.0f : 150.0f;  // (a building: 2000 up found the tops of trees and rocks over it)
			if (GroundRay(a_p, at + RE::NiPoint3(0, 0, up), at - RE::NiPoint3(0, 0, 3000.0f), down, a_ref)) {
				a_out = down.point;
				auto* db = down.ref ? down.ref->GetBaseObject() : nullptr;
				a_p.aimWhy += fmt::format("; the ground under it: {} at {:.1f}", db && db->GetName() && *db->GetName() ? db->GetName() :
					down.ref ? fmt::format("{:08X}", down.ref->GetFormID()) : std::string("the floor"), down.point.z);
			} else {
				a_out = at;
				a_p.aimWhy += "; no ground under it";
			}
			if (a_p.rug) {
				// a rug lies on the floor itself: past the shop's furniture (it went onto a table, a bench, another rug,
				// and seemed gone), and a hair above it (level with the floor, the floor hid it)
				std::vector<RE::TESObjectREFR*> pieces;
				if (auto* s = Shops::Current()) {
					for (const auto id : s->furniture) {
						if (auto* r = World::ByID(id)) {
							pieces.push_back(r);
						}
					}
				}
				// (from where it's aimed, not from above it: aimed up high, from above went through the ceiling and onto
				// it; and only a floor, facing up)
				// The floor you're looking at, right there. Else straight down from a little above where you aim (from just
				// over an upper floor, the ray slipped through it onto the ceiling below), never from above your eyes
				// (aimed up, past the ceiling, it was found from above it)
				bool found = false;
				if (aimedAt && aimHit.normal.z > 0.7f && !(aimHit.ref && std::find(pieces.begin(), pieces.end(), aimHit.ref) != pieces.end())) {
					a_out = aimHit.point;
					found = true;
				}
				RE::NiPoint3 from(at.x, at.y, (std::min)(at.z + 30.0f, cp.z));
				const RE::NiPoint3 to = from - RE::NiPoint3(0, 0, 3000.0f);
				for (int k = 0; k < 8 && !found; ++k) {
					World::Hit fh;
					if (!World::Ray(from, to, fh, a_ref)) {
						break;
					}
					if ((fh.ref && std::find(pieces.begin(), pieces.end(), fh.ref) != pieces.end()) || fh.normal.z < 0.5f) {
						from = fh.point - RE::NiPoint3(0, 0, 2.0f);
						continue;
					}
					a_out = fh.point;
					found = true;
					break;
				}
				if (!found) {
					a_out = RE::NiPoint3(at.x, at.y, player->GetPosition().z);  // (no floor found: yours)
				}
				a_out.z += 0.8f;
			}
			// a shop sits by its doorstep: its door's threshold on the ground there (each building has its own height
			// above or below its door: in the game they stand on separate foundations)
			if (building) {
				if (const auto* f = Shops::Forms(a_p.kind)) {
					const float  s = std::sin(a_yaw), c = std::cos(a_yaw);
					const RE::NiPoint3 door(a_out.x + f->doorX * c + f->doorY * s, a_out.y - f->doorX * s + f->doorY * c, a_out.z);
					World::Hit dh;
					const float top = (std::max)(player->GetPosition().z, a_out.z) + 600.0f;  // (not from far above: an overhang)
					if (GroundRay(a_p, RE::NiPoint3(door.x, door.y, top), door - RE::NiPoint3(0, 0, 3000.0f), dh, a_ref)) {
						a_out.z = dh.point.z - Shops::DoorSill(a_p.kind);
					}
				}
			}
			// furniture stands on its model's bottom, not its origin (a display case's is half a metre above its own)
			if (!building && a_p.base) {
				a_out.z -= a_p.good ? GoodLow(a_p.base, a_ref, Bottom(a_p), a_p.tilt + a_p.slopeX, a_p.roll + a_p.slopeY) : FurnitureLow(a_p, a_ref);
			}
			a_out.z += a_p.raise;
			if (!building && GridSnap()) {
				const float step = a_p.good ? 1.0f : 8.0f;  // (goods anywhere on a board; furniture on a grid)  // (goods anywhere on a board; furniture on a grid)
				a_out.x = Snap(a_out.x, step);
				a_out.y = Snap(a_out.y, step);
				if (!a_p.fineTurn) {
					a_yaw = Snap(a_yaw, kPi / 12.0f);
				}
			}
			return true;  // anywhere you put it: raise or lower it to sit right
		}

		// back to the ledger's Furnish page after placing (or not placing) a piece
		void BackToLedger(Purpose a_purpose)
		{
			(void)a_purpose;  // (it used to open the Furnish page again: you open the ledger when you want it)
		}

		// a shop being moved: its doors go with it
		void FollowParts(const Preview& a_p, const RE::NiPoint3& a_pos, float a_yaw)
		{
			if (a_p.purpose != Purpose::MoveShop) {
				return;
			}
			if (auto* shop = Shops::ById(a_p.shopId)) {
				Shops::PreviewParts(*shop, a_pos, a_yaw, true);
			}
		}

		void FreeCamera(bool a_on)
		{
			if (auto* cam = RE::PlayerCamera::GetSingleton(); cam && cam->IsInFreeCameraMode() != a_on) {
				cam->ToggleFreeCameraMode(false);  // (time runs on)
			}
		}

		// ---- put down: a sound, and the piece fading in over 2 s as it settles (it had just appeared, no sense of it
		// going down). Its 3D is loaded again as it's settled: each new one fades in from the start
		struct Arrival
		{
			RE::FormID            ref = 0;
			const RE::NiAVObject* node = nullptr;
			float                 t = 0.0f;      // into its fade
			float                 waited = 0.0f;  // (for its 3D: given up after 6 s)
		};
		std::vector<Arrival> g_arrivals;
		constexpr float      kArriveSeconds = 2.0f;

		void TickArrivals(float a_dt)
		{
			for (auto it = g_arrivals.begin(); it != g_arrivals.end();) {
				auto* r = World::ByID(it->ref);
				auto* node = r && !r->IsDisabled() ? r->Get3D() : nullptr;
				auto* fade = node ? node->AsFadeNode() : nullptr;
				if (!fade) {
					it->waited += a_dt;
					it = it->waited > 6.0f ? g_arrivals.erase(it) : std::next(it);
					continue;
				}
				if (node != it->node) {
					it->node = node;
					it->t = 0.0f;
				}
				it->t += a_dt;
				const float f = std::clamp(it->t / kArriveSeconds, 0.0f, 1.0f);
				fade->GetRuntimeData().currentFade = f * f * (3.0f - 2.0f * f);  // (eased in and out)
				it = it->t >= kArriveSeconds ? g_arrivals.erase(it) : std::next(it);
			}
		}

		void Finish(bool a_keep)
		{
			if (!g_preview) {
				return;
			}
			if (g_preview->looking) {
				FreeCamera(false);
			}
			auto  p = *g_preview;
			auto* ref = World::ByID(p.ref);
			g_preview.reset();
			Controls(false);
			Overlay::SetHud(false);
			BackToLedger(p.fromStorage ? Purpose::Good : p.purpose);  // (a good placed as itself: the next of it to hand, as for any good)
			if (!ref) {
				return;
			}
			if (a_keep) {
				RE::PlaySound(p.good ? "ITMGenericDownSD" : "NPCHumanWoodPlaceSD");
				std::erase_if(g_arrivals, [&](const Arrival& a) { return a.ref == ref->GetFormID(); });
				g_arrivals.push_back({ ref->GetFormID(), nullptr, 0.0f, 0.0f });
			}
			if (!a_keep) {
				auto* shop = p.purpose == Purpose::MoveShop ? Shops::ById(p.shopId) : nullptr;
				if (p.fresh) {
					ref->Disable();  // still packed
					if (shop) {
						Shops::HideParts(*shop);
					}
				} else if (p.fromStorage) {
					if (Shops::Shop* gs = nullptr; Goods::IsGood(ref, &gs) && gs) {
						Goods::PutAway(*gs, ref->GetFormID());  // (taken out to be placed, and not: back into storage)
					}
				} else if (p.purpose == Purpose::Move || p.purpose == Purpose::MoveShop) {
					{
						auto q = p;
						q.tilt = p.oldTilt;
						q.roll = p.oldRoll;
						Put(q, ref, p.oldPos, p.oldYaw);  // (in the game's angles, as it turns it when it loads again)
					}
					if (auto* s = p.purpose == Purpose::Move ? Shops::Furnishing() : nullptr; s && !Goods::IsGood(ref)) {
						PlaceParts(*s, ref);  // (back where it was, with its light or fire)
					}
					// (loaded again from its model: the preview's collision, on the layer nothing touches, stayed with a
					// switch off and on)
					if (ref->As<RE::Actor>()) {
						World::Settle(ref);
					} else if (Goods::IsGood(ref)) {
						World::Reload(ref, [] {});  // (a good: nobody's way about changed)
					} else {
						World::Reload(ref, [] { Customers::LayoutChanged(); });
					}
					if (Shops::Shop* gs = nullptr; Goods::IsGood(ref, &gs) && gs) {
						Goods::Placed(*gs, ref);
					}
					Display::Refresh(ref);
					if (shop) {
						Shops::Moved(*shop);  // (its doors back where they were)
					}
				} else {
					World::Remove(ref);
				}
				return;
			}
			if (p.base && p.purpose != Purpose::Building && p.purpose != Purpose::MoveShop) {
				g_lastTurn[p.base->GetFormID()] = { p.turn, p.tilt, p.fineTurn, p.scale, p.roll };  // (the next of these comes to hand like this)
			}
			if (p.purpose == Purpose::Good) {
				// the preview goes; the thing itself comes out of storage and stands there
				// Turned as the preview is shown, exactly: its 3D's own turn, read back off it (not worked out again from
				// the tilt, roll and yaw that made it): whatever's on screen as it's placed is what stands there
				RE::NiPoint3 turn(p.tilt + p.slopeX, p.roll + p.slopeY, World::OurAngles(ref->GetAngle()).z);
				if (auto* n3 = ref->Get3D()) {
					turn = World::OurAnglesOf(n3->world.rotate);
				}
				spdlog::info("[goods] putting out {} at {:.1f},{:.1f},{:.1f}: {} (the preview's 3D scale {:.3f}, its ref's {:.3f}; turned as the preview "
							 "shows: {:.2f},{:.2f},{:.2f})",
					p.base && p.base->GetName() ? p.base->GetName() : "?", p.last.x, p.last.y, p.last.z, p.onBoard ? p.why : "not on a board",
					ref->Get3D() ? ref->Get3D()->local.scale : -1.0f, ref->GetScale(), turn.x, turn.y, turn.z);
				Goods::PreviewLook(ref->Get3D());  // (how it's drawn: the good put out is made to be drawn just so)
				World::Remove(ref);
				if (auto* s = Shops::Current()) {
					if (!Goods::PutOut(*s, p.base, p.last, turn.z, turn.x, turn.y)) {
						World::Notify(Lang::T("There's none of that left in storage"));
					}
				}
				return;
			}
			// Turned over (flipped, on its side): just as it's drawn now, its whole turn. Its yaw read back from its angles
			// and tilt and roll put on again turned it twice: stood up on its end (tilt a quarter turn), its roll is the
			// same turn as a yaw, and comes back folded into the yaw (1.57, 1.57, y read back as 1.57, 0, y - 1.57): with
			// the roll put on again, a tome flipped on its side came down on its other edge
			if (auto* n3 = ref->Get3D(); n3 && (std::fabs(p.tilt + p.slopeX) > 0.01f || std::fabs(p.roll + p.slopeY) > 0.01f)) {
				World::MoveRefAngled(ref, p.last, World::OurAnglesOf(n3->world.rotate));
			} else {
				Put(p, ref, p.last, World::OurAngles(ref->GetAngle()).z);  // (kept in the game's angles: it loads again turned as it's shown now)
			}
			if (ref->As<RE::Actor>()) {
				World::Settle(ref);       // (a mannequin: its collision moves with it)
				Workshop::Anchor(ref);    // (and its package keeps it here, not where it was made)
			}
			switch (p.purpose) {
			case Purpose::Building:
				Shops::Founded(p.kind, ref);
				Terrain::AfterChange(Terrain::Refresh());
				break;
			case Purpose::Furniture:
				Workshop::Placed(ref);
				if (auto* s = Shops::Furnishing()) {
					PlaceParts(*s, ref);  // (a lamp post's light, a fire pit's fire)
				}
				if (auto* s = p.outside ? Shops::Furnishing() : nullptr) {
					s->yard.push_back(ref->GetFormID());  // (outside: the yard's, not the customers')
					spdlog::info("Furniture: {} put in {}'s yard ({} pieces)", p.base && p.base->GetName() ? p.base->GetName() : "?", s->name, s->yard.size());
				} else if (auto* s = Shops::Current()) {
					s->furniture.push_back(ref->GetFormID());
					spdlog::info("Furniture: {} added to {} ({} pieces)", p.base && p.base->GetName() ? p.base->GetName() : "?", s->name,
						s->furniture.size());
				}
				Customers::LayoutChanged();
				break;
			case Purpose::Move:
				if (Shops::Shop* gs = nullptr; Goods::IsGood(ref, &gs) && gs) {
					spdlog::info("[goods] moved {} to {:.1f},{:.1f},{:.1f}: {}", p.base && p.base->GetName() ? p.base->GetName() : "?", p.last.x, p.last.y,
						p.last.z, p.onBoard ? p.why : "not on a board");
					Goods::Placed(*gs, ref);  // (a good: held still where it stands now, and what it's on)
					Goods::Describe(ref, "moved, held there");
					break;
				}
				if (auto* s = Shops::Furnishing()) {
					PlaceParts(*s, ref);  // (its light, its fire: where it stands now)
				}
				Workshop::Placed(ref);
				Display::Refresh(ref);
				Customers::LayoutChanged();
				break;
			case Purpose::Good:
				break;
			case Purpose::MoveShop:
				if (auto* shop = Shops::ById(p.shopId)) {
					if (p.fresh) {
						Shops::Unpacked(*shop);
					} else {
						Shops::Moved(*shop);
					}
				}
				Terrain::AfterChange(Terrain::Refresh());  // the ground meets it where it stands now (and goes back where it was)
				break;
			}
			// (whether people can still get round: told once the floor plan's made again with it in, Customers. Asked here,
			// right as it went down, it was the floor plan from before it)
			// Loaded again from its model where it stands: its collision back (the preview's had been put on the layer
			// nothing touches, and a switch off and on in one frame kept that 3D: placed pieces had none). A chair is
			// sat on once it's loaded properly too. The walk grid's read again when it's in.
			if (!ref->As<RE::Actor>()) {
				// (a good moved on a shelf changes nobody's way about: the floor plan, the navmesh and its cut made
				// again for each one cost a 30 ms hitch, every time a thing was put down again)
				if (Goods::IsGood(ref)) {
					World::Reload(ref, [] {});
				} else {
					World::Reload(ref, [] { Customers::LayoutChanged(); });
				}
			}
		}

		bool OwnedPiece(const RE::TESObjectREFR* a_ref)
		{
			auto* s = Shops::Furnishing();
			Shops::Shop* gs = nullptr;
			return s && a_ref && (std::find(s->furniture.begin(), s->furniture.end(), a_ref->GetFormID()) != s->furniture.end() ||
									 std::find(s->yard.begin(), s->yard.end(), a_ref->GetFormID()) != s->yard.end() ||
									 (Goods::IsGood(a_ref, &gs) && gs == s));
		}

	}

	// ---- how a good comes to hand the first time (before any of its kind has been put down: then as that was).
	// Flips, in quarter turns: end over end (the Flip key, tilt), onto its side (the side flip key, roll). Added to
	// as goods are found to lie better another way
	namespace
	{
		struct Rest
		{
			RE::FormID       id;    // (Skyrim.esm's, or 0)
			std::string_view name;  // (or by its name, as any mod's of the same thing)
			int              ends;  // end over end
			int              sides; // onto its side
		};
		constexpr Rest kRests[] = {
			{ 0x000722BD, "Venison Chop", 2, 1 },    // cooked venison (FoodVenisonCooked): over, and on its side (as you put one)
			{ 0, "Hearty Venison Chop", 2, 1 },
			{ 0, "Cooked Venison", 2, 1 },
			{ 0x00064B41, "Potato", 0, 1 },          // a potato on its side (FoodPotato)
			{ 0x000669A5, "Leek", 0, 1 },            // a leek lying down (FoodLeek)
		};
	}

	bool PicturePose(const RE::TESBoundObject* a_base, float& a_tilt, float& a_roll, float& a_turn)
	{
		a_tilt = a_roll = a_turn = 0.0f;
		if (!a_base || !CatalogOf(a_base)) {
			return false;  // (a good: Phantasm draws it as the inventory shows it)
		}
		// Which way its front faces, in its model. Checked against all of the game's models (each drawn from both sides
		// and compared): what you sit at or work at (furniture: chairs, benches, workbenches) faces
		// +Y, its back at -Y; everything else (shelves, cupboards, chests, counters, cases, clutter) faces -Y; a wall
		// piece faces away from the side that goes to the wall (WallBack). The picture is drawn from its +Y side, so
		// a piece is turned about the vertical to face it.
		const auto& bd = a_base->boundData;
		const float x0 = bd.boundMin.x, x1 = bd.boundMax.x, y0 = bd.boundMin.y, y1 = bd.boundMax.y;
		const float dx = (std::max)(1.0f, x1 - x0), dy = (std::max)(1.0f, y1 - y0), dz = static_cast<float>(bd.boundMax.z - bd.boundMin.z);
		const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1);
		float       fx = 0.0f, fy = 1.0f;  // (its front)
		if (BracketSign(CatalogOf(a_base))) {
			fx = 1.0f, fy = 0.0f;  // (a sign: its board, not its end, the bracket to one side)
		} else if (IsWallPiece(a_base)) {
			const auto back = WallBack(a_base);
			fx = back.axis == 0 ? -back.sign : 0.0f;
			fy = back.axis == 1 ? -back.sign : 0.0f;
		} else if (!IsCeilingPiece(a_base)) {
			// (some face another way, seen in their models: the market display shelves' tiers, the open chest's lid at
			// the back, the skull's face, the hand carts' handles and the campfire's stones face +Y; the archery
			// target and the deer skull face -X)
			struct Facing
			{
				std::string_view name;
				float            fx, fy;
			};
			static constexpr Facing kFacing[] = { { "Whiterun Market Display Shelf 1", 0, 1 }, { "Whiterun Market Display Shelf 2", 0, 1 },
				{ "Whiterun Market Display Shelf 3", 0, 1 }, { "Open Chest", 0, 1 }, { "Skull", 0, 1 }, { "Campfire", 0, 1 },
				{ "Hand Cart", 0, 1 }, { "Hand Cart 2", 0, 1 }, { "Archery Target", -1, 0 }, { "Deer Skull", -1, 0 },
				{ "Human Skull", 0, 1 }, { "Horned Deer Skull", -1, 0 },  // (made as the Skull and the Deer Skull are)
				{ "Ladder", 0, -1 },  // (its rungs, not its edge)
				// (Hearthfire's trophies: most look along +X, some +Y; the mudcrab, the slaughterfish and the Dwarven
				// spider -Y, as the rest of the clutter)
				{ "Snow Bear Trophy", 1, 0 }, { "Chaurus Trophy", 1, 0 }, { "Cow Trophy", 1, 0 }, { "Dragon Skull Trophy", 1, 0 },
				{ "Draugr Trophy", 1, 0 }, { "Draugr Trophy 2", 1, 0 }, { "Elk Trophy", 1, 0 }, { "Falmer Trophy", 1, 0 },
				{ "Falmer Trophy 2", 1, 0 }, { "Frostbite Spider Trophy", 1, 0 }, { "Goat Trophy", 1, 0 }, { "Horker Trophy", 1, 0 },
				{ "Sabre Cat Trophy", 1, 0 }, { "Ice Wolf Trophy", 1, 0 }, { "Red Wolf Trophy", 1, 0 }, { "Bear Trophy", 0, 1 },
				{ "Dwarven Sphere Trophy", 0, 1 }, { "Hagraven Trophy", 0, 1 }, { "Skeever Trophy", 0, 1 }, { "Skeleton Trophy", 0, 1 },
				{ "Spriggan Trophy", 0, 1 }, { "Cave Troll Trophy", 0, 1 }, { "Frost Troll Trophy", 0, 1 }, { "Frost Troll Trophy 2", 0, 1 } };
			const auto* e = CatalogOf(a_base);
			const auto* own = e ? std::find_if(std::begin(kFacing), std::end(kFacing), [&](const Facing& f) { return f.name == e->name; }) : std::end(kFacing);
			fy = a_base->Is(RE::FormType::Furniture) ? 1.0f : -1.0f;
			PieceRest(a_base, a_tilt, a_roll);  // (a door made lying down: stood up, its face then along Y)
			const bool lying = std::fabs(a_tilt) > 0.01f || std::fabs(a_roll) > 0.01f;
			const bool cornerX = std::fabs(x0) < 0.15f * dx || std::fabs(x1) < 0.15f * dx;
			const bool cornerY = std::fabs(y0) < 0.15f * dy || std::fabs(y1) < 0.15f * dy;
			const bool stairs = e && e->sub && std::string_view(e->sub) == "Stairs";  // (seen from the foot, not the side)
			if (own != std::end(kFacing)) {
				fx = own->fx, fy = own->fy;
			} else if (lying) {
				fx = 0.0f, fy = 1.0f;
			} else if (!stairs && dx < 0.5f * dy && dz > 2.0f * dx) {
				fx = 1.0f, fy = 0.0f;  // (upright and flat, facing along X: a door, a fence, a wagon wheel)
			} else if (cornerX && cornerY && std::fabs(cx) > 0.25f * dx && std::fabs(cy) > 0.25f * dy) {
				fx = cx > 0.0f ? 1.0f : -1.0f, fy = cy > 0.0f ? 1.0f : -1.0f;  // (made round a corner at its origin: faces out of it)
			}
		}
		constexpr float kHalfPi = 1.57079633f;
		a_turn = kHalfPi - std::atan2(fy, fx);  // (turned about the vertical so its front faces +Y)
		return true;
	}

	bool IsTablePiece(const RE::TESBoundObject* a_base)
	{
		const auto* e = a_base ? CatalogOf(a_base) : nullptr;
		return e && e->cat == EspIds::Cat::Table;
	}

	void GoodRest(const RE::TESBoundObject* a_base, float& a_tilt, float& a_roll)
	{
		if (!a_base) {
			return;
		}
		if (a_base->Is(RE::FormType::SoulGem)) {
			// A soul gem lies on its side, along the shelf: one made standing (taller than it's long) is laid down; one
			// made lying already (the empty Common and Lesser: 8 and 12 high, twice that long) is left as made: laid
			// down again it stood on its edge, a tent of crystal
			// (by its model's own points once they've been read: a record's bounds needn't be its model's. The empty
			// Lesser's record has it lying, 12 high; its model, the filled one's too, stands 20 high: it went out
			// standing, the filled one lying)
			bool stands = false;
			if (!GemStands(a_base, stands)) {
				const auto& bd = a_base->boundData;
				const float tall = static_cast<float>(bd.boundMax.z - bd.boundMin.z);
				const float lng = static_cast<float>((std::max)(bd.boundMax.x - bd.boundMin.x, bd.boundMax.y - bd.boundMin.y));
				stands = tall > lng;
			}
			a_tilt = 0.0f;
			a_roll = stands ? kPi * 0.5f : 0.0f;
			return;
		}
		const std::string_view name = a_base->GetName() ? a_base->GetName() : "";
		for (const auto& r : kRests) {
			if ((r.id && a_base->GetFormID() == r.id) || (!r.name.empty() && name == r.name)) {
				a_tilt = kPi * 0.5f * static_cast<float>(r.ends);
				a_roll = kPi * 0.5f * static_cast<float>(r.sides);
				return;
			}
		}
	}

	bool LowestNow(RE::TESObjectREFR* a_ref, float& a_z, std::string& a_how, bool* a_exact)
	{
		if (a_exact) {
			*a_exact = false;
		}
		auto* root = a_ref ? a_ref->Get3D() : nullptr;
		auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
		if (!root || !base) {
			return false;
		}
		// its model's points through its 3D as it stands (where it's drawn, at the size it's drawn)
		if (const auto* pts = PointsOf(base, a_ref)) {
			const auto& w = root->world;
			float       low = 1e9f;
			for (const auto& pt : *pts) {
				const RE::NiPoint3 q = w.rotate * pt;
				low = (std::min)(low, q.z * w.scale + w.translate.z);
			}
			a_z = low;
			a_how = fmt::format("its model's points, drawn at scale {:.3f}", w.scale);
			if (a_exact) {
				*a_exact = std::isfinite(low);
			}
			return std::isfinite(low);
		}
		// else its collision as it stands
		const float inv = RE::bhkWorld::GetWorldScaleInverse();
		float       low = 1e9f;
		RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_c) {
			auto* body = a_c && a_c->body ? ::netimmerse_cast<RE::bhkRigidBody*>(a_c->body.get()) : nullptr;
			if (body) {
				RE::hkAabb box;
				TightAabb(body, box);
				alignas(16) float mn[4]{};
				_mm_store_ps(mn, box.min.quad);
				low = (std::min)(low, mn[2] * inv);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (low < 1e8f) {
			a_z = low;
			a_how = "its collision (its model unreadable: skinned?)";
			return true;
		}
		a_z = a_ref->GetPosition().z + static_cast<float>(base->boundData.boundMin.z) * root->world.scale;
		a_how = "its record's box";
		return true;
	}

	bool Begin(Purpose a_purpose, RE::TESBoundObject* a_base, sim::ShopKind a_kind, int a_catalog, RE::FormID a_moving)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || g_preview) {
			return false;
		}
		// A good drawn by bones (a pheasant's or chicken's breast) is placed as itself, not a copy: its bone settles
		// on its own and every copy of it came out in another spot from the one it showed in. Taken out of storage
		// now, moved about in your hands as you aim, put down where it is (back into storage if you cancel)
		if (a_purpose == Purpose::Good && a_base && World::SkinnedModel(a_base)) {
			if (auto* s = Shops::Current()) {
				float tilt = 0.0f, roll = 0.0f;
				if (const auto it = g_lastTurn.find(a_base->GetFormID()); it != g_lastTurn.end()) {
					tilt = it->second.tilt;
					roll = it->second.roll;
				} else {
					GoodRest(a_base, tilt, roll);
				}
				const float  yaw = player->GetAngleZ();
				RE::NiPoint3 at = player->GetPosition() + RE::NiPoint3(std::sin(yaw) * 80.0f, std::cos(yaw) * 80.0f, 60.0f);
				if (auto* real = Goods::PutOut(*s, a_base, at, yaw + kPi, tilt, roll)) {
					Goods::InHand(real);
					spdlog::info("Placing: {} is placed as itself (drawn by bones: a copy settles elsewhere)", a_base->GetName());
					if (Begin(Purpose::Move, a_base, a_kind, a_catalog, real->GetFormID())) {
						g_preview->fromStorage = true;
						return true;
					}
					Goods::PutAway(*s, real->GetFormID());
					return false;
				}
				World::Notify(Lang::T("There's none of that left in storage"));
				return false;
			}
		}
		Preview p;
		p.purpose = a_purpose;
		p.base = a_base;
		p.kind = a_kind;
		p.catalog = a_catalog;
		p.good = a_purpose == Purpose::Good || (a_purpose == Purpose::Move && Goods::IsGood(World::ByID(a_moving)));
		p.wall = (a_purpose == Purpose::Furniture || a_purpose == Purpose::Move) && IsWallPiece(a_base);
		if (a_purpose == Purpose::Furniture || a_purpose == Purpose::Move) {
			Shops::Furnishing(&p.outside);
		}
		p.ceiling = (a_purpose == Purpose::Furniture || a_purpose == Purpose::Move) && IsCeilingPiece(a_base);
		p.rug = (a_purpose == Purpose::Furniture || a_purpose == Purpose::Move) && IsRug(a_base);
		if ((a_purpose == Purpose::Furniture || a_purpose == Purpose::Good) && a_base) {
			if (const auto it = g_lastTurn.find(a_base->GetFormID()); it != g_lastTurn.end()) {
				p.turn = it->second.turn;  // (as the last of these was put down)
				p.tilt = it->second.tilt;
				p.roll = it->second.roll;
				p.fineTurn = it->second.fine;
				p.scale = a_purpose == Purpose::Furniture ? it->second.scale : 1.0f;
				if (!CanFlip(p)) {
					p.tilt = p.roll = 0.0f;
				}
			} else if (a_purpose == Purpose::Good) {
				GoodRest(a_base, p.tilt, p.roll);  // (how it comes to hand the first time: some lie better turned)
				// (a necklace: its pendant toward you, the chain away. Made the other way round, it lay pendant to the
				// back of the case)
				const auto* arm = a_base->As<RE::TESObjectARMO>();
				if (IsJewelry(a_base) && arm && arm->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kAmulet)) {
					p.turn = kPi;
				}
			} else if (CanFlip(p) && !p.wall) {
				PieceRest(a_base, p.tilt, p.roll);
			}
		}
		RE::TESObjectREFR* ref = nullptr;
		if (a_purpose == Purpose::Move || a_purpose == Purpose::MoveShop) {
			ref = World::ByID(a_moving);
			if (!ref) {
				return false;
			}
			p.oldPos = ref->GetPosition();
			// (a piece of furniture keeps the game's angles, a good Hearthshop's own (Goods puts it back just so each
			// time its 3D loads): World::OurAngles)
			const RE::NiPoint3 was = World::OurAngles(ref->GetAngle());
			p.oldYaw = was.z;
			if (a_purpose == Purpose::Move) {
				if (auto* s = Shops::Furnishing()) {
					RemoveParts(*s, ref->GetFormID());  // (back with it where it's put down, or where it was)
				}
			}
			if (p.good || CanFlip(p)) {
				// Its flips only, in quarter turns: what it stands on tips it as well (a case's sloping bed), and that
				// is added again where it's put. Taken whole, a necklace moved in a case came out tipped twice the bed's
				// slope (0.21 became 0.42), and every one after it of the same kind came to hand tipped like that too
				p.oldTilt = was.x;
				p.oldRoll = was.y;
				const float q = kPi * 0.5f;
				p.tilt = std::round(p.oldTilt / q) * q;
				p.roll = std::round(p.oldRoll / q) * q;
			}
			p.turn = p.oldYaw - (player->GetAngleZ() + kPi - DoorOut(p));
			Display::Clear(ref->GetFormID());
			if (a_purpose == Purpose::MoveShop) {
				p.shopId = static_cast<int>(a_catalog);  // (the shop's id comes in the catalog slot)
			}
			if (auto* shop = a_purpose == Purpose::MoveShop ? Shops::ById(p.shopId) : nullptr; shop && shop->packed) {
				// set up from packed: brought over to you hidden, and shown (as a preview, 10 m ahead) once it's here
				p.fresh = true;
				p.arriving = true;
				ref->MoveTo(player);
				p.push = 0.0f;
				p.turn = 0.0f;
			} else if (a_purpose == Purpose::MoveShop) {
				// held where it is now: starting at 10 m in front would jump it
				const float d = World::Dist2D(player->GetPosition(), p.oldPos);
				float       half = 600.0f;
				const auto& bd = a_base->boundData;
				half = (std::max)({ std::fabs(static_cast<float>(bd.boundMin.x)), std::fabs(static_cast<float>(bd.boundMax.x)),
					std::fabs(static_cast<float>(bd.boundMin.y)), std::fabs(static_cast<float>(bd.boundMax.y)) });
				p.push = d - Config::Get().buildDistance - half;
			}
		} else {
			ref = World::Place(player, a_base, true);
			if (!ref) {
				return false;
			}
		}
		p.ref = ref->GetFormID();
		// its size: one being moved as it is; a new one as the last of these was made
		if (a_purpose == Purpose::Move) {
			p.scale = ref->GetScale();
		} else if (a_purpose == Purpose::Furniture && std::fabs(ref->GetScale() - p.scale) > 0.001f) {
			ref->SetScale(p.scale);
		}
		// a preview has no collision (it doesn't push you or anyone about, and things don't land on it): the flag is
		// only read as its model loads, so it's loaded again now; putting it down (Settle) gives it back
		ref->SetCollision(false);
		if (!ref->As<RE::Actor>()) {  // (a character switched off and on in one frame can be left without its 3D: a mannequin)
			ref->Disable();
			if (!p.arriving) {
				ref->Enable(false);
			}
		}
		// one already in the world (being moved): touching nothing from now, before it's moved in front of you
		if (auto* node = ref->Get3D()) {
			node->SetCollisionLayer(RE::COL_LAYER::kNonCollidable);
			p.ghost = node;
		}
		// Where it goes. A new one: well under you till its model's in and touches nothing (its first frame in, solid,
		// where you stood, could shove you down through a stair), then to where it goes
		{
			RE::NiPoint3 pos;
			float        yaw = 0.0f;
			Aim(p, ref, pos, yaw);
			Put(p, ref, p.ghost || p.arriving || ref->As<RE::Actor>() ? pos : player->GetPosition() - RE::NiPoint3(0.0f, 0.0f, 4000.0f), yaw);
			p.last = pos;
		}
		{
			const char* model = nullptr;
			if (auto* m = a_base->As<RE::TESModel>()) {
				model = m->GetModel();
			}
			spdlog::info("Placing: {:08X} ({}) as {:08X}, model {}", a_base->GetFormID(), a_base->GetName() ? a_base->GetName() : "?",
				ref->GetFormID(), model && *model ? model : "(none)");
		}
		g_preview = p;
		Controls(true);
		Overlay::SetHud(true);  // the keys, at the bottom of the screen
		// (the keys are in the panel in the corner: no note each time something's in hand)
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
			return fail(Lang::T("Hearthshop.esp hasn't been built for this version yet"));
		}
		if (!Shops::Furnishing()) {
			return fail(Lang::T("Stand in your shop (or in its yard outside) to furnish it"));
		}
		if (g_preview) {
			return fail(Lang::T("You're already placing something"));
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
		auto* s = Shops::Furnishing();
		auto* base = CatalogBaseOf(a_catalog);
		if (!CanFurnish() || !s || !base) {
			return false;
		}
		return Begin(Purpose::Furniture, base, s->kind, a_catalog);
	}

	bool PlaceGood(RE::TESBoundObject* a_item)
	{
		auto* s = Shops::Current();
		if (!CanFurnish() || !s || !a_item) {
			return false;
		}
		return Begin(Purpose::Good, a_item, s->kind);
	}

	bool MoveShop(int a_shopId)
	{
		auto* s = Shops::ById(a_shopId);
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* b = s ? World::ByID(s->building) : nullptr;
		if (!s || !b || !player || g_preview) {
			return false;
		}
		if (s->packed) {
			auto* cell = player->GetParentCell();
			if (!cell || !cell->IsExteriorCell()) {
				World::Notify(Lang::T("A shop has to be set up outdoors"));
				return false;
			}
			return Begin(Purpose::MoveShop, b->GetBaseObject(), s->kind, a_shopId, s->building);
		}
		auto* ws = player->GetWorldspace();
		if (!ws || ws->GetFormID() != s->worldspace || World::Dist2D(player->GetPosition(), b->GetPosition()) > 6000.0f) {
			World::Notify(Lang::T("Go to the shop (outside it) to move it"));
			return false;
		}
		Customers::SendAllHome();
		return Begin(Purpose::MoveShop, b->GetBaseObject(), s->kind, a_shopId, s->building);
	}

	bool MovePiece(RE::FormID a_ref)
	{
		auto* s = Shops::Furnishing();
		auto* r = World::ByID(a_ref);
		if (!CanFurnish() || !s || !r || !OwnedPiece(r)) {
			return false;
		}
		return Begin(Purpose::Move, r->GetBaseObject(), s->kind, -1, a_ref);
	}

	void RemovePiece(RE::FormID a_id)
	{
		auto* s = Shops::Furnishing();
		auto* a_ref = World::ByID(a_id);
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!s || !a_ref || !player || !OwnedPiece(a_ref)) {
			return;
		}
		// what's in it comes back to you
		if (auto* base = a_ref->GetBaseObject(); base && (base->Is(RE::FormType::Container) || a_ref->As<RE::Actor>())) {  // (a mannequin's clothes too)
			int moved = 0;
			for (auto& [item, data] : a_ref->GetInventory()) {
				if (item && data.first > 0) {
					a_ref->RemoveItem(item, data.first, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, player);
					moved += data.first;
				}
			}
			if (moved > 0) {
				World::Notify(moved == 1 ? std::string(Lang::T("1 item from it put in your pack")) : Lang::F("{count} items from it put in your pack", fmt::arg("count", moved)));
			}
		}
		Display::Clear(a_id);
		s->furniture.erase(std::remove(s->furniture.begin(), s->furniture.end(), a_id), s->furniture.end());
		s->names.erase(a_id);
		s->yard.erase(std::remove(s->yard.begin(), s->yard.end(), a_id), s->yard.end());
		RemoveParts(*s, a_id);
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

	RE::FormID HeldRef() { return g_preview ? g_preview->ref : 0; }

	bool LayoutBlocked() { return Customers::LayoutBlocked(); }

	std::vector<std::pair<std::string, std::string>> Keys()
	{
		const auto& c = Config::Get();
		// (the mouse's buttons as words, then " / " and the keys: the workshop bar takes "Right-click / " off the front)
		const std::string click = Lang::T("Click"), right = Lang::T("Right-click"), middle = Lang::T("Middle-click");
		std::vector<std::pair<std::string, std::string>> k;
		k.push_back({ c.placeKey > 0 ? click + " / " + Config::KeyName(c.placeKey) : click, Lang::T("Put it down") });
		k.push_back({ right + " / " + Config::KeyName(c.ledgerKey) + (c.cancelKey > 0 ? std::string(" / ") + Config::KeyName(c.cancelKey) : std::string()),
			Lang::T("Cancel") });
		k.push_back({ Lang::T("Wheel"), c.fineKey > 0 ? Lang::F("Turn (hold {key}: finely)", fmt::arg("key", Config::KeyName(c.fineKey))) : std::string(Lang::T("Turn")) });
		k.push_back({ fmt::format("{} / {}", Config::KeyName(c.rotateLeftKey), Config::KeyName(c.rotateRightKey)), Lang::T("Turn") });
		if ((g_preview->purpose == Purpose::Furniture || g_preview->purpose == Purpose::Move) && (c.scaleUpKey > 0 || c.scaleDownKey > 0) &&
			!(World::ByID(g_preview->ref) && World::ByID(g_preview->ref)->As<RE::Actor>())) {
			k.push_back({ fmt::format("{} / {}", Config::KeyName(c.scaleUpKey), Config::KeyName(c.scaleDownKey)),
				Lang::F("Bigger / smaller ({percent}%)", fmt::arg("percent", static_cast<int>(std::round(g_preview->scale * 100.0f)))) });
		}
		if (c.wheelMoveKey > 0) {
			k.push_back({ Lang::F("{key} + wheel", fmt::arg("key", Config::KeyName(c.wheelMoveKey))), Lang::T("Nearer / further") });
		}
		if (c.snap && c.freeKey > 0) {
			k.push_back({ Lang::F("{key} (hold)", fmt::arg("key", Config::KeyName(c.freeKey))), Lang::T("No snapping") });
		}
		if (c.nearerKey > 0 || c.furtherKey > 0) {
			k.push_back({ fmt::format("{} / {}", Config::KeyName(c.nearerKey), Config::KeyName(c.furtherKey)), Lang::T("Nearer / further") });
		}
		k.push_back({ Lang::F("{key} (hold)", fmt::arg("key", fmt::format("{} / {}", Config::KeyName(c.raiseKey), Config::KeyName(c.lowerKey)))),
			Lang::T("Up / down") });
		if (g_preview && CanFlip(*g_preview)) {
			if (c.flipKey > 0) {
				k.push_back({ Config::KeyName(c.flipKey), Lang::T("Flip") });
			}
			if (c.sideFlipKey > 0) {
				k.push_back({ Config::KeyName(c.sideFlipKey), Lang::T("Flip on its side") });
			}
		}
		k.push_back({ c.lookKey > 0 ? middle + " / " + Config::KeyName(c.lookKey) : middle,
			g_preview && g_preview->looking ? Lang::T("Back to aiming") : Lang::T("Look around it") });
		return k;
	}

	void Tick(float a_dt)
	{
		TickArrivals(a_dt);
		if (!g_preview) {
			return;
		}
		Perf::Timed t("placing (each frame)");
		g_preview->age += a_dt;
		// a preview shows at once, whole: the game fades a model in as it loads (a second or so, see-through and
		// shimmering till then), and each preview is loaded fresh (taken out, or switched off and on to drop its
		// collision): held at full from its first frame
		if (auto* r = World::ByID(g_preview->ref)) {
			if (auto* node = r->Get3D()) {
				if (auto* fade = node->AsFadeNode()) {
					fade->GetRuntimeData().currentFade = 1.0f;
				}
			}
		}
		// a preview touches nothing: its collision on the layer nothing hits (switching collision off didn't hold)
		if (auto* r = World::ByID(g_preview->ref)) {
			if (auto* node = r->Get3D(); node && node != g_preview->ghost) {
				node->SetCollisionLayer(RE::COL_LAYER::kNonCollidable);
				g_preview->ghost = node;
				// (the log: its collision as held, each piece's layer and whether the game knows it's this reference's.
				// A necklace was hit by the aim as if it were something else)
				int         n = 0, known = 0;
				std::string layers;
				RE::BSVisit::TraverseScenegraphCollision(node, [&](RE::bhkNiCollisionObject* a_c) {
					auto* body = a_c && a_c->body ? static_cast<RE::bhkWorldObject*>(a_c->body.get()) : nullptr;  // (a collision object's body is one)
					auto* hk = body ? static_cast<RE::hkpWorldObject*>(body->referencedObject.get()) : nullptr;
					if (hk) {
						++n;
						const auto layer = static_cast<std::uint32_t>(hk->collidable.GetCollisionLayer());
						const bool mine = RE::TESHavokUtilities::FindCollidableRef(hk->collidable) == r;
						known += mine ? 1 : 0;
						layers += fmt::format("{}{}{}", layers.empty() ? "" : ", ", layer, mine ? "" : " (not known as it)");
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				std::string nodes;
				RE::BSVisit::TraverseScenegraphCollision(node, [&](RE::bhkNiCollisionObject* a_c) {
					if (auto* so = a_c ? a_c->sceneObject : nullptr) {
						const auto d = so->world.translate - node->world.translate;
						nodes += fmt::format(" [{}: {:.1f},{:.1f},{:.1f}]", so->name.c_str() ? so->name.c_str() : "?", d.x, d.y, d.z);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				spdlog::info("Placing: {:08X}'s model is in: {} piece(s) of collision{}{}; their nodes from its origin:{}", r->GetFormID(), n, n ? ", on layers " : "",
					layers, nodes);
				// a soul gem coming to hand the first time: laid as its model is, now its model's read (it was turned
				// by its record's bounds, which needn't be its model's)
				if (g_preview->good && g_preview->base && g_preview->base->Is(RE::FormType::SoulGem) && !g_lastTurn.count(g_preview->base->GetFormID())) {
					PointsOf(g_preview->base, r);
					bool stands = false;
					if (GemStands(g_preview->base, stands)) {
						g_preview->tilt = 0.0f;
						g_preview->roll = stands ? kPi * 0.5f : 0.0f;
						spdlog::info("Placing: {} laid by its model ({}): roll {:.2f}", g_preview->base->GetName(), stands ? "made standing" : "made lying",
							g_preview->roll);
					}
				}
			}
		}
		if (g_preview->age - a_dt < 2.0f && g_preview->age >= 2.0f && !g_preview->arriving) {
			if (auto* r = World::ByID(g_preview->ref); r && !r->Get3D()) {
				spdlog::warn("Placing: {:08X}'s model hasn't loaded after 2 s", r->GetFormID());
				World::Notify(Lang::T("Its model didn't load (see Hearthshop.log)"));
			}
		}
		// held: up and down (faster for a building), as long as the key is down
		{
			const bool  building = g_preview->purpose == Purpose::Building || g_preview->purpose == Purpose::MoveShop;
			const float speed = building ? 160.0f : 60.0f;
			if (Config::IsHeld(Config::Get().raiseKey)) {
				g_preview->raise += speed * a_dt;
			}
			if (Config::IsHeld(Config::Get().lowerKey)) {
				g_preview->raise -= speed * a_dt;
			}
			g_preview->raise = std::clamp(g_preview->raise, -1500.0f, 1500.0f);
		}
		auto* ref = World::ByID(g_preview->ref);
		if (ref && g_preview->arriving) {
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || ref->GetParentCell() != player->GetParentCell()) {
				if (g_preview->age > 10.0f) {
					World::Notify(Lang::T("It couldn't be brought here"));
					Cancel();
				}
				return;  // (still on its way)
			}
			RE::NiPoint3 pos;
			float        yaw = 0.0f;
			Aim(*g_preview, ref, pos, yaw);
			Put(*g_preview, ref, pos, yaw);
			g_preview->last = pos;
			ref->SetCollision(false);
			ref->Enable(false);
			g_preview->arriving = false;
			return;
		}
		if (ref && g_preview->looking) {
			// it stays where it is; the arrow keys still turn, raise and lower it
			RE::NiPoint3 pos = g_preview->heldPos;
			pos.z += g_preview->raise - g_preview->heldRaise;
			const float yaw = g_preview->heldYaw + (g_preview->turn - g_preview->heldTurn);
			Put(*g_preview, ref, pos, yaw);
			g_preview->last = pos;
			g_preview->valid = true;
			FollowParts(*g_preview, pos, yaw);
			return;
		}
		if (ref && g_preview->good && !g_preview->still && ref->Is3DLoaded()) {
			ref->SetMotionType(RE::hkpMotion::MotionType::kKeyframed, false);  // (it doesn't drop while it's aimed)
			g_preview->still = true;
		}
		const bool furniture = g_preview->purpose == Purpose::Furniture || g_preview->purpose == Purpose::Move || g_preview->purpose == Purpose::Good;
		bool outsideNow = false;
		if (!ref || (furniture && !Shops::Furnishing(&outsideNow)) || (furniture && outsideNow != g_preview->outside) ||
			(g_preview->purpose == Purpose::Good && !Shops::Current())) {
			Cancel();  // gone, or (furniture) you walked out of the shop, or out of its yard
			return;
		}
		RE::NiPoint3 pos;
		float        yaw = 0.0f;
		g_preview->valid = Aim(*g_preview, ref, pos, yaw);
		// A good jumping somewhere else for a frame (a basket stuttered, and went down where the odd frame put it, under
		// the floor): it stays where it shows till the new spot holds three frames running. Where it's put down is
		// where it showed
		if (g_preview->good && g_preview->valid && g_preview->age > 0.3f) {
			auto& p = *g_preview;
			if (p.shown && pos.GetDistance(*p.shown) > 12.0f) {
				if (p.candidate && pos.GetDistance(*p.candidate) < 4.0f) {
					++p.candidateFrames;
				} else {
					p.candidate = pos;
					p.candidateFrames = 1;
				}
				if (p.candidateFrames < 3) {
					pos = *p.shown;
					yaw = p.shownYaw;
				}
			}
			if (!p.shown || pos.GetDistance(*p.shown) <= 12.0f || p.candidateFrames >= 3) {
				p.shown = pos;
				p.shownYaw = yaw;
				if (p.candidateFrames >= 3) {
					p.candidate.reset();
					p.candidateFrames = 0;
				}
			}
		}
		// Jumping back and forth between two spots each frame (a necklace stuttered as it was aimed): the log says
		// both, and why each (at most every 2 s)
		{
			static RE::NiPoint3 s_prev, s_prev2;
			static std::string  s_prevWhy;
			static float        s_saidAt = -10.0f;
			const float         jump = pos.GetDistance(s_prev);
			const std::string why = (g_preview->onBoard ? g_preview->why : std::string("not on a board")) + "; " + g_preview->aimWhy;
			const bool        back = pos.GetDistance(s_prev2) < 1.0f;
			static float s_prevYaw = 0.0f;
			const float  turned = std::fabs(std::remainder(yaw - s_prevYaw, 2.0f * kPi));
			s_prevYaw = yaw;
			if (g_preview->good && (jump > 1.5f || turned > 0.05f) && g_preview->age > 0.3f && g_preview->age - s_saidAt > 0.5f) {
				s_saidAt = g_preview->age;
				spdlog::info("Placing: {} jumps {:.1f} (turns {:.2f}){} to {:.1f},{:.1f},{:.1f} ({}) from {:.1f},{:.1f},{:.1f} ({})",
					g_preview->base && g_preview->base->GetName() ? g_preview->base->GetName() : "?", jump, turned, back ? " and back" : "", pos.x, pos.y, pos.z,
					why, s_prev.x, s_prev.y, s_prev.z, s_prevWhy);
			}
			s_prev2 = s_prev;
			s_prev = pos;
			s_prevWhy = why;
		}
		if (g_preview->outside && furniture) {
			auto* s = Shops::Furnishing();
			g_preview->valid = g_preview->valid && s && Shops::InYard(*s, pos);  // (in its yard: right up to the building and on it)
		}
		if (!g_preview->ghost && !ref->As<RE::Actor>()) {
			// (its model not in yet: kept well under you till it is, and touches nothing)
			Put(*g_preview, ref, RE::PlayerCharacter::GetSingleton()->GetPosition() - RE::NiPoint3(0.0f, 0.0f, 4000.0f), yaw);
			g_preview->last = pos;
			g_preview->valid = false;
			return;
		}
		// (put every frame, moved or not: put only when it had moved, the game's own updates had their way with it
		// between times)
		Put(*g_preview, ref, pos, yaw);
		if (g_preview->good) {
			World::PinParts(ref);  // (a breast's bone: where it rests on it, not trailing behind as it's moved)
		}
		g_preview->last = pos;
		FollowParts(*g_preview, pos, yaw);
	}

	void ToggleLook();

	void OnKey(int a_scan)
	{
		if (!g_preview) {
			return;
		}
		const auto& c = Config::Get();
		const float step = c.rotateStep * kPi / 180.0f;
		if (c.lookKey > 0 && a_scan == c.lookKey) {
			ToggleLook();
			return;
		}
		// bigger, smaller (furniture and decorations): 5% a press, 1% with the fine-turn key held; a quarter to three times
		if ((c.scaleUpKey > 0 && a_scan == c.scaleUpKey) || (c.scaleDownKey > 0 && a_scan == c.scaleDownKey)) {
			if (g_preview->purpose == Purpose::Furniture || g_preview->purpose == Purpose::Move) {
				const float by = Config::IsHeld(c.fineKey) ? 0.01f : 0.05f;
				float       s = g_preview->scale + (a_scan == c.scaleUpKey ? by : -by);
				s = std::clamp(std::round(s * 100.0f) / 100.0f, 0.25f, 3.0f);
				g_preview->scale = s;
				if (auto* ref = World::ByID(g_preview->ref); ref && !ref->As<RE::Actor>()) {
					ref->SetScale(s);
				}
			}
			return;
		}
		if (g_preview->wall && g_preview->base && ((c.flipKey > 0 && a_scan == c.flipKey) || (c.sideFlipKey > 0 && a_scan == c.sideFlipKey))) {
			// on a wall: a quarter turn in the wall's plane, its back kept to the wall (Flip one way, Flip on its side
			// the other; twice, upside down), about the axis its back faces along (WallBack): X's is the tilt, Y's the roll
			const float by = (a_scan == c.flipKey ? 1.0f : -1.0f) * kPi * 0.5f;
			float&      spin = WallBack(g_preview->base).axis == 0 ? g_preview->tilt : g_preview->roll;
			(WallBack(g_preview->base).axis == 0 ? g_preview->roll : g_preview->tilt) = 0.0f;
			spin = std::fmod(spin + by + kPi * 4.0f + 0.001f, kPi * 2.0f) - 0.001f;
			if (spin < 0.0f) {
				spin = 0.0f;
			}
			return;
		}
		if (CanFlip(*g_preview) && c.sideFlipKey > 0 && a_scan == c.sideFlipKey) {
			// a quarter turn over on its side (twice: upside down that way)
			g_preview->roll = std::fmod(g_preview->roll + kPi * 0.5f + 0.001f, kPi * 2.0f) - 0.001f;
			if (g_preview->roll < 0.0f) {
				g_preview->roll = 0.0f;
			}
			return;
		}
		if (CanFlip(*g_preview) && c.flipKey > 0 && a_scan == c.flipKey) {
			// a quarter turn end over end (twice: upside down)
			g_preview->tilt = std::fmod(g_preview->tilt + kPi * 0.5f + 0.001f, kPi * 2.0f) - 0.001f;
			if (g_preview->tilt < 0.0f) {
				g_preview->tilt = 0.0f;
			}
			return;
		}
		if (c.placeKey > 0 && a_scan == c.placeKey) {
			OnMouse(0);  // (as a click)
			return;
		}
		if (c.cancelKey > 0 && a_scan == c.cancelKey) {
			Cancel();
			return;
		}
		if ((c.nearerKey > 0 && a_scan == c.nearerKey) || (c.furtherKey > 0 && a_scan == c.furtherKey)) {
			const bool  building = g_preview->purpose == Purpose::Building || g_preview->purpose == Purpose::MoveShop;
			const float by = building ? 100.0f : 20.0f;
			g_preview->push = std::clamp(g_preview->push + (a_scan == c.furtherKey ? by : -by), -2000.0f, 3000.0f);
			return;
		}
		const bool  fine = Config::IsHeld(c.fineKey);
		const float turnBy = fine ? kPi / 180.0f : step;
		if (a_scan == c.rotateLeftKey) {
			g_preview->turn -= turnBy;
			g_preview->wallTurn -= turnBy;
			g_preview->fineTurn = g_preview->fineTurn || fine;
		} else if (a_scan == c.rotateRightKey) {
			g_preview->turn += turnBy;
			g_preview->wallTurn += turnBy;
			g_preview->fineTurn = g_preview->fineTurn || fine;
		} else if (a_scan == 0x01 || a_scan == c.ledgerKey) {  // Esc, or the ledger key: never mind
			Cancel();
		}
	}

	void ToggleLook()
	{
		if (!g_preview) {
			return;
		}
		auto& p = *g_preview;
		if (!p.looking) {
			auto* ref = World::ByID(p.ref);
			if (!ref) {
				return;
			}
			p.looking = true;
			p.heldPos = p.last;
			p.heldYaw = World::OurAngles(ref->GetAngle()).z;
			p.heldTurn = p.turn;
			p.heldRaise = p.raise;
			FreeCamera(true);
			World::Notify(Lang::T("Looking around: fly with the movement keys and mouse. Click to put it here, middle-click to go back."));
		} else {
			p.looking = false;
			FreeCamera(false);
		}
	}

	void OnMouse(int a_button)
	{
		if (!g_preview) {
			return;
		}
		if (a_button == 2) {
			ToggleLook();
			return;
		}
		if (a_button == 0) {
			if (g_preview->age < 0.3f || g_preview->arriving) {
				return;  // (the click that started it, or it isn't here yet)
			}
			if (!g_preview->valid) {
				std::string why;
				auto*       s = g_preview->outside ? Shops::Furnishing() : nullptr;
				auto*       ref = World::ByID(g_preview->ref);
				World::Notify(s && ref && !Shops::InYard(*s, ref->GetPosition(), &why) ? why : std::string(Lang::T("It won't stand there")));
				return;
			}
			if (g_preview->purpose == Purpose::Furniture || g_preview->purpose == Purpose::Move || g_preview->purpose == Purpose::Good) {
				// furniture stays inside the shop: in its room, or in its yard
				auto* s = Shops::Furnishing();
				auto* ref = World::ByID(g_preview->ref);
				if (!s || !ref) {
					Cancel();
					return;
				}
				if (std::string why; g_preview->outside && !Shops::InYard(*s, ref->GetPosition(), &why)) {
					World::Notify(why);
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
		if (!g_preview) {
			return;
		}
		if (!Config::IsHeld(Config::Get().wheelMoveKey)) {  // the wheel: turn (the fine key held: a degree at a time)
			const bool  fine = Config::IsHeld(Config::Get().fineKey);
			const float step = fine ? 1.0f : Config::Get().rotateStep;
			g_preview->turn += (a_dir > 0 ? 1.0f : -1.0f) * step * kPi / 180.0f;
			g_preview->wallTurn += (a_dir > 0 ? 1.0f : -1.0f) * step * kPi / 180.0f;
			g_preview->fineTurn = g_preview->fineTurn || fine;
			return;
		}
		// the modifier (Shift) + wheel: further (up), nearer (down)
		const bool  building = g_preview->purpose == Purpose::Building || g_preview->purpose == Purpose::MoveShop;
		const float step = building ? 100.0f : 20.0f;
		g_preview->push = std::clamp(g_preview->push + (a_dir > 0 ? step : -step), -2000.0f, 3000.0f);
	}
}
