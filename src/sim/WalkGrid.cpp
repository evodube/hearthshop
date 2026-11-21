// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "WalkGrid.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace sim
{
	void WalkGrid::Reset(float a_originX, float a_originY, int a_w, int a_h, float a_cell)
	{
		ox_ = a_originX;
		oy_ = a_originY;
		w_ = (std::max)(a_w, 0);
		h_ = (std::max)(a_h, 0);
		cell_ = a_cell > 1.0f ? a_cell : 1.0f;
		blocked_.assign(static_cast<std::size_t>(w_) * h_, 0);
	}

	void WalkGrid::SetBlocked(int a_x, int a_y, bool a_blocked)
	{
		if (a_x >= 0 && a_y >= 0 && a_x < w_ && a_y < h_) {
			blocked_[static_cast<std::size_t>(a_y) * w_ + a_x] = a_blocked ? 1 : 0;
		}
	}

	bool WalkGrid::Blocked(int a_x, int a_y) const
	{
		if (a_x < 0 || a_y < 0 || a_x >= w_ || a_y >= h_) {
			return true;
		}
		return blocked_[static_cast<std::size_t>(a_y) * w_ + a_x] != 0;
	}

	void WalkGrid::Inflate(int a_cells)
	{
		if (a_cells <= 0) {
			return;
		}
		const auto src = blocked_;
		for (int y = 0; y < h_; ++y) {
			for (int x = 0; x < w_; ++x) {
				if (!src[static_cast<std::size_t>(y) * w_ + x]) {
					continue;
				}
				for (int dy = -a_cells; dy <= a_cells; ++dy) {
					for (int dx = -a_cells; dx <= a_cells; ++dx) {
						if (dx * dx + dy * dy <= a_cells * a_cells + a_cells) {
							SetBlocked(x + dx, y + dy, true);
						}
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
					SetBlocked(x, y, true);
				}
			}
		}
	}

	bool WalkGrid::ToCell(Vec2 a_p, int& a_x, int& a_y) const
	{
		a_x = static_cast<int>(std::floor((a_p.x - ox_) / cell_));
		a_y = static_cast<int>(std::floor((a_p.y - oy_) / cell_));
		return a_x >= 0 && a_y >= 0 && a_x < w_ && a_y < h_;
	}

	Vec2 WalkGrid::ToWorld(int a_x, int a_y) const { return { ox_ + (a_x + 0.5f) * cell_, oy_ + (a_y + 0.5f) * cell_ }; }

	Vec2 WalkGrid::NearestFree(Vec2 a_p, bool& a_ok, int a_maxCells) const
	{
		a_ok = false;
		int cx, cy;
		ToCell(a_p, cx, cy);
		if (!Blocked(cx, cy)) {
			a_ok = true;
			return ToWorld(cx, cy);
		}
		// rings outward; the closest by real distance within the ring
		for (int r = 1; r <= a_maxCells; ++r) {
			float best = 1e30f;
			Vec2  out{};
			for (int dy = -r; dy <= r; ++dy) {
				for (int dx = -r; dx <= r; ++dx) {
					if ((std::max)(std::abs(dx), std::abs(dy)) != r || Blocked(cx + dx, cy + dy)) {
						continue;
					}
					const Vec2  p = ToWorld(cx + dx, cy + dy);
					const float d = (p.x - a_p.x) * (p.x - a_p.x) + (p.y - a_p.y) * (p.y - a_p.y);
					if (d < best) {
						best = d;
						out = p;
					}
				}
			}
			if (best < 1e29f) {
				a_ok = true;
				return out;
			}
		}
		return a_p;
	}

	bool WalkGrid::LineFree(Vec2 a_a, Vec2 a_b) const
	{
		const float dx = a_b.x - a_a.x, dy = a_b.y - a_a.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		const int   steps = (std::max)(1, static_cast<int>(std::ceil(len / (cell_ * 0.25f))));
		for (int i = 0; i <= steps; ++i) {
			const float t = static_cast<float>(i) / steps;
			int         x, y;
			ToCell({ a_a.x + dx * t, a_a.y + dy * t }, x, y);
			if (Blocked(x, y)) {
				return false;
			}
		}
		return true;
	}

	std::vector<Vec2> WalkGrid::FindPath(Vec2 a_from, Vec2 a_to) const
	{
		std::vector<Vec2> out;
		bool              okA = false, okB = false;
		const Vec2        a = NearestFree(a_from, okA), b = NearestFree(a_to, okB);
		if (!okA || !okB || w_ == 0) {
			return out;
		}
		int ax, ay, bx, by;
		ToCell(a, ax, ay);
		ToCell(b, bx, by);
		const int                 n = w_ * h_;
		std::vector<float>        g(n, 1e30f);
		std::vector<int>          from(n, -1);
		std::vector<std::uint8_t> closed(n, 0);
		using Node = std::pair<float, int>;
		std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
		auto h = [&](int x, int y) {
			const int dx = std::abs(x - bx), dy = std::abs(y - by);
			return static_cast<float>((std::max)(dx, dy)) + 0.41421356f * static_cast<float>((std::min)(dx, dy));
		};
		const int start = ay * w_ + ax, goal = by * w_ + bx;
		g[start] = 0.0f;
		open.push({ h(ax, ay), start });
		static const int   kDx[8] = { 1, -1, 0, 0, 1, 1, -1, -1 };
		static const int   kDy[8] = { 0, 0, 1, -1, 1, -1, 1, -1 };
		static const float kCost[8] = { 1, 1, 1, 1, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f };
		bool               found = false;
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
			const int cx = cur % w_, cy = cur / w_;
			for (int k = 0; k < 8; ++k) {
				const int nx = cx + kDx[k], ny = cy + kDy[k];
				if (Blocked(nx, ny)) {
					continue;
				}
				if (k >= 4 && (Blocked(cx + kDx[k], cy) || Blocked(cx, cy + kDy[k]))) {
					continue;  // no squeezing past a corner
				}
				const int   ni = ny * w_ + nx;
				const float ng = g[cur] + kCost[k];
				if (ng < g[ni]) {
					g[ni] = ng;
					from[ni] = cur;
					open.push({ ng + h(nx, ny), ni });
				}
			}
		}
		if (!found) {
			return out;
		}
		std::vector<Vec2> raw;
		for (int c = goal; c != -1; c = from[c]) {
			raw.push_back(ToWorld(c % w_, c / w_));
		}
		std::reverse(raw.begin(), raw.end());
		// pull it tight: from each kept point, skip ahead to the furthest one in a clear straight line
		out.push_back(raw.front());
		std::size_t i = 0;
		while (i + 1 < raw.size()) {
			std::size_t j = raw.size() - 1;
			while (j > i + 1 && !LineFree(raw[i], raw[j])) {
				--j;
			}
			out.push_back(raw[j]);
			i = j;
		}
		return out;
	}

	Vec2 WalkGrid::BrowseSpot(Vec2 a_c, float a_hx, float a_hy, float a_yaw, float a_gap, Vec2 a_from, bool& a_ok) const
	{
		a_ok = false;
		const float s = std::sin(a_yaw), c = std::cos(a_yaw);
		// local directions: front (+Y), then the sides, then the back
		const float lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
		const float ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
		int         fx, fy;
		ToCell(a_from, fx, fy);
		for (int k = 0; k < 4; ++k) {
			const float off = (lx[k] != 0.0f ? a_hx : a_hy) + a_gap;
			const float px = lx[k] * off, py = ly[k] * off;
			// local -> world (the inverse of BlockBox's turn)
			const Vec2 p{ a_c.x + px * c + py * s, a_c.y - px * s + py * c };
			int        x, y;
			if (!ToCell(p, x, y) || Blocked(x, y)) {
				continue;
			}
			if (!FindPath(a_from, p).empty()) {
				a_ok = true;
				return ToWorld(x, y);
			}
		}
		return a_c;
	}

	int WalkGrid::Reachable(Vec2 a_from) const
	{
		bool       ok = false;
		const Vec2 a = NearestFree(a_from, ok);
		if (!ok) {
			return 0;
		}
		int sx, sy;
		ToCell(a, sx, sy);
		std::vector<std::uint8_t> seen(static_cast<std::size_t>(w_) * h_, 0);
		std::vector<int>          stack{ sy * w_ + sx };
		seen[stack.back()] = 1;
		int count = 0;
		while (!stack.empty()) {
			const int cur = stack.back();
			stack.pop_back();
			++count;
			const int cx = cur % w_, cy = cur / w_;
			const int nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for (const auto& d : nb) {
				const int nx = cx + d[0], ny = cy + d[1];
				if (Blocked(nx, ny) || seen[static_cast<std::size_t>(ny) * w_ + nx]) {
					continue;
				}
				seen[static_cast<std::size_t>(ny) * w_ + nx] = 1;
				stack.push_back(ny * w_ + nx);
			}
		}
		return count;
	}
}
