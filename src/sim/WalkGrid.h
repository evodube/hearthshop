// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Customers' own pathfinding inside a shop. Skyrim's navmesh is baked into the cell and doesn't know about furniture
// the player moves around, so the plugin samples the floor (one ray straight down per cell: floor, or something in the
// way) into this grid whenever the layout changes, and customers walk the path found here, waypoint by waypoint.

#include <cstdint>
#include <vector>

namespace sim
{
	struct Vec2
	{
		float x = 0.0f, y = 0.0f;
	};

	class WalkGrid
	{
	public:
		// a_originX/Y: the world position of cell (0,0)'s corner; a_cell: its size in game units
		void Reset(float a_originX, float a_originY, int a_w, int a_h, float a_cell);

		void SetBlocked(int a_x, int a_y, bool a_blocked);
		bool Blocked(int a_x, int a_y) const;  // outside the grid counts as blocked
		// Grow every blocked cell by a_cells (so a body, not a point, fits through what's left)
		void Inflate(int a_cells);
		// Block an oriented box (a piece of furniture's footprint): centre, half sizes, yaw (radians, game convention:
		// 0 faces +Y, clockwise)
		void BlockBox(Vec2 a_c, float a_hx, float a_hy, float a_yaw);

		int   Width() const { return w_; }
		int   Height() const { return h_; }
		float Cell() const { return cell_; }

		bool  ToCell(Vec2 a_p, int& a_x, int& a_y) const;
		Vec2  ToWorld(int a_x, int a_y) const;  // the cell's centre

		// The nearest free cell's centre to a point (a_ok false if the grid has none within a_maxCells)
		Vec2 NearestFree(Vec2 a_p, bool& a_ok, int a_maxCells = 24) const;

		// A* from one point to another, 8-way, no cutting corners; then pulled tight (straight runs where nothing is in the
		// way). Empty if there's no way through. The first point is the start (snapped to a free cell), the last the goal.
		std::vector<Vec2> FindPath(Vec2 a_from, Vec2 a_to) const;

		// Nothing blocked on the straight line between two points
		bool LineFree(Vec2 a_a, Vec2 a_b) const;

		// Where a customer stands to look at a piece of furniture: in front of it (the side its yaw faces, then the
		// others), a_gap units off its footprint's edge, on a free cell reachable from a_from. a_ok false if none.
		Vec2 BrowseSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok) const;

		// How many free cells can be reached from a point (for the layout check)
		int Reachable(Vec2 a_from) const;

	private:
		float                     ox_ = 0, oy_ = 0, cell_ = 32;
		int                       w_ = 0, h_ = 0;
		std::vector<std::uint8_t> blocked_;
	};
}
