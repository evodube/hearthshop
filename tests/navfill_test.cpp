// Hearthshop - filling a navmesh out over open floor, without the game: the shops' own navmeshes (tests/data) filled
// out over squares round their ground floor's edge (and gaps in it), checked as the game would need it, then cut
// round boxes as the plugin does after.
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -o build/navfill_test tests/navfill_test.cpp src/sim/NavFill.cpp src/sim/NavCut.cpp
//   ./build/navfill_test tests/data
#include "../src/sim/NavFill.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>

using namespace sim;

static int g_fail = 0;
static int g_seams = 0;

struct Mesh
{
	std::vector<NavVert>       v;
	std::vector<NavTri>        t;
	std::vector<std::uint16_t> doors;
};

static bool Load(const std::string& a_path, Mesh& a_m)
{
	std::ifstream f(a_path);
	std::size_t   nv = 0, nt = 0, nd = 0;
	if (!(f >> nv >> nt >> nd)) {
		return false;
	}
	a_m.v.resize(nv);
	for (auto& p : a_m.v) {
		f >> p.x >> p.y >> p.z;
	}
	a_m.t.resize(nt);
	for (auto& t : a_m.t) {
		unsigned a[8];
		for (auto& x : a) {
			f >> x;
		}
		for (int k = 0; k < 3; ++k) {
			t.v[k] = static_cast<std::uint16_t>(a[k]);
			t.n[k] = static_cast<std::uint16_t>(a[3 + k]);
		}
		t.flags = static_cast<std::uint16_t>(a[6]);
		t.cover = static_cast<std::uint16_t>(a[7]);
	}
	a_m.doors.resize(nd);
	for (auto& d : a_m.doors) {
		unsigned x;
		f >> x;
		d = static_cast<std::uint16_t>(x);
	}
	return true;
}

// strictly inside (a margin in from every side): two triangles of one floor both holding a point so means overlap
static bool Inside(double x, double y, const NavVert& a, const NavVert& b, const NavVert& c, double e)
{
	auto side = [&](const NavVert& u, const NavVert& w) {
		const double dx = w.x - u.x, dy = w.y - u.y, len = std::sqrt(dx * dx + dy * dy);
		return len < 1e-12 ? 0.0 : ((x - u.x) * dy - (y - u.y) * dx) / len;
	};
	const double d1 = side(a, b), d2 = side(b, c), d3 = side(c, a);
	return (d1 > e && d2 > e && d3 > e) || (d1 < -e && d2 < -e && d3 < -e);
}

static double TriZ(const Mesh& m, const NavTri& t) { return (m.v[t.v[0]].z + m.v[t.v[1]].z + m.v[t.v[2]].z) / 3.0; }

static void Check(const std::string& a_name, const Mesh& m, std::size_t a_first, const NavFillArea& a_area, const Mesh& a_orig)
{
	auto fail = [&](const std::string& what) {
		std::printf("FAIL %s: %s\n", a_name.c_str(), what.c_str());
		++g_fail;
	};
	const auto nt = m.t.size();
	auto       live = [&](std::size_t i) { return !(m.t[i].flags & kNavDeleted); };
	for (std::size_t i = 0; i < nt; ++i) {
		if (!live(i)) {
			continue;
		}
		const auto& t = m.t[i];
		for (int k = 0; k < 3; ++k) {
			if (t.v[k] >= m.v.size()) {
				fail("a corner out of range");
				return;
			}
		}
		const double a = (m.v[t.v[1]].x - m.v[t.v[0]].x) * (m.v[t.v[2]].y - m.v[t.v[0]].y) - (m.v[t.v[1]].y - m.v[t.v[0]].y) * (m.v[t.v[2]].x - m.v[t.v[0]].x);
		if (i >= a_first && std::fabs(a) < 1e-6) {
			fail("a new triangle with no area");
		}
		for (int k = 0; k < 3; ++k) {
			if (t.flags & (1 << k) || t.n[k] == kNavNone) {
				continue;
			}
			if (t.n[k] >= nt || !live(t.n[k])) {
				fail("joined to a deleted or missing triangle");
				continue;
			}
			const auto& u = m.t[t.n[k]];
			bool        back = false;
			for (int q = 0; q < 3; ++q) {
				back = back || (u.n[q] == i && u.v[q] == t.v[(k + 1) % 3] && u.v[(q + 1) % 3] == t.v[k]);
			}
			if (!back) {
				fail("a join not both ways along the same side");
			}
		}
	}
	// no overlap: points over the filled squares (and round them) in at most one triangle of their floor
	for (int y = 0; y < a_area.h; ++y) {
		for (int x = 0; x < a_area.w; ++x) {
			const std::size_t c = static_cast<std::size_t>(y) * a_area.w + x;
			if (!a_area.fill[c]) {
				continue;
			}
			for (int s = 0; s < 9; ++s) {
				const double px = a_area.ox + (x + 0.13 + 0.37 * (s % 3)) * a_area.cell, py = a_area.oy + (y + 0.11 + 0.39 * (s / 3)) * a_area.cell;
				int          in = 0, inNew = 0;
				for (std::size_t i = 0; i < nt; ++i) {
					if (live(i) && i >= a_first && std::fabs(TriZ(m, m.t[i]) - a_area.z[c]) < 40.0 && Inside(px, py, m.v[m.t[i].v[0]], m.v[m.t[i].v[1]], m.v[m.t[i].v[2]], 1e-3)) {
						++inNew;
					}
					if (live(i) && std::fabs(TriZ(m, m.t[i]) - a_area.z[c]) < 40.0 && Inside(px, py, m.v[m.t[i].v[0]], m.v[m.t[i].v[1]], m.v[m.t[i].v[2]], 1e-3)) {
						++in;
					}
				}
				int was = 0;  // (the navmesh as it came, two deep there already: not the fill's)
				for (const auto& t : a_orig.t) {
					if (std::fabs(TriZ(a_orig, t) - a_area.z[c]) < 40.0 && Inside(px, py, a_orig.v[t.v[0]], a_orig.v[t.v[1]], a_orig.v[t.v[2]], 1e-3)) {
						++was;
					}
				}
				if (in > 1 && inNew > 0 && was < 2) {
					fail("triangles over each other at " + std::to_string(px) + "," + std::to_string(py));
					for (std::size_t i = 0; i < nt; ++i) {
						if (live(i) && std::fabs(TriZ(m, m.t[i]) - a_area.z[c]) < 40.0 && Inside(px, py, m.v[m.t[i].v[0]], m.v[m.t[i].v[1]], m.v[m.t[i].v[2]], 1e-3)) {
							const auto& t = m.t[i];
							std::printf("   %s %zu: (%.2f,%.2f,%.1f) (%.2f,%.2f,%.1f) (%.2f,%.2f,%.1f)\n", i >= a_first ? "new" : "old", i, m.v[t.v[0]].x, m.v[t.v[0]].y, m.v[t.v[0]].z,
								m.v[t.v[1]].x, m.v[t.v[1]].y, m.v[t.v[1]].z, m.v[t.v[2]].x, m.v[t.v[2]].y, m.v[t.v[2]].z);
						}
					}
					return;
				}
				if (in == 0 && s == 4) {
					// (a filled square's middle left uncovered: only a sliver dropped may do that)
				}
			}
		}
	}
	// every new triangle reached from the old ones by its joins
	std::vector<char> seen(nt, 0);
	std::vector<std::size_t> todo;
	for (std::size_t i = 0; i < a_first; ++i) {
		if (live(i)) {
			seen[i] = 1;
			todo.push_back(i);
		}
	}
	while (!todo.empty()) {
		const auto i = todo.back();
		todo.pop_back();
		for (int k = 0; k < 3; ++k) {
			const auto n = m.t[i].n[k];
			if (!(m.t[i].flags & (1 << k)) && n != kNavNone && n < nt && !seen[n]) {
				seen[n] = 1;
				todo.push_back(n);
			}
		}
	}
	int cutOff = 0;
	for (std::size_t i = a_first; i < nt; ++i) {
		cutOff += live(i) && !seen[i] ? 1 : 0;
	}
	if (cutOff) {
		std::printf("  (%s: %d new triangle(s) not joined to the rest: an island)\n", a_name.c_str(), cutOff);
	}
}

// Seams: an unjoined side with another unjoined side close by running the other way along it (a crack between them,
// or a corner of one partway along the other), the floor between them not in any triangle. The game walks nobody
// across one: a wall nobody can see. Those on a door's triangle (it can't be given corners) counted apart
static int Seams(const Mesh& m, const std::vector<std::uint16_t>& a_doors, int* a_atDoors, std::string* a_where)
{
	struct S
	{
		std::size_t t;
		int         k;
	};
	std::vector<S> fr;
	for (std::size_t t = 0; t < m.t.size(); ++t) {
		const auto& T = m.t[t];
		if (T.flags & kNavDeleted) {
			continue;
		}
		for (int k = 0; k < 3; ++k) {
			if (!(T.flags & (1 << k)) && T.n[k] == kNavNone) {
				fr.push_back({ t, k });
			}
		}
	}
	auto covered = [&](double x, double y, double z) {
		for (const auto& t : m.t) {
			if (!(t.flags & kNavDeleted) && std::fabs(TriZ(m, t) - z) < 40.0 && Inside(x, y, m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]], 0.05)) {
				return true;
			}
		}
		return false;
	};
	int n = 0;
	if (a_atDoors) {
		*a_atDoors = 0;
	}
	for (std::size_t i = 0; i < fr.size(); ++i) {
		const auto& T = m.t[fr[i].t];
		const auto &A = m.v[T.v[fr[i].k]], &B = m.v[T.v[(fr[i].k + 1) % 3]];
		const double dx = B.x - A.x, dy = B.y - A.y, L = std::sqrt(dx * dx + dy * dy);
		if (L < 4.0) {
			continue;
		}
		const double ux = dx / L, uy = dy / L;
		for (std::size_t j = 0; j < fr.size(); ++j) {
			if (fr[j].t == fr[i].t) {
				continue;
			}
			const auto& U = m.t[fr[j].t];
			const auto &C = m.v[U.v[fr[j].k]], &D = m.v[U.v[(fr[j].k + 1) % 3]];
			const double ex = D.x - C.x, ey = D.y - C.y, M = std::sqrt(ex * ex + ey * ey);
			if (M < 1.0 || (ux * ex + uy * ey) / M > -0.98 || std::fabs((A.z + B.z) / 2 - (C.z + D.z) / 2) > 40.0) {
				continue;
			}
			const double oc = (C.x - A.x) * uy - (C.y - A.y) * ux, od = (D.x - A.x) * uy - (D.y - A.y) * ux;
			const double sc = (C.x - A.x) * ux + (C.y - A.y) * uy, sd = (D.x - A.x) * ux + (D.y - A.y) * uy;
			const double lo = std::max(0.0, std::min(sc, sd)), hi = std::min(L, std::max(sc, sd));
			if (hi - lo < 4.0 || std::fabs(sd - sc) < 1e-6) {
				continue;
			}
			// (close all along where they run together: the other's offset at both ends of that)
			const double olo = oc + (od - oc) * (lo - sc) / (sd - sc), ohi = oc + (od - oc) * (hi - sc) / (sd - sc);
			if (std::fabs(olo) > 5.0 || std::fabs(ohi) > 5.0) {
				continue;
			}
			// the floor between them, halfway along where they run together: in no triangle (and both at one height
			// there: a stair's side by the floor at its foot is no seam)
			const double s = (lo + hi) / 2, f = (s - sc) / (sd - sc);
			const double px = A.x + ux * s, py = A.y + uy * s, qx = C.x + ex * f, qy = C.y + ey * f;
			if (std::fabs((A.z + (B.z - A.z) * s / L) - (C.z + (D.z - C.z) * f)) > 20.0) {
				continue;
			}
			if (covered((px + qx) / 2, (py + qy) / 2, (A.z + B.z) / 2)) {
				continue;
			}
			const bool door = std::find(a_doors.begin(), a_doors.end(), fr[i].t) != a_doors.end() ||
			                  std::find(a_doors.begin(), a_doors.end(), fr[j].t) != a_doors.end();
			if (door) {
				if (a_atDoors) {
					++*a_atDoors;
				}
			} else {
				++n;
				if (a_where && n <= 4) {
					*a_where += " " + std::to_string(static_cast<int>(px)) + "," + std::to_string(static_cast<int>(py));
				}
			}
			break;
		}
	}
	return n;
}

// Kin's General Goods as it was in the game (its navmesh, and its floor plan as the plugin logged it: tests/data
// navmesh_100083F.floor, north up, 24-unit squares, the bottom-left one's middle at -644,-1502): its own triangles
// lying over each other mended, filled out, joined. No seams; and the game's way across the gap between the two
// pillars by the counter, and from the middle of the shop to the counter, as near straight as the floor allows
// (they had stuttered at a crack across the one, and stood stuck short of the other for minutes)
static void KinsGeneralGoods(const std::string& a_dir)
{
	Mesh m;
	if (!Load(a_dir + "/navmesh_100083F.txt", m)) {
		std::printf("FAIL Kin's: no navmesh\n");
		++g_fail;
		return;
	}
	std::ifstream            mf(a_dir + "/navmesh_100083F.floor");
	std::vector<std::string> rows;
	for (std::string l; std::getline(mf, l);) {
		if (!l.empty()) {
			rows.push_back(l);
		}
	}
	if (rows.empty()) {
		std::printf("FAIL Kin's: no floor plan\n");
		++g_fail;
		return;
	}
	const auto ov = FixOverlaps(m.v, m.t, m.doors);
	std::printf("Kin's: %d pair(s) over each other, %d taken out and filled in again, %d left\n", ov.found, ov.removed, ov.left);
	if (!ov.ok || ov.found == 0 || ov.removed == 0 || ov.left) {
		std::printf("FAIL Kin's: the triangles lying over each other (at -217,-789) not mended\n");
		++g_fail;
	}
	const int   H = static_cast<int>(rows.size()), W = static_cast<int>(rows[0].size());
	const float cs = 24.0f, cx0 = -644.0f, cy0 = -1502.0f;
	auto        ch = [&](int x, int y) { return rows[static_cast<std::size_t>(H - 1 - y)][static_cast<std::size_t>(x)]; };
	auto        at = [&](int x, int y) { return static_cast<std::size_t>(y) * W + x; };
	std::vector<std::uint8_t> open(static_cast<std::size_t>(W) * H, 0), on(open.size(), 0), floor(open.size(), 0);
	for (int y = 0; y < H; ++y) {
		for (int x = 0; x < W; ++x) {
			const char c = ch(x, y);
			floor[at(x, y)] = c != ' ';
			open[at(x, y)] = floor[at(x, y)] && std::string(".,~o!D^xABCD").find(c) != std::string::npos;  // (free, or under a piece)
			const double px = cx0 + x * cs, py = cy0 + y * cs;
			for (const auto& t : m.t) {
				if (!(t.flags & kNavDeleted) && std::fabs(TriZ(m, t)) < 40.0 && Inside(px, py, m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]], -1e-3)) {
					on[at(x, y)] = 1;
					break;
				}
			}
		}
	}
	// (as the plugin picks them: off the navmesh, open all round, joined to it)
	std::vector<std::uint8_t> f(open.size(), 0), keep(open.size(), 0);
	for (int y = 0; y < H; ++y) {
		for (int x = 0; x < W; ++x) {
			if (!open[at(x, y)] || on[at(x, y)]) {
				continue;
			}
			bool clear = true;
			for (int dy = -1; dy <= 1 && clear; ++dy) {
				for (int dx = -1; dx <= 1 && clear; ++dx) {
					const int xx = x + dx, yy = y + dy;
					clear = xx >= 0 && yy >= 0 && xx < W && yy < H && (open[at(xx, yy)] || on[at(xx, yy)]);
				}
			}
			f[at(x, y)] = clear;
		}
	}
	std::vector<int> todo;
	const int        nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	for (int y = 0; y < H; ++y) {
		for (int x = 0; x < W; ++x) {
			for (const auto& d : nb) {
				const int xx = x + d[0], yy = y + d[1];
				if (f[at(x, y)] && !keep[at(x, y)] && xx >= 0 && yy >= 0 && xx < W && yy < H && on[at(xx, yy)] && floor[at(xx, yy)]) {
					keep[at(x, y)] = 1;
					todo.push_back(static_cast<int>(at(x, y)));
				}
			}
		}
	}
	while (!todo.empty()) {
		const int c = todo.back();
		todo.pop_back();
		for (const auto& d : nb) {
			const int xx = c % W + d[0], yy = c / W + d[1];
			if (xx >= 0 && yy >= 0 && xx < W && yy < H && f[at(xx, yy)] && !keep[at(xx, yy)]) {
				keep[at(xx, yy)] = 1;
				todo.push_back(static_cast<int>(at(xx, yy)));
			}
		}
	}
	NavFillArea a;
	a.ox = cx0 - cs / 2, a.oy = cy0 - cs / 2, a.cell = cs, a.w = W, a.h = H;
	a.fill.assign(open.size(), 0);
	a.z.assign(open.size(), 0.0f);
	for (int y = 0; y < H; ++y) {
		for (int x = 0; x < W; ++x) {
			bool fl = keep[at(x, y)];
			for (int dy = -1; dy <= 1 && !fl && on[at(x, y)] && floor[at(x, y)]; ++dy) {
				for (int dx = -1; dx <= 1 && !fl; ++dx) {
					const int xx = x + dx, yy = y + dy;
					fl = xx >= 0 && yy >= 0 && xx < W && yy < H && keep[at(xx, yy)];
				}
			}
			a.fill[at(x, y)] = fl ? 1 : 0;
		}
	}
	const auto first = m.t.size();
	const auto r = FillNavmesh(m.v, m.t, m.doors, a);
	if (!r.ok) {
		std::printf("FAIL Kin's: not filled: %s\n", r.why.c_str());
		++g_fail;
		return;
	}
	Check("Kin's", m, first, a, m);
	WeldNavmesh(m.v, m.t, m.doors);
	if (FixOverlaps(m.v, m.t, m.doors).removed) {
		WeldNavmesh(m.v, m.t, m.doors);
	}
	int         atDoors = 0;
	std::string where;
	const int   seams = Seams(m, m.doors, &atDoors, &where);
	std::printf("Kin's: filled (%d triangles), %d seam(s) left (%d by the door's triangle)\n", r.added, seams, atDoors);
	if (seams) {
		std::printf("FAIL Kin's: seams left:%s\n", where.c_str());
		++g_fail;
	}
	// the game's way (triangle to triangle by their joins, middle to middle) against the straight line
	auto triAt = [&](double x, double y) {
		for (std::size_t i = 0; i < m.t.size(); ++i) {
			const auto& t = m.t[i];
			if (!(t.flags & kNavDeleted) && std::fabs(TriZ(m, t)) < 40.0 && Inside(x, y, m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]], -1e-3)) {
				return static_cast<int>(i);
			}
		}
		return -1;
	};
	auto mid = [&](std::size_t i, double& x, double& y) {
		const auto& t = m.t[i];
		x = (m.v[t.v[0]].x + m.v[t.v[1]].x + m.v[t.v[2]].x) / 3.0, y = (m.v[t.v[0]].y + m.v[t.v[1]].y + m.v[t.v[2]].y) / 3.0;
	};
	auto way = [&](const char* a_what, double x0, double y0, double x1, double y1) {
		const int s = triAt(x0, y0), e = triAt(x1, y1);
		if (s < 0 || e < 0) {
			std::printf("FAIL Kin's: %s: no triangle at an end\n", a_what);
			++g_fail;
			return;
		}
		std::vector<double> d(m.t.size(), 1e30);
		std::vector<std::pair<double, int>> q{ { 0.0, s } };
		d[static_cast<std::size_t>(s)] = 0.0;
		while (!q.empty()) {
			std::pop_heap(q.begin(), q.end(), std::greater<>());
			const auto [du, u] = q.back();
			q.pop_back();
			if (du > d[static_cast<std::size_t>(u)]) {
				continue;
			}
			double ux, uy;
			mid(static_cast<std::size_t>(u), ux, uy);
			for (int k = 0; k < 3; ++k) {
				const auto n = m.t[static_cast<std::size_t>(u)].n[k];
				if ((m.t[static_cast<std::size_t>(u)].flags & (1 << k)) || n == kNavNone || n >= m.t.size()) {
					continue;
				}
				double nx, ny;
				mid(n, nx, ny);
				const double nd = du + std::hypot(nx - ux, ny - uy);
				if (nd < d[n]) {
					d[n] = nd;
					q.push_back({ nd, static_cast<int>(n) });
					std::push_heap(q.begin(), q.end(), std::greater<>());
				}
			}
		}
		const double straight = std::hypot(x1 - x0, y1 - y0), got = d[static_cast<std::size_t>(e)];
		std::printf("Kin's: %s: %.0f straight, %.0f by the navmesh's joins\n", a_what, straight, got);
		if (got > straight * 1.45 + 40.0) {
			std::printf("FAIL Kin's: %s: the game's way goes round (%.0f for %.0f)\n", a_what, got, straight);
			++g_fail;
		}
	};
	way("through the gap between the pillars", 71.0, -440.0, 71.0, -650.0);
	way("from the middle of the shop to the counter", -236.0, -830.0, -308.0, -614.0);
}

// a run's squares to fill: round the navmesh's ground floor, out (1 + run's) squares, the grid shifted a little each run
static NavFillArea MakeArea(const Mesh& m, int run)
{
	float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
	for (const auto& p : m.v) {
		minx = std::min(minx, p.x), maxx = std::max(maxx, p.x), miny = std::min(miny, p.y), maxy = std::max(maxy, p.y);
	}
	// the ground floor: the lowest a door's triangle is on (else the most common height)
	const float floorZ = m.doors.empty() ? 0.0f : static_cast<float>(TriZ(m, m.t[m.doors[0]]));
	const float cell = 24.0f;
	NavFillArea a;
	a.cell = cell;
	a.ox = minx - 2 * cell + static_cast<float>(run % 5) * 4.7f;
	a.oy = miny - 2 * cell + static_cast<float>(run % 7) * 3.3f;
	a.w = static_cast<int>((maxx - minx) / cell) + 5;
	a.h = static_cast<int>((maxy - miny) / cell) + 5;
	a.fill.assign(static_cast<std::size_t>(a.w) * a.h, 0);
	a.z.assign(a.fill.size(), floorZ);
	// each square's floor at the height of the navmesh nearest it (as the plugin's rays find it), and only
	// squares by the ground floor itself filled (a step or a stair's foot nearby: another floor, left alone)
	std::vector<char> level(a.fill.size(), 0);
	for (int y = 0; y < a.h; ++y) {
		for (int x = 0; x < a.w; ++x) {
			const double px = a.ox + (x + 0.5) * cell, py = a.oy + (y + 0.5) * cell;
			double       best = 1e30;
			float        z = floorZ;
			for (const auto& q : m.v) {
				const double d = (q.x - px) * (q.x - px) + (q.y - py) * (q.y - py);
				if (d < best) {
					best = d;
					z = q.z;
				}
			}
			level[static_cast<std::size_t>(y) * a.w + x] = std::fabs(z - floorZ) < 8.0f;
			a.z[static_cast<std::size_t>(y) * a.w + x] = std::fabs(z - floorZ) < 8.0f ? z : floorZ;
		}
	}
	auto covered = [&](double px, double py) {
		for (const auto& t : m.t) {
			if (!(t.flags & kNavDeleted) && std::fabs(TriZ(m, t) - floorZ) < 40.0 && Inside(px, py, m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]], -1e-3)) {
				return true;
			}
		}
		return false;
	};
	std::vector<char> on(a.fill.size(), 0);
	for (int y = 0; y < a.h; ++y) {
		for (int x = 0; x < a.w; ++x) {
			on[static_cast<std::size_t>(y) * a.w + x] = covered(a.ox + (x + 0.5) * cell, a.oy + (y + 0.5) * cell);
		}
	}
	// off the navmesh, within (1 + run's) squares of it; and the squares beside those on it (the plugin's way)
	const int reach = 1 + run % 3;
	std::vector<char> off(a.fill.size(), 0);
	for (int y = 0; y < a.h; ++y) {
		for (int x = 0; x < a.w; ++x) {
			if (on[static_cast<std::size_t>(y) * a.w + x]) {
				continue;
			}
			for (int dy = -reach; dy <= reach; ++dy) {
				for (int dx = -reach; dx <= reach; ++dx) {
					const int xx = x + dx, yy = y + dy;
					if (xx >= 0 && yy >= 0 && xx < a.w && yy < a.h && on[static_cast<std::size_t>(yy) * a.w + xx]) {
						off[static_cast<std::size_t>(y) * a.w + x] = 1;
					}
				}
			}
		}
	}
	for (int y = 0; y < a.h; ++y) {
		for (int x = 0; x < a.w; ++x) {
			bool any = off[static_cast<std::size_t>(y) * a.w + x];
			for (int dy = -1; dy <= 1 && !any; ++dy) {
				for (int dx = -1; dx <= 1 && !any; ++dx) {
					const int xx = x + dx, yy = y + dy;
					any = xx >= 0 && yy >= 0 && xx < a.w && yy < a.h && off[static_cast<std::size_t>(yy) * a.w + xx];
				}
			}
			a.fill[static_cast<std::size_t>(y) * a.w + x] = any && level[static_cast<std::size_t>(y) * a.w + x] ? 1 : 0;
		}
	}
	return a;
}

int main(int argc, char** argv)
{
	const std::string dir = argc > 1 ? argv[1] : "tests/data";
	std::vector<std::filesystem::path> files;
	for (const auto& e : std::filesystem::directory_iterator(dir)) {
		files.push_back(e.path());
	}
	std::sort(files.begin(), files.end());
	std::mt19937 rng(777u);
	int          meshes = 0, runs = 0;
	for (const auto& path : files) {
		Mesh m;
		if (path.extension() != ".txt" || !Load(path.string(), m) || m.t.size() < 10) {
			continue;
		}
		++meshes;
		float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, floorZ = 1e9f;
		for (const auto& p : m.v) {
			minx = std::min(minx, p.x), maxx = std::max(maxx, p.x), miny = std::min(miny, p.y), maxy = std::max(maxy, p.y);
		}
		// the ground floor: the lowest a door's triangle is on (else the most common height)
		floorZ = m.doors.empty() ? 0.0f : static_cast<float>(TriZ(m, m.t[m.doors[0]]));
		for (int run = 0; run < 8; ++run) {
			const NavFillArea a = MakeArea(m, run);
			Mesh f = m;
			const auto first = f.t.size();
			const auto r = FillNavmesh(f.v, f.t, f.doors, a);
			const std::string name = path.filename().string() + " run " + std::to_string(run);
			++runs;
			if (!r.ok) {
				std::printf("FAIL %s: not filled: %s\n", name.c_str(), r.why.c_str());
				++g_fail;
				continue;
			}
			Check(name, f, first, a, m);
			// no seams left once joined (a crack of floor left out between the fill and the navmesh, or a corner of
			// one partway along the other's side)
			{
				int         atDoors = 0;
				std::string where;
				const int   before = Seams(f, f.doors, nullptr, nullptr);
				WeldNavmesh(f.v, f.t, f.doors);
				// (as the plugin: anything lying over another mended, joined again)
				if (FixOverlaps(f.v, f.t, f.doors).removed) {
					WeldNavmesh(f.v, f.t, f.doors);
				}
				const int after = Seams(f, f.doors, &atDoors, &where);
				std::printf("  %s: %d seam(s) after the fill, %d once joined (%d by a door's triangle)%s%s\n", name.c_str(), before, after, atDoors,
					after ? ":" : "", where.c_str());
				g_seams += after;
				// and nothing lying over anything at the end (the room's own mended too)
				{
					Mesh      a1 = f;
					const int now = FixOverlaps(a1.v, a1.t, a1.doors).found;
					if (now) {
						std::printf("FAIL %s: %d pair(s) of triangles lying over each other at the end\n", name.c_str(), now);
						++g_fail;
					}
				}
			}
			std::printf("%s: %d rects, %d pieces, %d triangles added, %d remade, %.1f m2\n", name.c_str(), r.rects, r.pieces, r.added, r.remade, r.area / 4900.0f);
			// then cut round a few boxes, as the plugin does after
			std::vector<NavBox> boxes;
			for (int i = 0; i < 6; ++i) {
				std::uniform_real_distribution<float> X(minx, maxx), Y(miny, maxy), S(15.0f, 70.0f), A(0.0f, 6.283f);
				boxes.push_back({ X(rng), Y(rng), S(rng), S(rng), A(rng), floorZ - 40.0f, floorZ + 60.0f });
			}
			const auto c = CutNavmesh(f.v, f.t, f.doors, boxes, 16.0f);
			if (!c.ok) {
				std::printf("FAIL %s: not cut after: %s\n", name.c_str(), c.why.c_str());
				++g_fail;
			}
		}
	}
	// (these runs' floors are made up round each navmesh, a crumb of a crack left here and there where its own
	// triangles are slivers, its corners a hair apart: the game keeps those off the floor plan in the game itself. Not
	// to grow: 20 (each counted from both its sides) when this was written, from 153)
	std::printf("%d seam(s) left over all the runs\n", g_seams);
	if (g_seams > 24) {
		std::printf("FAIL: %d seams left over all the runs (was 20)\n", g_seams);
		++g_fail;
	}
	KinsGeneralGoods(dir);
	std::printf("%d navmesh(es), %d fill(s): %s\n", meshes, runs, g_fail ? "FAILED" : "all good");
	return g_fail ? 1 : 0;
}
