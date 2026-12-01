// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt), see LICENSE.txt.
#pragma once

// Small things about the game world the rest uses: rays, the camera, placing and removing references, the time.
namespace World
{
	struct Hit
	{
		RE::NiPoint3   point;
		RE::NiPoint3   normal;
		RE::TESObjectREFR* ref = nullptr;  // what was hit, if it's a reference
		RE::NiAVObject*    object = nullptr;  // (the part of a model it was: found when the reference isn't)
		float          fraction = 1.0f;
	};

	// A ray through the player's cell's physics (game units). a_ignore: a reference to look past (the preview being placed).
	bool Ray(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, Hit& a_hit, const RE::TESObjectREFR* a_ignore = nullptr);

	// The camera: where it is and where it looks (unit vector)
	bool Camera(RE::NiPoint3& a_pos, RE::NiPoint3& a_dir);

	// Could the player see this point right now (in front of the camera, nothing in the way)
	bool InView(const RE::NiPoint3& a_p, float a_maxDist = 6000.0f);

	// Place a base object at a reference (persistent, so it stays in the save); null on failure
	RE::TESObjectREFR* Place(RE::TESObjectREFR* a_at, RE::TESBoundObject* a_base, bool a_persist = true);
	// Move a reference (and its 3D) to a spot and heading
	void MoveRef(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, float a_yaw);
	// The same with a tilt (a_angle: x, y, z as the game's references hold them)
	void MoveRefAngled(RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_pos, const RE::NiPoint3& a_angle);
	// Hearthshop turns a thing (x end over end, y onto its side, z about the vertical) as NiMatrix3::
	// EulerAnglesToAxesZXY does: tipped first, then turned. The game builds a reference's 3D from its angles the other
	// way (NiMatrix3::SetEulerAnglesXYZ, as CommonLib's MoveToNode reads them back): the same angles tipped a turned
	// piece over sideways once it loaded again (the Solitude barred door, stood up, lay on its side, half in the
	// floor). These give the game's angles for Hearthshop's turn, and back.
	RE::NiPoint3 GameAngles(const RE::NiPoint3& a_ours);
	RE::NiPoint3 OurAngles(const RE::NiPoint3& a_game);
	RE::NiPoint3 OurAnglesOf(const RE::NiMatrix3& a_m);  // ours (EulerAnglesToAxesZXY) that make that turn
	// After moving something into its place: reloaded there, collision and all
	void Settle(RE::TESObjectREFR* a_ref);
	// Loaded again properly where it now stands: off now, on a moment later (switched off and on in one frame, the
	// game keeps what it had: water registered where the model first loaded, which then draws as a solid block)
	void Reload(RE::TESObjectREFR* a_ref, std::function<void()> a_after = {});  // (a_after: once its 3D is in again)
	// Disable and delete a reference we made
	void Remove(RE::TESObjectREFR* a_ref);

	RE::TESObjectREFR* ByID(RE::FormID a_id);
	RE::TESBoundObject* Gold();
	RE::TESBoundObject* XMarker();

	// The game's clock: hours since the game began, and the hour of the day
	double Hours();
	float  HourOfDay();

	float Dist2D(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b);
	float Yaw(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to);  // heading to face a point (game convention)

	// The local form ID of one of ours (Hearthshop.esp, light or full), or 0
	RE::FormID Ours(RE::FormID a_local);
	bool       IsOurs(const RE::TESForm* a_form, RE::FormID a_local);

	void Notify(const std::string& a_text, const char* a_sound = nullptr);
	// one of the game's sounds (a descriptor, SNDR) played where a ref is, in the world (not in your head)
	void SoundAt(RE::FormID a_descriptor, RE::TESObjectREFR* a_at);
	// held still by the physics: keyframed, asleep, no speed left in it (a good on a shelf)
	void Freeze(RE::TESObjectREFR* a_ref);
	void PinParts(RE::TESObjectREFR* a_ref);  // its parts hung on bones (a breast's) where they rest on them, as made, held there
	bool SkinnedModel(const RE::TESBoundObject* a_base);  // its model drawn by bones (a breast, made as a dead animal's part)
}
