#pragma once
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// Cutting a navmesh round furniture: the floor under each piece (its footprint, an oriented box, a body's width
// wider) taken out of the navmesh, the triangles round it split at its edge, so the game's own pathing walks people
// right up to a piece and round it, never through it. Plain C++, no game: the plugin copies a navmesh's vertices and
// triangles in, and writes what comes out back (NavCut.cpp in the plugin; tests/shop_test.cpp without the game).
//
// Only what a piece touches changes. A triangle a box overlaps is split into the pieces of it outside the box (each
// convex: cut by the box's sides in turn), its neighbours get the new corners on their shared sides (so no side has a
// corner of one triangle in the middle of it, which pathing can't cross), and those are triangulated again. The
// originals changed are deleted (not moved: every other triangle keeps its number, for the doors and links that point
// at them); the new ones are added at the end, joined to each other and to the unchanged ones round them.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sim
{
	struct NavVert
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	struct NavTri
	{
		std::uint16_t v[3]{};                          // corners (anticlockwise or clockwise: kept as the original's)
		std::uint16_t n[3]{ 0xFFFF, 0xFFFF, 0xFFFF };  // the triangle across side k (corner k to k+1); 0xFFFF none
		std::uint16_t flags = 0;                       // the game's: 1|2|4 side k a link to another navmesh, 8 deleted
		std::uint16_t cover = 0;                       // the game's cover flags (dropped on new triangles)
	};

	// A piece's footprint: centre, half sizes along its own axes, its turn (radians, as the game's Z angle: its +Y
	// is (sin, cos)), and the heights between which a triangle's middle must be to be its floor
	struct NavBox
	{
		float cx = 0.0f, cy = 0.0f, hx = 0.0f, hy = 0.0f, yaw = 0.0f, z0 = 0.0f, z1 = 0.0f;
	};

	inline constexpr std::uint16_t kNavLinkFlags = 0x7;
	inline constexpr std::uint16_t kNavDeleted = 0x8;
	inline constexpr std::uint16_t kNavNone = 0xFFFF;

	struct NavCutResult
	{
		bool                                 ok = false;
		std::string                          why;           // (not ok: what went wrong; nothing's to be applied)
		std::vector<NavVert>                 newVerts;      // added after the original vertices
		std::vector<NavTri>                  newTris;       // added after the original triangles
		std::vector<std::uint16_t>           newTriSource;  // each new triangle: the original it lies in
		std::vector<std::uint16_t>           deleted;       // originals taken out (to be marked deleted, unjoined)
		std::vector<std::pair<std::uint16_t, std::array<std::uint16_t, 3>>> relinked;  // unchanged originals' new neighbours
		int                                  boxesCut = 0;      // boxes that cut something
		int                                  boxesSkipped = 0;  // left out: over a door's or a link's triangle
		int                                  boxesFailed = 0;   // left out: cut, they'd change one of those, or wouldn't cut clean
		std::string                          firstWhy;          // (some left out: why the first try failed)
		float                                areaCut = 0.0f;    // floor taken out (square units)
	};

	// a_protected: triangles never to change (a door's, the game's closed doors'); a triangle with a link to another
	// navmesh is never changed either. a_margin: added round each box (a body's half: right up to it, not into it)
	NavCutResult CutNavmesh(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris,
		const std::vector<std::uint16_t>& a_protected, const std::vector<NavBox>& a_boxes, float a_margin);

	// Coarser, for a box CutNavmesh had to leave out (over a door's or a link's triangle: a building on a cell's edge
	// outside): every other triangle whose middle is under a box taken out whole, and what was joined to it unjoined
	// from it. Nothing new is made; the triangles left out (a link's, a door's) stay as they are
	NavCutResult DropUnder(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris,
		const std::vector<std::uint16_t>& a_protected, const std::vector<NavBox>& a_boxes, float a_margin);

	// Seams: two triangles side by side on open floor, their shared side unjoined (the same two corners, or corners at
	// the same spots), which the game walks nobody across: a wall nobody can see, people stuttering at it. Joined here,
	// both ways (sides that are links to another navmesh, a door's triangles, deleted ones: left be). What's left that
	// can't be (a side lying along another's, the corners not matching): counted, the first few's middles kept for the log
	struct NavSeam
	{
		float x = 0.0f, y = 0.0f, len = 0.0f;
	};
	struct NavWeldResult
	{
		int                  joined = 0;  // sides joined (pairs)
		int                  split = 0;   // triangles split at a corner partway along their side, so it could be
		int                  wedges = 0;  // gaps between two sides from one corner filled with a triangle
		int                  open = 0;    // unjoined sides lying along another unjoined side, not joinable as they are
		std::vector<NavSeam> openAt;      // (the first 12)
	};
	NavWeldResult WeldNavmesh(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected);
}
