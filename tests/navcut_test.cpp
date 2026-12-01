// Hearthshop - cutting a navmesh round furniture, without the game: the shops' own navmeshes (tests/data, from
// Hearthshop.esp) cut round boxes put down at random, and the result checked as the game would need it.
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -o build/navcut_test tests/navcut_test.cpp src/sim/NavCut.cpp
//   ./build/navcut_test tests/data
#include "../src/sim/NavCut.h"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>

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

static double Cross(const NavVert& a, const NavVert& b, const NavVert& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

// (on it, or within a hair of it: a point right on a side between two triangles is on one or the other however its
// last bit rounds)
static bool InTri(double x, double y, const NavVert& a, const NavVert& b, const NavVert& c)
{
	auto side = [&](const NavVert& u, const NavVert& w) {
		const double dx = w.x - u.x, dy = w.y - u.y, len = std::sqrt(dx * dx + dy * dy);
		return len < 1e-12 ? 0.0 : ((x - u.x) * dy - (y - u.y) * dx) / len;  // (signed distance)
	};
	const double d1 = side(a, b), d2 = side(b, c), d3 = side(c, a), e = 1e-4;
	const bool   neg = d1 < -e || d2 < -e || d3 < -e, pos = d1 > e || d2 > e || d3 > e;
	return !(neg && pos);
}

static bool InBox(double x, double y, const NavBox& b, double grow)
{
	const double s = std::sin(b.yaw), c = std::cos(b.yaw), dx = x - b.cx, dy = y - b.cy;
	return std::fabs(dx * c - dy * s) < b.hx + grow && std::fabs(dx * s + dy * c) < b.hy + grow;
}

// The navmesh after: originals (less the deleted, with their new joins), then the new ones
static Mesh Apply(const Mesh& a_m, const NavCutResult& a_r)
{
	Mesh out = a_m;
	out.v.insert(out.v.end(), a_r.newVerts.begin(), a_r.newVerts.end());
	for (const auto d : a_r.deleted) {
		auto& t = out.t[d];
		t.flags |= kNavDeleted;
		t.n[0] = t.n[1] = t.n[2] = kNavNone;
	}
	for (const auto& [u, n] : a_r.relinked) {
		for (int k = 0; k < 3; ++k) {
			out.t[u].n[k] = n[k];
		}
	}
	out.t.insert(out.t.end(), a_r.newTris.begin(), a_r.newTris.end());
	return out;
}

static void Check(const std::string& a_name, const Mesh& a_m, const std::vector<NavBox>& a_boxes, float a_margin, const NavCutResult& a_r)
{
	auto fail = [&](const std::string& what) {
		std::printf("FAIL %s: %s\n", a_name.c_str(), what.c_str());
		for (const auto& b : a_boxes) {
			std::printf("   box %.3f %.3f %.3f %.3f %.5f\n", b.cx, b.cy, b.hx, b.hy, b.yaw);
		}
		++g_fail;
	};
	if (!a_r.ok) {
		fail("not cut: " + a_r.why);
		return;
	}
	const Mesh m = Apply(a_m, a_r);
	const auto nt = m.t.size();
	auto       live = [&](std::size_t i) { return !(m.t[i].flags & kNavDeleted); };
	// every join both ways, along the same two corners; deleted ones joined to nothing, and nothing to them
	for (std::size_t i = 0; i < nt; ++i) {
		if (!live(i)) {
			continue;
		}
		const auto& t = m.t[i];
		for (int k = 0; k < 3; ++k) {
			if ((t.flags & (1 << k)) || t.n[k] == kNavNone) {
				continue;
			}
			if (t.n[k] >= nt || !live(t.n[k])) {
				fail("triangle " + std::to_string(i) + " joined to a deleted or missing one");
				continue;
			}
			const auto& o = m.t[t.n[k]];
			bool        back = false;
			for (int j = 0; j < 3; ++j) {
				back = back || (o.n[j] == i && o.v[j] == t.v[(k + 1) % 3] && o.v[(j + 1) % 3] == t.v[k]);
			}
			if (!back) {
				fail("triangle " + std::to_string(i) + " side " + std::to_string(k) + " joined one way, or not along its corners");
			}
		}
		const auto src = i >= a_m.t.size() ? a_r.newTriSource[i - a_m.t.size()] : 0;
		const auto& st = a_m.t[src];
		if (i >= a_m.t.size() && std::fabs(Cross(m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]])) < 1e-6 &&
			std::fabs(Cross(a_m.v[st.v[0]], a_m.v[st.v[1]], a_m.v[st.v[2]])) >= 1e-6) {
			fail("triangle " + std::to_string(i) + " has no area");
		}
	}
	// no side left open where the floor goes on (a step off it, outside the boxes, still on the triangle it came
	// from or the one joined to that across: then pathing couldn't cross where it could before)
	int open = 0;
	for (std::size_t i = a_m.t.size(); i < nt; ++i) {
		const auto& t = m.t[i];
		const int   src = a_r.newTriSource[i - a_m.t.size()];
		const auto& st = a_m.t[src];
		const double sgn = Cross(m.v[t.v[0]], m.v[t.v[1]], m.v[t.v[2]]) > 0 ? 1.0 : -1.0;
		for (int k = 0; k < 3; ++k) {
			if (t.n[k] != kNavNone) {
				continue;
			}
			const auto&  a = m.v[t.v[k]];
			const auto&  b = m.v[t.v[(k + 1) % 3]];
			const double dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
			if (len < 0.5) {
				continue;
			}
			// (outward: away from the triangle's own side of it)
			const double ox = sgn * dy / len, oy = -sgn * dx / len;
			const double px = (a.x + b.x) / 2 + ox * 0.3, py = (a.y + b.y) / 2 + oy * 0.3;
			bool inBox = false;
			for (const auto& bx : a_boxes) {
				inBox = inBox || InBox(px, py, bx, a_margin + 0.5);  // (the cut's side within 0.1 of the box's: NavCut bends it to a corner that near)
			}
			if (inBox) {
				continue;
			}
			// (on one of its triangle's own sides, open before: open still is right)
			bool wasOpen = false;
			for (int j = 0; j < 3; ++j) {
				const auto& sa = a_m.v[st.v[j]];
				const auto& sb = a_m.v[st.v[(j + 1) % 3]];
				const double sx = sb.x - sa.x, sy = sb.y - sa.y, sl = std::sqrt(sx * sx + sy * sy);
				auto on = [&](const NavVert& q) { return sl > 1e-6 && std::fabs((q.x - sa.x) * sy - (q.y - sa.y) * sx) / sl < 0.05; };
				if (on(a) && on(b) && (st.n[j] == kNavNone || (st.flags & (1 << j)))) {
					wasOpen = true;
				}
			}
			const bool noFloor = std::fabs(Cross(a_m.v[st.v[0]], a_m.v[st.v[1]], a_m.v[st.v[2]])) < 1e-6;
			const bool goesOn = !wasOpen && !noFloor;
			if (goesOn) {
				++open;
				if (std::getenv("NAVCUT_DEBUG")) {
					std::printf("   open: new %zu (from %d) side %d-%d (%.3f,%.3f)-(%.3f,%.3f)\n", i, src, t.v[k], t.v[(k + 1) % 3], a.x, a.y, b.x, b.y);
					for (std::size_t q = a_m.t.size(); q < nt; ++q) {
						for (int kk = 0; kk < 3; ++kk) {
							if (m.t[q].v[kk] == t.v[(k + 1) % 3] || m.t[q].v[kk] == t.v[k]) {
								std::printf("      touching new %zu (from %d): %d %d %d n %d %d %d\n", q, a_r.newTriSource[q - a_m.t.size()], m.t[q].v[0], m.t[q].v[1], m.t[q].v[2], m.t[q].n[0], m.t[q].n[1], m.t[q].n[2]);
								break;
							}
						}
					}
				}
			}
		}
	}
	if (open) {
		fail(std::to_string(open) + " new side(s) open where the floor goes on");
	}
	// the floor: the same as before less what's under the boxes, nothing under a box
	double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
	for (const auto& p : a_m.v) {
		minx = std::min<double>(minx, p.x), maxx = std::max<double>(maxx, p.x);
		miny = std::min<double>(miny, p.y), maxy = std::max<double>(maxy, p.y);
	}
	auto covered = [&](const Mesh& mm, double x, double y, bool liveOnly) {
		for (std::size_t i = 0; i < mm.t.size(); ++i) {
			if (liveOnly && (mm.t[i].flags & kNavDeleted)) {
				continue;
			}
			if (InTri(x, y, mm.v[mm.t[i].v[0]], mm.v[mm.t[i].v[1]], mm.v[mm.t[i].v[2]])) {
				return true;
			}
		}
		return false;
	};
	int wrongOn = 0, wrongOff = 0, underBox = 0;
	for (double y = miny + 1.3137; y < maxy; y += 9.7071) {  // (off round numbers: not on a side that runs along them)
		for (double x = minx + 0.7071; x < maxx; x += 9.3137) {
			bool inAny = false, nearEdge = false;
			for (const auto& b : a_boxes) {
				inAny = inAny || InBox(x, y, b, a_margin - 0.2);
				nearEdge = nearEdge || (InBox(x, y, b, a_margin + 0.5) && !InBox(x, y, b, a_margin - 0.5));
			}
			if (nearEdge) {
				continue;
			}
			const bool was = covered(a_m, x, y, true), now = covered(m, x, y, true);
			if (inAny && now) {
				// (a box over a door's triangle is left out: its floor stays)
				++underBox;
			} else if (!inAny && was != now) {
				was ? ++wrongOff : ++wrongOn;
				// (where, and what's there: the triangles it was on, and the new ones nearest)
				std::printf("   floor %s at %.3f %.3f:", was ? "lost" : "gained", x, y);
				for (std::size_t i = 0; i < a_m.t.size(); ++i) {
					const auto& t = a_m.t[i];
					if (!(t.flags & kNavDeleted) && InTri(x, y, a_m.v[t.v[0]], a_m.v[t.v[1]], a_m.v[t.v[2]])) {
						std::printf(" was on %zu%s", i, (m.t[i].flags & kNavDeleted) ? " (cut)" : "");
					}
				}
				for (std::size_t i = a_m.t.size(); i < m.t.size(); ++i) {
					const auto& t = m.t[i];
					double      cx = 0, cy = 0;
					for (int k = 0; k < 3; ++k) {
						cx += m.v[t.v[k]].x / 3.0, cy += m.v[t.v[k]].y / 3.0;
					}
					if (std::hypot(cx - x, cy - y) < 30) {
						std::printf(" | new %zu (from %d): (%.3f,%.3f) (%.3f,%.3f) (%.3f,%.3f)", i, a_r.newTriSource[i - a_m.t.size()], m.v[t.v[0]].x, m.v[t.v[0]].y,
							m.v[t.v[1]].x, m.v[t.v[1]].y, m.v[t.v[2]].x, m.v[t.v[2]].y);
					}
				}
				std::printf("\n");
			}
		}
	}
	if (wrongOff || wrongOn) {
		fail(std::to_string(wrongOff) + " floor sample(s) lost, " + std::to_string(wrongOn) + " gained, away from the boxes");
	}
	if (underBox && !a_r.boxesSkipped && !a_r.boxesFailed) {
		fail(std::to_string(underBox) + " floor sample(s) still under a box");
	}
}

int main(int argc, char** argv)
{
	// (replay: navcut_test <mesh file> replay cx cy hx hy yaw ...: one cut, checked)
	if (argc > 2 && std::string(argv[2]) == "replay") {
		Mesh m;
		if (!Load(argv[1], m)) {
			return 2;
		}
		std::vector<NavBox> boxes;
		for (int i = 3; i + 4 < argc; i += 5) {
			boxes.push_back({ std::strtof(argv[i], nullptr), std::strtof(argv[i + 1], nullptr), std::strtof(argv[i + 2], nullptr),
				std::strtof(argv[i + 3], nullptr), std::strtof(argv[i + 4], nullptr), -1e9f, 1e9f });
		}
		const auto r = CutNavmesh(m.v, m.t, m.doors, boxes, 16.0f);
		Check("replay", m, boxes, 16.0f, r);
		std::printf("replay: %s, %d cut, %d/%d left out%s%s\n", g_fail ? "FAILED" : "good", r.boxesCut, r.boxesSkipped, r.boxesFailed,
			r.firstWhy.empty() ? "" : ": ", r.firstWhy.c_str());
		return g_fail ? 1 : 0;
	}
	const std::string dir = argc > 1 ? argv[1] : "tests/data";
	std::mt19937      rng(std::getenv("NAVCUT_SEED") ? static_cast<unsigned>(std::atoi(std::getenv("NAVCUT_SEED"))) : 12345u);
	int               meshes = 0, runs = 0, cut = 0, skipped = 0, failedBoxes = 0;
	double            cutMs = 0.0, maxMs = 0.0;
	std::size_t       added = 0;
	std::vector<std::filesystem::path> files;  // (in name order: the same layouts wherever it's run)
	for (const auto& e : std::filesystem::directory_iterator(dir)) {
		files.push_back(e.path());
	}
	std::sort(files.begin(), files.end());
	for (const auto& path : files) {
		const std::filesystem::directory_entry e(path);
		Mesh m;
		if (e.path().extension() != ".txt" || !Load(e.path().string(), m) || m.t.size() < 10) {
			continue;
		}
		++meshes;
		float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, floorZ = 1e9f;
		for (const auto& p : m.v) {
			minx = std::min(minx, p.x), maxx = std::max(maxx, p.x), miny = std::min(miny, p.y), maxy = std::max(maxy, p.y);
			floorZ = std::min(floorZ, p.z);
		}
		for (int run = 0; run < 80; ++run) {
			std::vector<NavBox> boxes;
			const int           n = run < 40 ? 1 + static_cast<int>(rng() % 6) : 12 + static_cast<int>(rng() % 14);  // (a shop's worth too)
			for (int i = 0; i < n; ++i) {
				NavBox b;
				b.cx = std::uniform_real_distribution<float>(minx, maxx)(rng);
				b.cy = std::uniform_real_distribution<float>(miny, maxy)(rng);
				b.hx = std::uniform_real_distribution<float>(10.0f, 90.0f)(rng);
				b.hy = std::uniform_real_distribution<float>(10.0f, 50.0f)(rng);
				b.yaw = (run % 3 == 0) ? 0.0f : std::uniform_real_distribution<float>(0.0f, 6.283f)(rng);
				b.z0 = -1e9f, b.z1 = 1e9f;
				boxes.push_back(b);
			}
			const float margin = 16.0f;
			const auto  t0 = std::chrono::steady_clock::now();
			const auto  r = CutNavmesh(m.v, m.t, m.doors, boxes, margin);
			cutMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			maxMs = std::max(maxMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
			Check(e.path().filename().string() + " run " + std::to_string(run), m, boxes, margin, r);
			++runs;
			cut += r.boxesCut, skipped += r.boxesSkipped, added += r.newTris.size();
			failedBoxes += r.boxesFailed;
			if (r.boxesFailed && std::getenv("NAVCUT_DEBUG")) {
				std::printf("   %s run %d: %d box(es) left out (%s)\n", e.path().filename().string().c_str(), run, r.boxesFailed, r.firstWhy.c_str());
			}
		}
		// a table set square against another: the corner where they meet, and the gap between
		for (float gap : { 0.0f, 10.0f, 40.0f }) {
			const float         cx = (minx + maxx) / 2, cy = (miny + maxy) / 2;
			std::vector<NavBox> boxes{ { cx, cy, 60, 30, 0, -1e9f, 1e9f }, { cx + 120 + gap + 32, cy, 60, 30, 0, -1e9f, 1e9f } };
			const auto          r = CutNavmesh(m.v, m.t, m.doors, boxes, 16.0f);
			Check(e.path().filename().string() + " two tables, gap " + std::to_string(gap), m, boxes, 16.0f, r);
			++runs;
		}
	}
	std::printf("navcut: %d navmeshes, %d cuts, %d boxes cut, %d left out (by a door), %d left out (would change a door's triangle, or wouldn't cut clean), %zu triangles added in all: %s\n",
		meshes, runs, cut, skipped, failedBoxes, added, g_fail ? "FAILED" : "all good");
	std::printf("navcut: cutting took %.2f ms a time on average, %.2f ms at most\n", cutMs / runs, maxMs);
	return g_fail ? 1 : 0;
}
