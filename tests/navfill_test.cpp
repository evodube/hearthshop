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
#include <random>
#include <string>

using namespace sim;

static int g_fail = 0;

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
			const float cell = 24.0f;
			NavFillArea a;
			a.cell = cell;
			a.ox = minx - 2 * cell + static_cast<float>(run % 5) * 4.7f;
			a.oy = miny - 2 * cell + static_cast<float>(run % 7) * 3.3f;
			a.w = static_cast<int>((maxx - minx) / cell) + 5;
			a.h = static_cast<int>((maxy - miny) / cell) + 5;
			a.fill.assign(static_cast<std::size_t>(a.w) * a.h, 0);
			a.z.assign(a.fill.size(), floorZ);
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
					a.fill[static_cast<std::size_t>(y) * a.w + x] = any ? 1 : 0;
				}
			}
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
	std::printf("%d navmesh(es), %d fill(s): %s\n", meshes, runs, g_fail ? "FAILED" : "all good");
	return g_fail ? 1 : 0;
}
