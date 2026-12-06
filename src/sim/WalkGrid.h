// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Customers' own pathfinding inside a shop. Skyrim's navmesh is baked into the cell and doesn't know about furniture
// the player moves around, so the plugin samples the floors (rays straight down per cell: every floor under it, the
// ground floor, a stair, an upper floor, each with room to stand or not) into this grid whenever the layout changes,
// and customers walk the path found here, waypoint by waypoint.
//
// Each cell (a column) holds up to kLevels floors, each at its own height. Moving to a neighbouring column goes to its
// floor within a step's height of this one (kStep): stairs join the floors, a table top or the floor above doesn't.

#include <cstdint>
#include <string>
#include <vector>

namespace sim
{
	struct Vec2
	{
		float x = 0.0f, y = 0.0f;
		float z = 0.0f;  // (the floor's height; 0 in a flat grid)
	};

	class WalkGrid
	{
	public:
		// (8: four had been too few. A column under an attic's roof and beams over a gallery and its floor, five
		// surfaces down, had the ground floor, found last, dropped: the Alchemy's way to its back room was no floor)
		static constexpr int   kLevels = 8;
		static constexpr float kStep = 40.0f;  // the most a body steps up or down from one cell to the next (a steep stair)

		// a_originX/Y: the world position of cell (0,0)'s corner; a_cell: its size in game units. a_flat: every column
		// one free floor at height 0 (else none: AddFloor them)
		void Reset(float a_originX, float a_originY, int a_w, int a_h, float a_cell, bool a_flat = true);

		// a floor in a column at a height (free, or blocked: something there, or no room to stand)
		void AddFloor(int a_x, int a_y, float a_z, bool a_blocked, int a_why = 1);
		// why a floor's blocked (for the log): 0 it isn't, 1 something in the way, 2 beside a wall or something (kept
		// off), 3 no room to stand under what's over it
		int Why(int a_x, int a_y, int a_level) const;

		// (a flat grid's way: every floor of the column)
		void SetBlocked(int a_x, int a_y, bool a_blocked, int a_why = 1);
		// one floor of a column free again (a floor kept off a wall that the game's navmesh walks all the same)
		void Free(int a_x, int a_y, int a_level);
		// one floor of a column made no place to walk (a_why: why, for the log)
		void Block(int a_x, int a_y, int a_level, int a_why);
		// why a floor's blocked, in words (Why's numbers: 1 something in the way, 2 beside a wall or something, 3 no
		// room to stand, 4 off the room's navmesh)
		static const char* WhyWord(int a_why);
		// For the log: what's at a point (its cell, every floor in it, free or why not, reached from a_from or not)
		std::string Explain(Vec2 a_p, Vec2 a_from) const;
		// For the log: a piece's four sides as BrowseSpot weighs them, each: where its spot is and why it can't be
		// stood at or walked to
		std::string ExplainBrowse(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from) const;
		bool Blocked(int a_x, int a_y) const;  // no free floor in the column (outside the grid: blocked)
		// a column's floors' states, to put back exactly as they were (a few cells blocked for a moment)
		std::uint32_t ColumnState(int a_x, int a_y) const;
		void          SetColumnState(int a_x, int a_y, std::uint32_t a_state);
		// Grow every blocked cell by a_cells (so a body, not a point, fits through what's left), floor by floor
		void Inflate(int a_cells);
		// Block an oriented box (a piece of furniture's footprint): centre (and its height), half sizes, yaw (radians,
		// game convention: 0 faces +Y, clockwise). Only the floors near the centre's height
		void BlockBox(Vec2 a_c, float a_hx, float a_hy, float a_yaw);

		int   Width() const { return w_; }
		int   Height() const { return h_; }
		float Cell() const { return cell_; }

		bool ToCell(Vec2 a_p, int& a_x, int& a_y) const;
		Vec2 ToWorld(int a_x, int a_y) const;  // the cell's centre (on its first floor)

		// The nearest free floor to a point (near its height first; a_ok false if none within a_maxCells)
		Vec2 NearestFree(Vec2 a_p, bool& a_ok, int a_maxCells = 24) const;

		// A* from one point to another, 8-way, no cutting corners, up and down stairs; then pulled tight (straight runs
		// where nothing is in the way). Empty if there's no way. The first point is the start (on a free floor), the
		// last the goal; each point carries its floor's height.
		std::vector<Vec2> FindPath(Vec2 a_from, Vec2 a_to) const;

		// Nothing blocked on the straight line between two points, along the floor from the first's height
		bool LineFree(Vec2 a_a, Vec2 a_b) const;
		// ... and a body's width either side of it too (a line that only grazed a table's padding had people walk
		// into it)
		bool LineClear(Vec2 a_a, Vec2 a_b) const;

		// Where a customer stands to look at a piece of furniture: in front of it, a_gap units off its footprint's edge,
		// on a free floor reachable from a_from. Its front: not a_back (0 +Y, 1 +X, 2 -X, 3 -Y in its own axes; -1 not
		// known), a long side, the one opening onto the most floor. a_ok false if none.
		Vec2 BrowseSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok, int a_back = -1) const;

		// Where a customer stands on one side of a piece (a_side as above) and no other: a_gap off that face, along it
		// from its middle out to its ends, on a free floor that is itself out past that face (never one round the end or
		// behind it, the nearest free floor to a point being anywhere), reachable from a_from. a_ok false if none.
		// a_centre: at the middle of that face only (out past it a little further if need be), never slid along it
		Vec2 SideSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok, int a_side, bool a_centre = false) const;
		// How much free floor opens out from the middle of that side (0 up to about 2 m); -1 if there's no free floor
		// out past it at all (against a wall, or another piece)
		float SideOpen(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, int a_side) const;

		// How many free floors can be reached from a point (for the layout check)
		int Reachable(Vec2 a_from) const;

		int Floors() const;  // free floors in all

		// (for the log's map) a column's floors, and which free floors are reached from a point
		bool                      FloorAt(int a_x, int a_y, int a_level, float& a_z, bool& a_free) const;
		// whether a point's floor (the nearest within so many cells) is one a ReachMask of this grid marks
		bool InMask(const std::vector<std::uint8_t>& a_mask, Vec2 a_p, int a_maxCells) const
		{
			int n = -1;
			return NearestNode(a_p, a_maxCells, n) && n >= 0 && static_cast<std::size_t>(n) < a_mask.size() && a_mask[static_cast<std::size_t>(n)];
		}
		std::vector<std::uint8_t> ReachMask(Vec2 a_from) const;  // (per column * kLevels + level)
		// somewhere the game couldn't walk anyone: off the grid (and round it), on that floor
		void BlockAround(Vec2 a_p, int a_cells);

	private:
		struct Floor
		{
			float        z = 0.0f;
			std::uint8_t state = 0;  // 0 none, 1 free, 2 blocked
			std::uint8_t why = 0;
		};
		int  Col(int a_x, int a_y) const { return a_y * w_ + a_x; }
		bool In(int a_x, int a_y) const { return a_x >= 0 && a_y >= 0 && a_x < w_ && a_y < h_; }
		// the floor in a column within a_tol of a height (any state, or free only); -1 if none
		int  Near(int a_x, int a_y, float a_z, float a_tol, bool a_freeOnly) const;
		const Floor& At(int a_node) const { return f_[static_cast<std::size_t>(a_node)]; }
		bool NearestNode(Vec2 a_p, int a_maxCells, int& a_node) const;
		Vec2 NodePoint(int a_node) const;

		float              ox_ = 0, oy_ = 0, cell_ = 32;
		int                w_ = 0, h_ = 0;
		std::vector<Floor> f_;  // (column * kLevels + level)
	};
}
