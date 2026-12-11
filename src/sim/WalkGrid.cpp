// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "WalkGrid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <queue>

namespace sim
{
	void WalkGrid::Reset(float a_originX, float a_originY, int a_w, int a_h, float a_cell, bool a_flat)
	{
		ox_ = a_originX;
		oy_ = a_originY;
		w_ = (std::max)(a_w, 0);
		h_ = (std::max)(a_h, 0);
		cell_ = a_cell > 1.0f ? a_cell : 1.0f;
		f_.assign(static_cast<std::size_t>(w_) * h_ * kLevels, Floor{});
		if (a_flat) {
			for (int c = 0; c < w_ * h_; ++c) {
				f_[static_cast<std::size_t>(c) * kLevels] = { 0.0f, 1 };
			}
		}
	}

	void WalkGrid::AddFloor(int a_x, int a_y, float a_z, bool a_blocked, int a_why)
	{
		if (!In(a_x, a_y)) {
			return;
		}
		const std::size_t base = static_cast<std::size_t>(Col(a_x, a_y)) * kLevels;
		for (int k = 0; k < kLevels; ++k) {
			auto& f = f_[base + k];
			if (f.state == 0) {
				f = { a_z, static_cast<std::uint8_t>(a_blocked ? 2 : 1), static_cast<std::uint8_t>(a_blocked ? a_why : 0) };
				return;
			}
			if (std::fabs(f.z - a_z) < 1.0f) {
				if (a_blocked) {
					f.state = 2;  // (the same floor again)
					f.why = static_cast<std::uint8_t>(a_why);
				}
				return;
			}
		}
	}

	int WalkGrid::Why(int a_x, int a_y, int a_level) const
	{
		if (!In(a_x, a_y) || a_level < 0 || a_level >= kLevels) {
			return 0;
		}
		const auto& f = f_[static_cast<std::size_t>(Col(a_x, a_y)) * kLevels + a_level];
		return f.state == 2 ? (f.why ? f.why : 1) : 0;
	}

	void WalkGrid::SetBlocked(int a_x, int a_y, bool a_blocked, int a_why)
	{
		if (!In(a_x, a_y)) {
			return;
		}
		const std::size_t base = static_cast<std::size_t>(Col(a_x, a_y)) * kLevels;
		bool              any = false;
		for (int k = 0; k < kLevels; ++k) {
			if (f_[base + k].state != 0) {
				f_[base + k].state = a_blocked ? 2 : 1;
				f_[base + k].why = static_cast<std::uint8_t>(a_blocked ? a_why : 0);
				any = true;
			}
		}
		if (!any && !a_blocked) {
			f_[base] = { 0.0f, 1 };
		}
	}

	void WalkGrid::Block(int a_x, int a_y, int a_level, int a_why)
	{
		if (!In(a_x, a_y) || a_level < 0 || a_level >= kLevels) {
			return;
		}
		auto& f = f_[static_cast<std::size_t>(Col(a_x, a_y)) * kLevels + a_level];
		if (f.state != 0) {
			f.state = 2;
			f.why = static_cast<decltype(f.why)>(a_why);
		}
	}

	void WalkGrid::Free(int a_x, int a_y, int a_level)
	{
		if (!In(a_x, a_y) || a_level < 0 || a_level >= kLevels) {
			return;
		}
		auto& f = f_[static_cast<std::size_t>(Col(a_x, a_y)) * kLevels + a_level];
		if (f.state != 0) {
			f.state = 1;
			f.why = 0;
		}
	}

	std::uint32_t WalkGrid::ColumnState(int a_x, int a_y) const
	{
		if (!In(a_x, a_y)) {
			return 0;
		}
		const std::size_t base = static_cast<std::size_t>(Col(a_x, a_y)) * kLevels;
		std::uint32_t     v = 0;
		for (int k = 0; k < kLevels; ++k) {
			v |= static_cast<std::uint32_t>(f_[base + k].state & 0xF) << (4 * k);  // (a state is 0..2: 4 bits each, 8 floors)
		}
		return v;
	}

	void WalkGrid::SetColumnState(int a_x, int a_y, std::uint32_t a_state)
	{
		if (!In(a_x, a_y)) {
			return;
		}
		const std::size_t base = static_cast<std::size_t>(Col(a_x, a_y)) * kLevels;
		for (int k = 0; k < kLevels; ++k) {
			f_[base + k].state = static_cast<decltype(f_[base + k].state)>((a_state >> (4 * k)) & 0xF);
		}
	}

	bool WalkGrid::Blocked(int a_x, int a_y) const
	{
		if (!In(a_x, a_y)) {
			return true;
		}
		const std::size_t base = static_cast<std::size_t>(Col(a_x, a_y)) * kLevels;
		for (int k = 0; k < kLevels; ++k) {
			if (f_[base + k].state == 1) {
				return false;
			}
		}
		return true;
	}

	int WalkGrid::Near(int a_x, int a_y, float a_z, float a_tol, bool a_freeOnly) const
	{
		if (!In(a_x, a_y)) {
			return -1;
		}
		const int base = Col(a_x, a_y) * kLevels;
		int       best = -1;
		float     bd = a_tol;
		for (int k = 0; k < kLevels; ++k) {
			const auto& f = f_[static_cast<std::size_t>(base + k)];
			if (f.state == 0 || (a_freeOnly && f.state != 1)) {
				continue;
			}
			const float d = std::fabs(f.z - a_z);
			if (d <= bd) {
				bd = d;
				best = base + k;
			}
		}
		return best;
	}

	void WalkGrid::Inflate(int a_cells)
	{
		if (a_cells <= 0) {
			return;
		}
		const auto src = f_;
		auto       srcNear = [&](int x, int y, float z, float tol) {
            if (!In(x, y)) {
                return -1;
            }
            const int base = Col(x, y) * kLevels;
            int       best = -1;
            float     bd = tol;
            for (int k = 0; k < kLevels; ++k) {
                const auto& f = src[static_cast<std::size_t>(base + k)];
                if (f.state == 0) {
                    continue;
                }
                const float d = std::fabs(f.z - z);
                if (d <= bd) {
                    bd = d;
                    best = base + k;
                }
            }
            return best;
		};
		for (int y = 0; y < h_; ++y) {
			for (int x = 0; x < w_; ++x) {
				for (int k = 0; k < kLevels; ++k) {
					const std::size_t n = static_cast<std::size_t>(Col(x, y)) * kLevels + k;
					if (src[n].state != 1) {
						continue;
					}
					// beside something in the way on its own floor (or beside no floor at all: a wall, a drop)
					bool isNear = false;
					for (int dy = -a_cells; dy <= a_cells && !isNear; ++dy) {
						for (int dx = -a_cells; dx <= a_cells && !isNear; ++dx) {
							if ((dx == 0 && dy == 0) || dx * dx + dy * dy > a_cells * a_cells + a_cells || !In(x + dx, y + dy)) {
								continue;
							}
							const float tol = kStep * static_cast<float>((std::max)(std::abs(dx), std::abs(dy)));
							const int   o = srcNear(x + dx, y + dy, src[n].z, tol);
							if (o >= 0) {
								isNear = src[static_cast<std::size_t>(o)].state != 1;  // something in the way on this floor
								continue;
							}
							// no floor at its height there: a wall (nothing, or only above) keeps a body off it; a drop
							// (a free floor further down: the side of a stair, a landing's edge) doesn't
							bool drop = false;
							const int base = Col(x + dx, y + dy) * kLevels;
							for (int k2 = 0; k2 < kLevels; ++k2) {
								const auto& f2 = src[static_cast<std::size_t>(base + k2)];
								drop = drop || (f2.state == 1 && f2.z < src[n].z - tol);
							}
							isNear = !drop;
						}
					}
					if (isNear) {
						f_[n].state = 2;
						f_[n].why = 2;
					}
				}
			}
		}
	}

	void WalkGrid::BlockBox(Vec2 a_c, float a_hx, float a_hy, float a_yaw)
	{
		// game yaw: 0 faces +Y, turning clockwise seen from above
		const float s = std::sin(a_yaw), c = std::cos(a_yaw);
		const float r = std::sqrt(a_hx * a_hx + a_hy * a_hy);
		int         x0, y0, x1, y1;
		ToCell({ a_c.x - r, a_c.y - r }, x0, y0);
		ToCell({ a_c.x + r, a_c.y + r }, x1, y1);
		for (int y = (std::max)(0, y0); y <= (std::min)(h_ - 1, y1); ++y) {
			for (int x = (std::max)(0, x0); x <= (std::min)(w_ - 1, x1); ++x) {
				const Vec2  p = ToWorld(x, y);
				const float dx = p.x - a_c.x, dy = p.y - a_c.y;
				// into the box's own axes (its local X is the world X turned by the yaw)
				const float lx = dx * c - dy * s;
				const float ly = dx * s + dy * c;
				if (std::fabs(lx) <= a_hx + cell_ * 0.5f && std::fabs(ly) <= a_hy + cell_ * 0.5f) {
					const std::size_t base = static_cast<std::size_t>(Col(x, y)) * kLevels;
					for (int k = 0; k < kLevels; ++k) {
						auto& f = f_[base + k];
						if (f.state != 0 && std::fabs(f.z - a_c.z) < 120.0f) {
							f.state = 2;
						}
					}
				}
			}
		}
	}

	bool WalkGrid::ToCell(Vec2 a_p, int& a_x, int& a_y) const
	{
		a_x = static_cast<int>(std::floor((a_p.x - ox_) / cell_));
		a_y = static_cast<int>(std::floor((a_p.y - oy_) / cell_));
		return In(a_x, a_y);
	}

	Vec2 WalkGrid::ToWorld(int a_x, int a_y) const
	{
		Vec2 p{ ox_ + (a_x + 0.5f) * cell_, oy_ + (a_y + 0.5f) * cell_, 0.0f };
		if (In(a_x, a_y)) {
			p.z = f_[static_cast<std::size_t>(Col(a_x, a_y)) * kLevels].z;
		}
		return p;
	}

	Vec2 WalkGrid::NodePoint(int a_node) const
	{
		const int col = a_node / kLevels;
		return { ox_ + (col % w_ + 0.5f) * cell_, oy_ + (col / w_ + 0.5f) * cell_, At(a_node).z };
	}

	bool WalkGrid::FloorAt(int a_x, int a_y, int a_level, float& a_z, bool& a_free) const
	{
		if (!In(a_x, a_y) || a_level < 0 || a_level >= kLevels) {
			return false;
		}
		const auto& f = f_[static_cast<std::size_t>(Col(a_x, a_y)) * kLevels + a_level];
		a_z = f.z;
		a_free = f.state == 1;
		return f.state != 0;
	}

	std::vector<std::uint8_t> WalkGrid::ReachMask(Vec2 a_from) const
	{
		std::vector<std::uint8_t> seen(f_.size(), 0);
		int                       start = -1;
		if (!NearestNode(a_from, 24, start)) {
			return seen;
		}
		std::vector<int> stack{ start };
		seen[static_cast<std::size_t>(start)] = 1;
		while (!stack.empty()) {
			const int cur = stack.back();
			stack.pop_back();
			const int   col = cur / kLevels, cx = col % w_, cy = col / w_;
			const float cz = At(cur).z;
			const int   nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for (const auto& d : nb) {
				// (every free floor of the next column within a step, not only the nearest: at a stair's foot the
				// column holds the ground and the first step both, and the nearest (the ground) was all that was ever
				// taken: the stairs, and the whole floor up them, never reached)
				const int nx = cx + d[0], ny = cy + d[1];
				if (!In(nx, ny)) {
					continue;
				}
				const int base = Col(nx, ny) * kLevels;
				for (int k = 0; k < kLevels; ++k) {
					const int   ni = base + k;
					const auto& f = f_[static_cast<std::size_t>(ni)];
					if (f.state != 1 || std::fabs(f.z - cz) > kStep || seen[static_cast<std::size_t>(ni)]) {
						continue;
					}
					seen[static_cast<std::size_t>(ni)] = 1;
					stack.push_back(ni);
				}
			}
		}
		return seen;
	}

	void WalkGrid::BlockAround(Vec2 a_p, int a_cells)
	{
		int cx, cy;
		ToCell(a_p, cx, cy);
		for (int dy = -a_cells; dy <= a_cells; ++dy) {
			for (int dx = -a_cells; dx <= a_cells; ++dx) {
				const int n = Near(cx + dx, cy + dy, a_p.z, kStep * 2.0f, false);
				if (n >= 0) {
					f_[static_cast<std::size_t>(n)].state = 2;
				}
			}
		}
	}

	int WalkGrid::Floors() const
	{
		int n = 0;
		for (const auto& f : f_) {
			n += f.state == 1 ? 1 : 0;
		}
		return n;
	}

	bool WalkGrid::NearestNode(Vec2 a_p, int a_maxCells, int& a_node) const
	{
		a_node = -1;
		int cx, cy;
		ToCell(a_p, cx, cy);
		// rings outward; the closest (height counting more, a floor above the point most) within the ring. First the floor
		// it's on (a piece's own floor, someone's feet: an upstairs shelf's floor upstairs, not the ground floor under it,
		// which the ring nearest it had found first), then one a little under it (a shelf's goods over the floor), then
		// any
		for (const float reach : { 60.0f, 250.0f, 1e9f }) {
			for (int r = 0; r <= a_maxCells; ++r) {
				float best = 1e30f;
				for (int dy = -r; dy <= r; ++dy) {
					for (int dx = -r; dx <= r; ++dx) {
						if ((std::max)(std::abs(dx), std::abs(dy)) != r || !In(cx + dx, cy + dy)) {
							continue;
						}
						const int base = Col(cx + dx, cy + dy) * kLevels;
						for (int k = 0; k < kLevels; ++k) {
							const auto& f = f_[static_cast<std::size_t>(base + k)];
							if (f.state != 1 || f.z - a_p.z > (reach < 1e8f ? 40.0f : reach) || a_p.z - f.z > reach) {
								continue;
							}
							const Vec2  p = NodePoint(base + k);
							const float dz = (p.z - a_p.z) * (p.z > a_p.z ? 6.0f : 2.0f);
							const float d = (p.x - a_p.x) * (p.x - a_p.x) + (p.y - a_p.y) * (p.y - a_p.y) + dz * dz;
							if (d < best) {
								best = d;
								a_node = base + k;
							}
						}
					}
				}
				if (a_node >= 0) {
					return true;
				}
			}
		}
		return false;
	}

	Vec2 WalkGrid::NearestFree(Vec2 a_p, bool& a_ok, int a_maxCells) const
	{
		int n = -1;
		a_ok = NearestNode(a_p, a_maxCells, n);
		return a_ok ? NodePoint(n) : a_p;
	}

	bool WalkGrid::LineFree(Vec2 a_a, Vec2 a_b) const
	{
		const float dx = a_b.x - a_a.x, dy = a_b.y - a_a.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		const int   steps = (std::max)(1, static_cast<int>(std::ceil(len / (cell_ * 0.25f))));
		float       z = a_a.z;
		int         lx = -1, ly = -1;
		for (int i = 0; i <= steps; ++i) {
			const float t = static_cast<float>(i) / steps;
			int         x, y;
			ToCell({ a_a.x + dx * t, a_a.y + dy * t }, x, y);
			if (x == lx && y == ly) {
				continue;
			}
			// along the floor: the one within a step of where the line was (stairs up or down, never a jump)
			const int n = Near(x, y, z, (lx < 0) ? kStep * 2.0f : kStep, true);
			if (n < 0) {
				return false;
			}
			z = At(n).z;
			lx = x;
			ly = y;
		}
		return std::fabs(z - a_b.z) <= kStep * 2.0f;
	}

	bool WalkGrid::LineClear(Vec2 a_a, Vec2 a_b) const
	{
		if (!LineFree(a_a, a_b)) {
			return false;
		}
		const float dx = a_b.x - a_a.x, dy = a_b.y - a_a.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		if (len < 1.0f) {
			return true;
		}
		const float w = 28.0f;  // (half a body's width, and a little: 20 had them brush a table's corner, and stop against it)
		const float ox = -dy / len * w, oy = dx / len * w;
		for (const float k : { 1.0f, -1.0f }) {
			const Vec2 a{ a_a.x + ox * k, a_a.y + oy * k, a_a.z }, b{ a_b.x + ox * k, a_b.y + oy * k, a_b.z };
			if (!LineFree(a, b)) {
				return false;
			}
		}
		return true;
	}

	std::vector<Vec2> WalkGrid::FindPath(Vec2 a_from, Vec2 a_to) const
	{
		std::vector<Vec2> out;
		int               start = -1, goal = -1;
		if (w_ == 0 || !NearestNode(a_from, 24, start) || !NearestNode(a_to, 24, goal)) {
			return out;
		}
		const int                 n = static_cast<int>(f_.size());
		static const int   kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
		static const int   kDy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
		// First, whether there's a way at all: the same steps as below, no costs, stopped at the goal. With none, the
		// search below went over every floor in the room, weighing each step (squeezed? a narrow way?), before giving up:
		// 50 to 140 ms a time, and a spot to stand at tried that way five or fifteen times over (a customer's way to
		// pay round someone stuck in a passage): the game stuttered
		{
			std::vector<std::uint8_t> seen(static_cast<std::size_t>(n), 0);
			std::vector<int>          stack{ start };
			seen[static_cast<std::size_t>(start)] = 1;
			bool reached = start == goal;
			while (!stack.empty() && !reached) {
				const int cur = stack.back();
				stack.pop_back();
				const int   col = cur / kLevels, cx = col % w_, cy = col / w_;
				const float cz = At(cur).z;
				for (int k = 0; k < 8 && !reached; ++k) {
					const int nx = cx + kDx[k], ny = cy + kDy[k];
					if (!In(nx, ny)) {
						continue;
					}
					if (k >= 4 && (Near(cx + kDx[k], cy, cz, kStep * 1.5f, true) < 0 || Near(cx, cy + kDy[k], cz, kStep * 1.5f, true) < 0)) {
						continue;
					}
					for (int lv = 0; lv < kLevels; ++lv) {
						const int ni = Col(nx, ny) * kLevels + lv;
						if (At(ni).state != 1 || std::fabs(At(ni).z - cz) > kStep || seen[static_cast<std::size_t>(ni)]) {
							continue;
						}
						seen[static_cast<std::size_t>(ni)] = 1;
						if (ni == goal) {
							reached = true;
							break;
						}
						stack.push_back(ni);
					}
				}
			}
			if (!reached) {
				return out;
			}
		}
		std::vector<float>        g(n, 1e30f);
		std::vector<float>        tightOf(n, -1.0f);  // (each floor's, worked out once: up to eight looks round it)
		std::vector<int>          from(n, -1);
		std::vector<std::uint8_t> closed(n, 0);
		using Node = std::pair<float, int>;
		std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
		const int bcol = goal / kLevels, bx = bcol % w_, by = bcol / w_;
		auto      h = [&](int a_node) {
            const int col = a_node / kLevels, x = col % w_, y = col / w_;
            const int dx = std::abs(x - bx), dy = std::abs(y - by);
            return static_cast<float>((std::max)(dx, dy)) + 0.41421356f * static_cast<float>((std::min)(dx, dy));
		};
		g[start] = 0.0f;
		open.push({ h(start), start });
		static const float kCost[8] = { 1, 1, 1, 1, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f };
		bool               found = false;
		// open floor to the right and to the left of a square, going (dx, dy) over it: squares free on its floor, up to 4
		auto run = [&](int a_x, int a_y, float a_z, int a_sx, int a_sy) {
			int n = 0;
			for (int st = 1; st <= 4; ++st) {
				if (!In(a_x + a_sx * st, a_y + a_sy * st) || Near(a_x + a_sx * st, a_y + a_sy * st, a_z, kStep * 0.5f, true) < 0) {
					break;
				}
				++n;
			}
			return n;
		};
		// (a stair, or a narrow way, a hall or a gap between pieces, five squares across or less: their own right side
		// of it)
		auto lane = [&](int a_x, int a_y, float a_z, int a_dx, int a_dy, bool a_stair, int& a_right) {
			a_right = run(a_x, a_y, a_z, a_dy, -a_dx);
			const int left = run(a_x, a_y, a_z, -a_dy, a_dx);
			return a_stair || (a_right < 4 && left < 4 && a_right + left <= 4);  // (walled in both sides, not just along a wall)
		};
		while (!open.empty()) {
			const int cur = open.top().second;
			open.pop();
			if (closed[cur]) {
				continue;
			}
			closed[cur] = 1;
			if (cur == goal) {
				found = true;
				break;
			}
			const int   col = cur / kLevels, cx = col % w_, cy = col / w_;
			const float cz = At(cur).z;
			for (int k = 0; k < 8; ++k) {
				const int nx = cx + kDx[k], ny = cy + kDy[k];
				if (!In(nx, ny)) {
					continue;
				}
				if (k >= 4 && (Near(cx + kDx[k], cy, cz, kStep * 1.5f, true) < 0 || Near(cx, cy + kDy[k], cz, kStep * 1.5f, true) < 0)) {
					continue;  // no squeezing past a corner
				}
				// (each free floor of the next column within a step: a stair's foot holds the ground and its first step)
				for (int lv = 0; lv < kLevels; ++lv) {
				const int ni = Col(nx, ny) * kLevels + lv;
				if (At(ni).state != 1 || std::fabs(At(ni).z - cz) > kStep) {
					continue;
				}
				// (a cell beside something in the way costs a little more: of two ways round a table, the open one, not
				// squeezed along its edge or between it and a shelf)
				float& tight = tightOf[static_cast<std::size_t>(ni)];
				if (tight < 0.0f) {
					tight = 0.0f;
					for (int q = 0; q < 8 && tight == 0.0f; ++q) {
						if (Near(nx + kDx[q], ny + kDy[q], At(ni).z, kStep * 1.5f, true) < 0) {
							tight = 1.5f;
						}
					}
				}
				// (on a stair, up or down, or through a narrow way, a hall, a gap between pieces: keep to the right of it,
				// the open floor to their right weighed against them. Two in it at once, coming and going, each kept to
				// the middle and met face to face; to their own right, each has a side of it and they pass)
				float keepRight = 0.0f;
				{
					int right = 0;
					if (lane(nx, ny, At(ni).z, kDx[k], kDy[k], std::fabs(At(ni).z - cz) > 3.0f, right)) {
						keepRight = 0.5f * static_cast<float>(right);
					}
				}
				const float ng = g[cur] + kCost[k] * (1.0f + tight + keepRight) + std::fabs(At(ni).z - cz) / cell_;
				if (ng < g[ni]) {
					g[ni] = ng;
					from[ni] = cur;
					open.push({ ng + h(ni), ni });
				}
				}
			}
		}
		if (!found) {
			return out;
		}
		std::vector<Vec2> raw;
		std::vector<int>  rawNode;
		for (int c = goal; c != -1; c = from[c]) {
			raw.push_back(NodePoint(c));
			rawNode.push_back(c);
		}
		std::reverse(raw.begin(), raw.end());
		std::reverse(rawNode.begin(), rawNode.end());
		// pull it tight: from each kept point, skip ahead to the furthest one in a clear straight line. (0.16.2 kept
		// each leg a body's width clear and at most 2.5 m: walking got worse all round, many short legs that stopped
		// and started, and spots the game wouldn't walk them to. Back as it was)
		// A short cut a body's width clear first (a cut along just the middle line had them brush a table's corner and
		// stop against it); if that gets no further than the next point, the middle line alone, as before
		// (a short cut over a stair keeps to the side of it they took: every point it skips on the stair within half a
		// square of it. Cut straight across, they were back in the middle of it, into whoever was coming the other way)
		// (and so through a narrow way: a short cut keeps to the side of it they took)
		std::vector<std::uint8_t> stair(raw.size(), 0);
		for (std::size_t k = 0; k + 1 < raw.size(); ++k) {
			const int c0 = rawNode[k] / kLevels, c1 = rawNode[k + 1] / kLevels;
			const int dx = c1 % w_ - c0 % w_, dy = c1 / w_ - c0 / w_;
			int       right = 0;
			if (std::fabs(raw[k + 1].z - raw[k].z) > 3.0f || lane(c1 % w_, c1 / w_, raw[k + 1].z, dx, dy, false, right)) {
				stair[k] = stair[k + 1] = 1;
			}
		}
		auto keepsSide = [&](std::size_t a_i, std::size_t a_j) {
			const float dx = raw[a_j].x - raw[a_i].x, dy = raw[a_j].y - raw[a_i].y, l2 = dx * dx + dy * dy;
			for (std::size_t k = a_i + 1; k < a_j; ++k) {
				if (!stair[k] || l2 < 1.0f) {
					continue;
				}
				const float t = std::clamp(((raw[k].x - raw[a_i].x) * dx + (raw[k].y - raw[a_i].y) * dy) / l2, 0.0f, 1.0f);
				if (std::hypot(raw[k].x - (raw[a_i].x + dx * t), raw[k].y - (raw[a_i].y + dy * t)) > cell_ * 0.5f) {
					return false;
				}
			}
			return true;
		};
		out.push_back(raw.front());
		std::size_t i = 0;
		while (i + 1 < raw.size()) {
			std::size_t j = raw.size() - 1;
			while (j > i + 1 && (!LineClear(raw[i], raw[j]) || !keepsSide(i, j))) {
				--j;
			}
			if (j == i + 1) {
				j = raw.size() - 1;
				while (j > i + 1 && (!LineFree(raw[i], raw[j]) || !keepsSide(i, j))) {
					--j;
				}
			}
			out.push_back(raw[j]);
			i = j;
		}
		return out;
	}

	Vec2 WalkGrid::BrowseSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok, int a_back) const
	{
		a_ok = false;
		const float s = std::sin(a_yaw), c = std::cos(a_yaw);
		// local directions: front (+Y), the sides, the back (-Y). Which of them is a piece's front isn't the same for
		// every model (a display case's and a shelf's differ), so each side is weighed: not its back (the side its
		// model starts at, where that's known), a long side over an end, and the open floor out in front of it (a
		// side against a wall or a counter has a gap a body fits in at best; the side you browse from opens onto the
		// room). Then the best one that can be walked to.
		const float lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
		const float ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
		struct Cand
		{
			int   k;
			int   node;
			float score;
		};
		std::vector<Cand> cands;
		for (int k = 0; k < 4; ++k) {
			const float off = (lx[k] != 0.0f ? a_hx : a_hy) + a_gap;
			const float px = lx[k] * off, py = ly[k] * off;
			// local -> world (the inverse of BlockBox's turn), on the piece's own floor
			const Vec2 p{ a_c.x + px * c + py * s, a_c.y - px * s + py * c, a_c.z };
			int        x, y;
			if (!ToCell(p, x, y)) {
				continue;
			}
			const int nd = Near(x, y, a_c.z, kStep * 2.0f, true);
			if (nd < 0) {
				continue;
			}
			// open floor straight out from that side (up to about 2.5 m)
			const float dx = lx[k] * c + ly[k] * s, dy = -lx[k] * s + ly[k] * c;
			float       open = 0.0f;
			for (int st = 1; st <= 6; ++st) {
				const Vec2 q{ p.x + dx * cell_ * st, p.y + dy * cell_ * st, a_c.z };
				int        qx, qy;
				if (!ToCell(q, qx, qy) || Near(qx, qy, a_c.z, kStep * 2.0f, true) < 0) {
					break;
				}
				open += cell_;
			}
			const bool longSide = (lx[k] == 0.0f) ? a_hx >= a_hy : a_hy > a_hx;
			// (a long side always over an end: from an end you can't see what's on it. An end only if neither long side
			// can be reached)
			float      score = open + (longSide ? 500.0f : 0.0f) + (k == 0 ? 1.0f : 0.0f);
			if (k == a_back) {
				score -= 1000.0f;
			}
			cands.push_back({ k, nd, score });
		}
		std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
		for (const auto& cd : cands) {
			const Vec2 at = NodePoint(cd.node);
			if (!FindPath(a_from, at).empty()) {
				a_ok = true;
				return at;
			}
		}
		return a_c;
	}

	Vec2 WalkGrid::SideSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok, int a_side, bool a_centre) const
	{
		a_ok = false;
		if (a_side < 0 || a_side > 3) {
			return a_c;
		}
		const float s = std::sin(a_yaw), c = std::cos(a_yaw);
		const float lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
		const float ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
		const bool  alongX = lx[a_side] == 0.0f;              // (the face runs along local X: a +Y or -Y side)
		const float face = alongX ? a_hy : a_hx;               // (its half depth: the face is this far out)
		const float half = alongX ? a_hx : a_hy;               // (its half length along the face)
		// out from the face, in the world; and along it
		const float ox = lx[a_side] * c + ly[a_side] * s, oy = -lx[a_side] * s + ly[a_side] * c;
		const float ax = alongX ? c : s, ay = alongX ? -s : c;
		static constexpr float kAlong[] = { 0.0f, 0.35f, -0.35f, 0.7f, -0.7f };
		const int              nAlong = a_centre ? 1 : 5;  // (centre only: the middle of the face, nothing slid along it)
		// (centre only: the nearest free floor may still be a cell or so off the middle, no more)
		const float alongMax = a_centre ? (std::min)(half + 4.0f, cell_ * 1.5f) : half + 4.0f;
		for (int ti = 0; ti < nAlong; ++ti) {
			const float t = kAlong[ti];
			for (const float gap : { a_gap, a_gap + cell_, a_gap + cell_ * 2.0f }) {
				const Vec2 p{ a_c.x + ox * (face + gap) + ax * half * t, a_c.y + oy * (face + gap) + ay * half * t, a_c.z };
				int        x, y;
				if (!ToCell(p, x, y)) {
					continue;
				}
				const int nd = Near(x, y, a_c.z, kStep * 2.0f, true);
				if (nd < 0) {
					continue;
				}
				const Vec2  at = NodePoint(nd);
				const float out = (at.x - a_c.x) * ox + (at.y - a_c.y) * oy;     // (how far out from the middle, that way)
				const float along = (at.x - a_c.x) * ax + (at.y - a_c.y) * ay;   // (and along the face)
				if (out < face + 4.0f || std::fabs(along) > alongMax) {
					continue;  // (the nearest free floor is round the end, or behind it; or, centre only, off the middle)
				}
				if (!FindPath(a_from, at).empty()) {
					a_ok = true;
					return at;
				}
			}
		}
		return a_c;
	}

	float WalkGrid::SideOpen(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, int a_side) const
	{
		if (a_side < 0 || a_side > 3) {
			return -1.0f;
		}
		const float s = std::sin(a_yaw), c = std::cos(a_yaw);
		const float lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
		const float ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
		const float face = lx[a_side] == 0.0f ? a_hy : a_hx;
		const float ox = lx[a_side] * c + ly[a_side] * s, oy = -lx[a_side] * s + ly[a_side] * c;
		const Vec2  p{ a_c.x + ox * (face + a_gap), a_c.y + oy * (face + a_gap), a_c.z };
		int         x, y;
		if (!ToCell(p, x, y)) {
			return -1.0f;
		}
		const int nd = Near(x, y, a_c.z, kStep * 2.0f, true);
		if (nd < 0) {
			return -1.0f;
		}
		const Vec2 at = NodePoint(nd);
		if ((at.x - a_c.x) * ox + (at.y - a_c.y) * oy < face + 4.0f) {
			return -1.0f;  // (the nearest free floor isn't out past this side)
		}
		float open = 0.0f;
		for (int st = 1; st <= 6; ++st) {
			const Vec2 q{ p.x + ox * cell_ * st, p.y + oy * cell_ * st, a_c.z };
			int        qx, qy;
			if (!ToCell(q, qx, qy) || Near(qx, qy, a_c.z, kStep * 2.0f, true) < 0) {
				break;
			}
			open += cell_;
		}
		return open;
	}

	int WalkGrid::Reachable(Vec2 a_from) const
	{
		int start = -1;
		if (!NearestNode(a_from, 24, start)) {
			return 0;
		}
		std::vector<std::uint8_t> seen(f_.size(), 0);
		std::vector<int>          stack{ start };
		seen[static_cast<std::size_t>(start)] = 1;
		int count = 0;
		while (!stack.empty()) {
			const int cur = stack.back();
			stack.pop_back();
			++count;
			const int   col = cur / kLevels, cx = col % w_, cy = col / w_;
			const float cz = At(cur).z;
			const int   nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for (const auto& d : nb) {
				const int ni = Near(cx + d[0], cy + d[1], cz, kStep, true);
				if (ni < 0 || seen[static_cast<std::size_t>(ni)]) {
					continue;
				}
				seen[static_cast<std::size_t>(ni)] = 1;
				stack.push_back(ni);
			}
		}
		return count;
	}

	const char* WalkGrid::WhyWord(int a_why)
	{
		switch (a_why) {
		case 0:
			return "free";
		case 2:
			return "too near a wall or a piece (a body's width off)";
		case 3:
			return "no room to stand (something low over it)";
		case 4:
			return "off the room's navmesh";
		case 5:
			return "the game can't walk anyone there from the door (its navmesh)";
		case 6:
			return "not the customers' (the stairs and the floor above)";
		default:
			return "something standing there";
		}
	}

	std::string WalkGrid::Explain(Vec2 a_p, Vec2 a_from) const
	{
		char buf[160];
		int  x, y;
		if (!ToCell(a_p, x, y)) {
			std::snprintf(buf, sizeof(buf), "(%.0f,%.0f) off the grid", a_p.x, a_p.y);
			return buf;
		}
		const auto  mask = ReachMask(a_from);
		std::string out;
		std::snprintf(buf, sizeof(buf), "(%.0f,%.0f) cell %d,%d:", a_p.x, a_p.y, x, y);
		out = buf;
		const std::size_t base = static_cast<std::size_t>(Col(x, y)) * kLevels;
		bool              any = false;
		for (int k = 0; k < kLevels; ++k) {
			const auto& f = f_[base + k];
			if (f.state == 0) {
				continue;
			}
			any = true;
			const bool reached = mask[base + k] != 0;
			std::snprintf(buf, sizeof(buf), " floor at %.0f %s%s;", f.z, f.state == 1 ? "free" : WhyWord(f.why ? f.why : 1),
				f.state == 1 ? (reached ? ", reached from the door" : ", NOT reached from the door") : "");
			out += buf;
		}
		if (!any) {
			out += " no floor (a wall, or nothing the rays found)";
		}
		return out;
	}

	std::string WalkGrid::ExplainBrowse(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from) const
	{
		static const char* kSide[4] = { "front (+Y)", "right (+X)", "left (-X)", "back (-Y)" };
		const float        s = std::sin(a_yaw), c = std::cos(a_yaw);
		const float        lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
		const float        ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
		std::string        out;
		char               buf[200];
		for (int k = 0; k < 4; ++k) {
			const float off = (lx[k] != 0.0f ? a_hx : a_hy) + a_gap;
			const float px = lx[k] * off, py = ly[k] * off;
			const Vec2  p{ a_c.x + px * c + py * s, a_c.y - px * s + py * c, a_c.z };
			int         x, y;
			std::snprintf(buf, sizeof(buf), "\n      %s: ", kSide[k]);
			out += buf;
			if (!ToCell(p, x, y)) {
				out += "off the grid";
				continue;
			}
			const int nd = Near(x, y, a_c.z, kStep * 2.0f, true);
			if (nd < 0) {
				out += "can't stand there: " + Explain(p, a_from);
				continue;
			}
			const Vec2 at = NodePoint(nd);
			if (FindPath(a_from, at).empty()) {
				out += "free, but no way there from the door: " + Explain(p, a_from);
			} else {
				std::snprintf(buf, sizeof(buf), "fine (%.0f,%.0f)", at.x, at.y);
				out += buf;
			}
		}
		return out;
	}
}
