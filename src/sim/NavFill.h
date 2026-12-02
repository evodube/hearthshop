#pragma once
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// Filling a navmesh out over open floor it doesn't cover. A shop's navmesh came with the room it was made for; set
// in another building, the room's floor and the navmesh don't match: open floor with no navmesh on it, where the game
// walks nobody. The plugin's walk grid knows the floor (rays down, square by square); the squares to fill come from
// it, and this lays triangles over them, up to the navmesh's edge exactly and joined to it (its triangles beside the
// new ones get the new corners on their sides, as NavCut does). Plain C++, no game.
//
// The squares (merged into rectangles) less the navmesh already there, each piece convex, every corner on a side
// put into that side, triangulated, joined. The navmesh's own triangles keep their numbers; those given a corner are
// deleted and made again at the end, the new ones added at the end.
#include "NavCut.h"

#include <cstdint>
#include <string>
#include <vector>

namespace sim
{
	// The squares: a grid (origin its corner (0,0), square size), each square to fill or not, and its floor's height
	struct NavFillArea
	{
		float                     ox = 0.0f, oy = 0.0f, cell = 24.0f;
		int                       w = 0, h = 0;
		std::vector<std::uint8_t> fill;  // w * h, row by row (y), 1: to be covered
		std::vector<float>        z;     // w * h: the floor's height there
	};

	struct NavFillResult
	{
		bool        ok = false;
		std::string why;
		int         rects = 0;       // rectangles of squares
		int         pieces = 0;      // convex pieces of floor put in
		int         dropped = 0;     // pieces left out (too thin to triangulate)
		int         added = 0;       // triangles added
		int         remade = 0;      // the navmesh's own triangles made again with a new corner on a side
		int         unjoined = 0;    // the navmesh's own triangles that couldn't take the new corners (slivers): left as they are
		float       area = 0.0f;     // floor put in (square units)
	};

	// a_verts, a_tris: changed in place (added to; triangles remade are flagged deleted and unjoined). a_protected:
	// triangles never to change (a door's): corners on their sides are left out of them, those sides left unjoined
	NavFillResult FillNavmesh(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
		const NavFillArea& a_area);

	// Triangles lying over each other on one floor, unjoined (some navmeshes have them: one reaching over three
	// others in the middle of a shop's floor, the game walking nobody from one to the other across it, people stuck
	// there going to the counter). The one lying over the most taken out, the floor it covered that the others don't
	// filled in again as above, joined to them. Not a door's, not one linked to another navmesh, not one the game
	// marks as overlapping on purpose (0x20)
	struct NavOverlapResult
	{
		bool        ok = false;
		std::string why;
		int         found = 0;     // pairs lying over each other
		int         removed = 0;   // triangles taken out and filled in again
		int         added = 0;     // triangles put in for them
		int         left = 0;      // pairs still over each other (couldn't be mended: a door's, a linked one)
		float       atX = 0.0f, atY = 0.0f;  // (where the first was)
	};
	NavOverlapResult FixOverlaps(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected);
}
