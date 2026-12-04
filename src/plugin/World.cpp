// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "World.h"
#include "EspIds.h"

namespace World
{
	namespace
	{
		bool RayOnce(RE::bhkWorld* a_world, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, Hit& a_hit)
		{
			const float     s = RE::bhkWorld::GetWorldScale();
			RE::bhkPickData pick;
			pick.rayInput.from = RE::hkVector4(a_from.x * s, a_from.y * s, a_from.z * s, 0.0f);
			pick.rayInput.to = RE::hkVector4(a_to.x * s, a_to.y * s, a_to.z * s, 0.0f);
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
			{
				RE::BSReadLockGuard lock(a_world->worldLock);
				a_world->PickObject(pick);
			}
			if (!pick.rayOutput.HasHit()) {
				return false;
			}
			const float f = pick.rayOutput.hitFraction;
			a_hit.fraction = f;
			a_hit.point = a_from + (a_to - a_from) * f;
			alignas(16) float n[4]{};
			_mm_store_ps(n, pick.rayOutput.normal.quad);
			a_hit.normal = RE::NiPoint3(n[0], n[1], n[2]);
			a_hit.ref = pick.rayOutput.rootCollidable ? RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable) : nullptr;
			a_hit.object = pick.rayOutput.rootCollidable ? RE::TESHavokUtilities::FindCollidableObject(*pick.rayOutput.rootCollidable) : nullptr;
			return true;
		}

		// a part of that reference's model (its 3D, or under it)
		bool PartOf(const RE::NiAVObject* a_o, const RE::TESObjectREFR* a_ref)
		{
			const auto* root = a_ref ? a_ref->Get3D() : nullptr;
			for (int d = 0; a_o && root && d < 64; ++d, a_o = a_o->parent) {
				if (a_o == root) {
					return true;
				}
			}
			return false;
		}
	}

	bool Ray(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, Hit& a_hit, const RE::TESObjectREFR* a_ignore)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* cell = player ? player->GetParentCell() : nullptr;
		auto* world = cell ? cell->GetbhkWorld() : nullptr;
		if (!world) {
			return false;
		}
		RE::NiPoint3 from = a_from;
		const auto   dir = a_to - a_from;
		const float  len = dir.Length();
		if (len < 0.01f) {
			return false;
		}
		const auto unit = dir / len;
		for (int k = 0; k < 12; ++k) {
			Hit h;
			if (!RayOnce(world, from, a_to, h)) {
				return false;
			}
			// (the one to look past, known by its reference, or by its model when the game can't say whose it is: a
			// necklace held to be placed was hit by the aim every frame, put where it was hit, and so crept back
			// toward your eyes, and was put out in the air in front of you)
			if (a_ignore && (h.ref == a_ignore || h.ref == player || (!h.ref && PartOf(h.object, a_ignore)))) {
				// past it, and on: from just beyond where it was hit (a ray from inside a shape doesn't hit it). Two units
				// on, it passed right through a case's bed under a necklace held 0.4 above it: on the floor under the
				// case that frame, on the bed the next, and put down under the case when it was on the floor
				from = h.point + unit * 0.1f;
				continue;
			}
			a_hit = h;
			a_hit.fraction = (a_hit.point - a_from).Length() / len;
			return true;
		}
		return false;
	}

	bool Camera(RE::NiPoint3& a_pos, RE::NiPoint3& a_dir)
	{
		auto* cam = RE::Main::WorldRootCamera();
		if (!cam) {
			return false;
		}
		a_pos = cam->world.translate;
		// a NiCamera looks down its own X axis
		const auto& m = cam->world.rotate;
		a_dir = RE::NiPoint3(m.entry[0][0], m.entry[1][0], m.entry[2][0]);
		const float l = a_dir.Length();
		if (l < 1e-4f) {
			return false;
		}
		a_dir = a_dir / l;
		return true;
	}

	bool InView(const RE::NiPoint3& a_p, float a_maxDist)
	{
		RE::NiPoint3 cp, cd;
		if (!Camera(cp, cd)) {
			return false;
		}
		auto        to = a_p - cp;
		const float d = to.Length();
		if (d > a_maxDist) {
			return false;
		}
		if (d < 1.0f) {
			return true;
		}
		to = to / d;
		if (to.Dot(cd) < 0.5f) {  // outside about 60 degrees of where the camera looks
			return false;
		}
		Hit h;
		// a body's middle: blocked before it, it can't be seen
		return !Ray(cp, a_p, h) || h.fraction > 0.97f;
	}

	RE::TESObjectREFR* Place(RE::TESObjectREFR* a_at, RE::TESBoundObject* a_base, bool a_persist)
	{
		if (!a_at || !a_base) {
			return nullptr;
		}
		auto ref = a_at->PlaceObjectAtMe(a_base, a_persist);
		return ref.get();
	}

	void MoveRef(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, float a_yaw)
	{
		if (!a_ref) {
			return;
		}
		// flat: only turned about the vertical (a reference placed at the player starts with the player's pitch)
		a_ref->SetAngle(RE::NiPoint3(0.0f, 0.0f, a_yaw));
		a_ref->SetPosition(a_pos);
		// the 3D follows the data for most things, but not for statics (a building, a shelf): set it ourselves
		if (auto* node = a_ref->Get3D()) {
			// (its size always the reference's: a tomato's, a cabbage's model gives it another, which the 3D had or
			// didn't by when it was moved, so it showed one size in the preview and, now and then, 5% bigger put
			// down. One size, the same every time)
			a_ref->Update3DPosition(true);
			node->local.scale = a_ref->GetScale();
			node->local.translate = a_pos;
			node->local.rotate.EulerAnglesToAxesZXY(0.0f, 0.0f, a_yaw);
			RE::NiUpdateData ud;
			node->Update(ud);
		}
	}

	void MoveRefAngled(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_angle)
	{
		if (!a_ref) {
			return;
		}
		// (the reference's angles the game's way: its 3D drawn our way, below, and the game's own use of the angles
		// (the collision body made from them, a soul gem's crystal hung under it; its 3D loaded again) turning it the
		// same. Kept our way, a soul gem laid on its side showed so in the preview, and lay turned another way put down)
		a_ref->SetAngle(GameAngles(a_angle));
		a_ref->SetPosition(a_pos);
		if (auto* node = a_ref->Get3D()) {
			// (its size always the reference's: a tomato's, a cabbage's model gives it another, which the 3D had or
			// didn't by when it was moved, so it showed one size in the preview and, now and then, 5% bigger put
			// down. One size, the same every time)
			a_ref->Update3DPosition(true);
			node->local.scale = a_ref->GetScale();
			node->local.translate = a_pos;
			node->local.rotate.EulerAnglesToAxesZXY(a_angle.x, a_angle.y, a_angle.z);
			RE::NiUpdateData ud;
			node->Update(ud);
		}
	}

	RE::NiPoint3 GameAngles(const RE::NiPoint3& a_ours)
	{
		if (std::fabs(a_ours.x) < 1e-4f && std::fabs(a_ours.y) < 1e-4f) {
			return a_ours;  // (turned about the vertical only: the same either way)
		}
		RE::NiMatrix3 m;
		m.EulerAnglesToAxesZXY(a_ours.x, a_ours.y, a_ours.z);
		// SetEulerAnglesXYZ(x, y, z): [0][2] = -sin y, [1][2] = sin x cos y, [2][2] = cos x cos y, [0][1] = cos y sin z,
		// [0][0] = cos y cos z; when cos y is 0, z is taken as 0 and x from [1][0], [1][1]
		const float sy = std::clamp(-m.entry[0][2], -1.0f, 1.0f);
		RE::NiPoint3 g;
		g.y = std::asin(sy);
		if (std::fabs(sy) < 0.9999f) {
			g.x = std::atan2(m.entry[1][2], m.entry[2][2]);
			g.z = std::atan2(m.entry[0][1], m.entry[0][0]);
		} else {
			g.z = 0.0f;
			g.x = std::atan2(-m.entry[2][1], m.entry[1][1]);  // ([1][1] = cos x, [2][1] = -sin x with z = 0)
		}
		return g;
	}

	RE::NiPoint3 OurAngles(const RE::NiPoint3& a_game)
	{
		if (std::fabs(a_game.x) < 1e-4f && std::fabs(a_game.y) < 1e-4f) {
			return a_game;
		}
		RE::NiMatrix3 m;
		m.SetEulerAnglesXYZ(a_game.x, a_game.y, a_game.z);
		// EulerAnglesToAxesZXY(x, y, z): [2][1] = -sin x, [2][0] = cos x sin y, [2][2] = cos x cos y, [0][1] = sin z cos x,
		// [1][1] = cos z cos x; when cos x is 0, y is taken as 0 and z from [0][0] = cos z, [1][0] = -sin z
		const float sx = std::clamp(-m.entry[2][1], -1.0f, 1.0f);
		RE::NiPoint3 o;
		o.x = std::asin(sx);
		if (std::fabs(sx) < 0.9999f) {
			o.y = std::atan2(m.entry[2][0], m.entry[2][2]);
			o.z = std::atan2(m.entry[0][1], m.entry[1][1]);
		} else {
			o.y = 0.0f;
			o.z = std::atan2(-m.entry[1][0], m.entry[0][0]);
		}
		return o;
	}

	RE::NiPoint3 OurAnglesOf(const RE::NiMatrix3& m)
	{
		// (as OurAngles, from the turn itself)
		const float  sx = std::clamp(-m.entry[2][1], -1.0f, 1.0f);
		RE::NiPoint3 o;
		o.x = std::asin(sx);
		if (std::fabs(sx) < 0.9999f) {
			o.y = std::atan2(m.entry[2][0], m.entry[2][2]);
			o.z = std::atan2(m.entry[0][1], m.entry[1][1]);
		} else {
			o.y = 0.0f;
			o.z = std::atan2(-m.entry[1][0], m.entry[0][0]);
		}
		return o;
	}

	void Settle(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return;
		}
		// reloaded where it now is, so its collision is there too (a static's collision doesn't move with its 3D)
		a_ref->SetCollision(true);
		if (a_ref->As<RE::Actor>()) {
			return;  // (a character's collision moves with it; switched off and on in one frame it can lose its 3D)
		}
		a_ref->Disable();
		a_ref->Enable(false);
	}

	void Reload(RE::TESObjectREFR* a_ref, std::function<void()> a_after)
	{
		if (!a_ref) {
			return;
		}
		a_ref->SetCollision(true);
		a_ref->Disable();
		const RE::FormID id = a_ref->GetFormID();
		std::thread([id, after = std::move(a_after)]() {
			std::this_thread::sleep_for(std::chrono::milliseconds(400));
			SKSE::GetTaskInterface()->AddTask([id]() {
				if (auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id); r && r->IsDisabled()) {
					r->Enable(false);
				}
			});
			if (after) {
				std::this_thread::sleep_for(std::chrono::milliseconds(800));  // (its 3D in again)
				SKSE::GetTaskInterface()->AddTask([after]() { after(); });
			}
		}).detach();
	}

	void Remove(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return;
		}
		a_ref->Disable();
		a_ref->SetDelete(true);
	}

	RE::TESObjectREFR* ByID(RE::FormID a_id) { return a_id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id) : nullptr; }

	RE::TESBoundObject* Gold() { return RE::TESForm::LookupByID<RE::TESBoundObject>(0x0000000F); }
	RE::TESBoundObject* XMarker() { return RE::TESForm::LookupByID<RE::TESBoundObject>(0x0000003B); }

	double Hours()
	{
		auto* cal = RE::Calendar::GetSingleton();
		return cal ? static_cast<double>(cal->GetHoursPassed()) : 0.0;
	}

	float HourOfDay()
	{
		auto* cal = RE::Calendar::GetSingleton();
		return cal ? cal->GetHour() : 12.0f;
	}

	float Dist2D(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b)
	{
		const float dx = a_a.x - a_b.x, dy = a_a.y - a_b.y;
		return std::sqrt(dx * dx + dy * dy);
	}

	float Yaw(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
	{
		// 0 faces +Y, turning clockwise: forward = (sin yaw, cos yaw)
		return std::atan2(a_to.x - a_from.x, a_to.y - a_from.y);
	}

	namespace
	{
		// The high part of our forms' IDs as the game gave them: a full plugin's load order index (0xXX000000), or for a
		// light plugin 0xFE plus its light index (0xFEXXX000). Read off one of our own forms rather than worked out from
		// the plugin's header, because on 1.5.97 light plugins load through Backported ESL Support, whose numbering
		// CommonLib's lookup doesn't follow.
		std::optional<RE::FormID> g_prefix;

		RE::FormID FindPrefix()
		{
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return 0;
			}
			for (auto* f : dh->GetFormArray<RE::TESObjectCONT>()) {
				auto* file = f ? f->GetFile(0) : nullptr;
				if (!file || _stricmp(std::string(file->GetFilename()).c_str(), EspIds::kPlugin) != 0) {
					continue;
				}
				const RE::FormID id = f->GetFormID();
				const RE::FormID prefix = (id >> 24) == 0xFE ? (id & 0xFFFFF000) : (id & 0xFF000000);
				spdlog::info("{} found: its forms are {:08X} and up (from {:08X})", EspIds::kPlugin, prefix, id);
				return prefix;
			}
			// none of ours loaded: the header's numbers, as a last try
			const RE::FormID viaLookup = dh->LookupFormID(0x800, EspIds::kPlugin);
			if (viaLookup) {
				return (viaLookup >> 24) == 0xFE ? (viaLookup & 0xFFFFF000) : (viaLookup & 0xFF000000);
			}
			spdlog::error("{} isn't loaded (none of its forms are in the game): enable it in your mod manager", EspIds::kPlugin);
			return 0;
		}
	}

	RE::FormID Ours(RE::FormID a_local)
	{
		if (!a_local) {
			return 0;
		}
		if (!g_prefix) {
			if (!RE::TESDataHandler::GetSingleton()) {
				return 0;
			}
			g_prefix = FindPrefix();
		}
		return *g_prefix ? (*g_prefix | (a_local & 0xFFF)) : 0;
	}

	bool IsOurs(const RE::TESForm* a_form, RE::FormID a_local) { return a_form && a_local && a_form->GetFormID() == Ours(a_local); }

	void Notify(const std::string& a_text, const char* a_sound) { RE::SendHUDMessage::ShowHUDMessage(a_text.c_str(), a_sound, false); }
}

namespace World
{
	void SoundAt(RE::FormID a_descriptor, RE::TESObjectREFR* a_at)
	{
		auto* desc = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_descriptor);
		auto* am = RE::BSAudioManager::GetSingleton();
		if (!desc || !am || !a_at) {
			return;
		}
		RE::BSSoundHandle h;
		if (am->GetSoundHandle(h, desc)) {
			h.SetPosition(a_at->GetPosition());
			if (auto* obj = a_at->Get3D()) {
				h.SetObjectToFollow(obj);
			}
			h.Play();
		}
	}
}

namespace World
{
	// A part's place on what it hangs from as its model was made: read from the model itself as the game keeps it
	// loaded (not a copy in the world, whose bone the physics has already moved: a breast's preview had it 2 off at
	// one spot, 1.3 off at another, while a placed one's settled 5.6 forward)
	namespace
	{
		std::map<std::pair<RE::FormID, std::string>, std::optional<RE::NiTransform>> g_rest;

		std::optional<RE::NiTransform> RestLocal(RE::TESObjectREFR* a_ref, const char* a_node)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || !a_node) {
				return std::nullopt;
			}
			const auto key = std::make_pair(base->GetFormID(), std::string(a_node));
			if (auto it = g_rest.find(key); it != g_rest.end()) {
				return it->second;
			}
			std::optional<RE::NiTransform> out;
			const auto*                    m = base->As<RE::TESModel>();
			const char*                    path = m ? m->GetModel() : nullptr;
			if (path && *path) {
				RE::NiPointer<RE::NiNode>              model;
				RE::BSModelDB::DBTraits::ArgsType      args{};
				for (const std::string p : { std::string(path), std::string("Meshes\\") + path }) {
					if (RE::BSModelDB::Demand(p.c_str(), model, args) == RE::BSResource::ErrorCode::kNone && model) {
						break;
					}
					model.reset();
				}
				if (model) {
					if (auto* o = model->GetObjectByName(a_node)) {
						out = o->local;
					}
				}
			}
			spdlog::info("Pinning: {}'s {} as made: {}", base->GetName(), a_node,
				out ? fmt::format("{:.1f},{:.1f},{:.1f} on what it hangs from", out->translate.x, out->translate.y, out->translate.z) : std::string("not found (its model not read)"));
			g_rest[key] = out;
			return out;
		}
	}

	bool SkinnedModel(const RE::TESBoundObject* a_base)
	{
		static std::map<RE::FormID, bool> s_known;
		if (!a_base) {
			return false;
		}
		if (auto it = s_known.find(a_base->GetFormID()); it != s_known.end()) {
			return it->second;
		}
		bool        skinned = false;
		const auto* m = a_base->As<RE::TESModel>();
		const char* path = m ? m->GetModel() : nullptr;
		if (path && *path) {
			RE::NiPointer<RE::NiNode>         model;
			RE::BSModelDB::DBTraits::ArgsType args{};
			for (const std::string p : { std::string(path), std::string("Meshes\\") + path }) {
				if (RE::BSModelDB::Demand(p.c_str(), model, args) == RE::BSResource::ErrorCode::kNone && model) {
					break;
				}
				model.reset();
			}
			if (model) {
				RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&](RE::BSGeometry* a_g) {
					if (a_g && a_g->GetGeometryRuntimeData().skinInstance) {
						skinned = true;
						return RE::BSVisit::BSVisitControl::kStop;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}
		s_known[a_base->GetFormID()] = skinned;
		return skinned;
	}

	void PinParts(RE::TESObjectREFR* a_ref)
	{
		auto* root = a_ref ? a_ref->Get3D() : nullptr;
		if (!root) {
			return;
		}
		const float scale = RE::bhkWorld::GetWorldScale();
		RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_c) {
			auto* so = a_c ? a_c->sceneObject : nullptr;
			auto* body = a_c && a_c->body ? ::netimmerse_cast<RE::bhkRigidBody*>(a_c->body.get()) : nullptr;
			if (!so || so == root || !so->parent || !body) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			// where it rests on what it hangs from, as made (the model's own; what the world's copy says if that can't
			// be read)
			if (const auto rest = RestLocal(a_ref, so->name.c_str())) {
				so->local = *rest;
			}
			so->world = so->parent->world * so->local;
			const RE::NiQuaternion q(so->world.rotate);
			RE::hkVector4    pos(so->world.translate.x * scale, so->world.translate.y * scale, so->world.translate.z * scale, 0.0f);
			RE::hkQuaternion rot;
			rot.vec = RE::hkVector4(q.x, q.y, q.z, q.w);
			body->SetPositionAndRotation(pos, rot);
			const RE::hkVector4 zero(0.0f, 0.0f, 0.0f, 0.0f);
			body->SetLinearVelocity(zero);
			body->SetAngularVelocity(zero);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
	}

	void Freeze(RE::TESObjectREFR* a_ref)
	{
		if (!a_ref) {
			return;
		}
		PinParts(a_ref);  // (a part hung on a bone, a breast's: where it rests, not settled off it)
		// (not woken as it's made keyframed: an awake keyframed body moves by whatever speed it had, and a potato, a
		// leek, a chop that had rocked a hair as they settled kept trembling on the shelf)
		a_ref->SetMotionType(RE::hkpMotion::MotionType::kKeyframed, false);
		if (auto* root = a_ref->Get3D()) {
			const RE::hkVector4 zero(0.0f, 0.0f, 0.0f, 0.0f);
			RE::BSVisit::TraverseScenegraphCollision(root, [&](RE::bhkNiCollisionObject* a_c) {
				auto* body = a_c && a_c->body ? ::netimmerse_cast<RE::bhkRigidBody*>(a_c->body.get()) : nullptr;
				if (body) {
					body->SetLinearVelocity(zero);
					body->SetAngularVelocity(zero);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
	}
}
