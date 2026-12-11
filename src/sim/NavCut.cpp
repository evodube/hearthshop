// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "NavCut.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>

namespace sim
{
	namespace
	{
		struct Pt
		{
			double x = 0.0, y = 0.0, z = 0.0;
		};

		using Poly = std::vector<int>;  // vertex ids, in the original triangle's winding

		// (corners are worked out in doubles from the same two ends whichever triangle they're met from: the same
		// corner comes out the same to far finer than these. Loose ones merged, or put on, corners that weren't)
		constexpr double kSnap = 1e-4;    // two corners nearer than this (and on the same floor) are one (less than kOnLine)
		constexpr double kOnLine = 1e-3;  // a corner this near a side is on it
		constexpr double kFloorGap = 30.0;

		// The vertices: the navmesh's, then the new corners (one id each, however many triangles share it)
		struct Verts
		{
			std::vector<Pt>                                         p;
			std::unordered_map<std::int64_t, std::vector<int>>      cells;

			static std::int64_t Key(std::int64_t a_x, std::int64_t a_y) { return (a_x << 32) ^ (a_y & 0xFFFFFFFF); }

			int Add(const Pt& a_p)
			{
				p.push_back(a_p);
				const int id = static_cast<int>(p.size()) - 1;
				cells[Key(static_cast<std::int64_t>(std::floor(a_p.x / kSnap)), static_cast<std::int64_t>(std::floor(a_p.y / kSnap)))].push_back(id);
				return id;
			}
			// the corner at a point (one there already, or a new one)
			int At(const Pt& a_p)
			{
				const auto cx = static_cast<std::int64_t>(std::floor(a_p.x / kSnap));
				const auto cy = static_cast<std::int64_t>(std::floor(a_p.y / kSnap));
				int        best = -1;
				double     bestD = kSnap * kSnap;
				for (std::int64_t dy = -1; dy <= 1; ++dy) {
					for (std::int64_t dx = -1; dx <= 1; ++dx) {
						const auto it = cells.find(Key(cx + dx, cy + dy));
						if (it == cells.end()) {
							continue;
						}
						for (const int id : it->second) {
							const auto& q = p[id];
							const double d = (q.x - a_p.x) * (q.x - a_p.x) + (q.y - a_p.y) * (q.y - a_p.y);
							if (d <= bestD && std::fabs(q.z - a_p.z) < kFloorGap) {
								best = id, bestD = d;
							}
						}
					}
				}
				return best >= 0 ? best : Add(a_p);
			}
		};

		double Cross(const Pt& a, const Pt& b, const Pt& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

		double Area(const Verts& a_v, const Poly& a_p)  // (signed, twice: the original's winding positive or negative)
		{
			double s = 0.0;
			for (std::size_t i = 0; i < a_p.size(); ++i) {
				const auto& a = a_v.p[a_p[i]];
				const auto& b = a_v.p[a_p[(i + 1) % a_p.size()]];
				s += a.x * b.y - b.x * a.y;
			}
			return s;
		}

		// A box as four half-planes: outward normal (nx, ny) and d, a point p outside that side when n.p - d > 0
		struct Side
		{
			double nx, ny, d;
		};
		struct Box
		{
			double cx, cy, hx, hy;
			double ax, ay, bx, by;  // its own X and Y axes in the world
			Side   sides[4];
			Pt     corners[4];
			double z0, z1;
		};

		Box MakeBox(const NavBox& a_b, double a_margin)
		{
			Box b{};
			b.cx = a_b.cx, b.cy = a_b.cy;
			b.hx = a_b.hx + a_margin, b.hy = a_b.hy + a_margin;
			const double s = std::sin(a_b.yaw), c = std::cos(a_b.yaw);
			b.ax = c, b.ay = -s;  // (its local x: lx = dx cos - dy sin, as the plugin's Footprint)
			b.bx = s, b.by = c;   // (its local y: ly = dx sin + dy cos)
			const double pa = b.ax * b.cx + b.ay * b.cy, pb = b.bx * b.cx + b.by * b.cy;
			b.sides[0] = { b.ax, b.ay, pa + b.hx };
			b.sides[1] = { b.bx, b.by, pb + b.hy };
			b.sides[2] = { -b.ax, -b.ay, -pa + b.hx };
			b.sides[3] = { -b.bx, -b.by, -pb + b.hy };
			const double sx[4] = { 1, 1, -1, -1 }, sy[4] = { -1, 1, 1, -1 };
			for (int i = 0; i < 4; ++i) {
				b.corners[i] = { b.cx + sx[i] * b.hx * b.ax + sy[i] * b.hy * b.bx, b.cy + sx[i] * b.hx * b.ay + sy[i] * b.hy * b.by, 0.0 };
			}
			b.z0 = a_b.z0, b.z1 = a_b.z1;
			return b;
		}

		// A polygon and a box overlap (more than touching): separating axes
		bool Overlaps(const Verts& a_v, const Poly& a_p, const Box& a_b)
		{
			auto separated = [&](double nx, double ny) {
				double pmin = 1e30, pmax = -1e30, bmin = 1e30, bmax = -1e30;
				for (const int id : a_p) {
					const double d = nx * a_v.p[id].x + ny * a_v.p[id].y;
					pmin = (std::min)(pmin, d), pmax = (std::max)(pmax, d);
				}
				for (const auto& c : a_b.corners) {
					const double d = nx * c.x + ny * c.y;
					bmin = (std::min)(bmin, d), bmax = (std::max)(bmax, d);
				}
				const double len = std::sqrt(nx * nx + ny * ny);
				return len < 1e-12 || (std::min)(pmax, bmax) - (std::max)(pmin, bmin) < 1e-3 * len;
			};
			if (separated(a_b.ax, a_b.ay) || separated(a_b.bx, a_b.by)) {
				return false;
			}
			for (std::size_t i = 0; i < a_p.size(); ++i) {
				const auto& a = a_v.p[a_p[i]];
				const auto& c = a_v.p[a_p[(i + 1) % a_p.size()]];
				if (separated(-(c.y - a.y), c.x - a.x)) {
					return false;
				}
			}
			return true;
		}

		// A convex polygon cut by a line: the part outside the side (a_out), or inside it. A new corner where a side of
		// the polygon crosses the line: worked out from the side's two corners in the same order whichever triangle
		// it's met from, so both triangles along it get the very same corner
		Poly Clip(Verts& a_v, const Poly& a_p, const Side& a_s, bool a_out)
		{
			// (a corner this near the line is on it: no sliver a hair wide cut off beside it, the box's side bent the
			// hair to meet it. The same corner and line decide the same in every triangle)
			const double eps = 0.1;
			const int    keep = a_out ? 1 : -1;
			auto         side = [&](int id) {
                const double s = a_s.nx * a_v.p[id].x + a_s.ny * a_v.p[id].y - a_s.d;
                return s > eps ? 1 : s < -eps ? -1 : 0;
			};
			Poly out;
			for (std::size_t i = 0; i < a_p.size(); ++i) {
				const int a = a_p[i], b = a_p[(i + 1) % a_p.size()];
				const int ca = side(a), cb = side(b);
				if (ca == keep || ca == 0) {
					out.push_back(a);
				}
				if ((ca == keep && cb == -keep) || (ca == -keep && cb == keep)) {
					const int    lo = (std::min)(a, b), hi = (std::max)(a, b);
					const Pt     pl = a_v.p[lo], ph = a_v.p[hi];
					const double sl = a_s.nx * pl.x + a_s.ny * pl.y - a_s.d;
					const double sh = a_s.nx * ph.x + a_s.ny * ph.y - a_s.d;
					const double t = sl / (sl - sh);
					out.push_back(a_v.At({ pl.x + (ph.x - pl.x) * t, pl.y + (ph.y - pl.y) * t, pl.z + (ph.z - pl.z) * t }));
				}
			}
			// (the same corner twice running: once)
			Poly clean;
			for (const int id : out) {
				if (clean.empty() || clean.back() != id) {
					clean.push_back(id);
				}
			}
			while (clean.size() > 1 && clean.front() == clean.back()) {
				clean.pop_back();
			}
			return clean;
		}

		// A convex polygon less a box: the parts outside it, each convex (cut off by the box's sides in turn)
		std::vector<Poly> Less(Verts& a_v, const Poly& a_p, const Box& a_b, double a_sign)
		{
			std::vector<Poly> parts;
			Poly              rest = a_p;
			for (const auto& s : a_b.sides) {
				Poly out = Clip(a_v, rest, s, true);
				// (kept however thin: a sliver of floor left outside the box still joins what's beside it. Dropped, the
				// triangle across from it had nothing there)
				if (out.size() >= 3 && Area(a_v, out) * a_sign > 1e-6) {
					parts.push_back(std::move(out));
				}
				rest = Clip(a_v, rest, s, false);
				if (rest.size() < 3 || Area(a_v, rest) * a_sign <= 1e-2) {
					break;  // (nothing of it in the box left)
				}
			}
			return parts;  // (rest: in the box, gone)
		}

		// A corner on a polygon's side (not one of its ends) put in it: then no side of one triangle has another's
		// corner in the middle of it
		bool PutInCorners(const Verts& a_v, Poly& a_p, const std::vector<int>& a_candidates)
		{
			bool changed = false;
			Poly out;
			for (std::size_t i = 0; i < a_p.size(); ++i) {
				const int a = a_p[i], b = a_p[(i + 1) % a_p.size()];
				out.push_back(a);
				const auto&                          pa = a_v.p[a];
				const auto&                          pb = a_v.p[b];
				const double                         dx = pb.x - pa.x, dy = pb.y - pa.y;
				const double                         len2 = dx * dx + dy * dy;
				std::vector<std::pair<double, int>> on;
				if (len2 > 1e-12) {
					for (const int w : a_candidates) {
						if (w == a || w == b) {
							continue;
						}
						const auto&  pw = a_v.p[w];
						const double t = ((pw.x - pa.x) * dx + (pw.y - pa.y) * dy) / len2;
						if (t <= 1e-6 || t >= 1.0 - 1e-6) {
							continue;
						}
						const double off = std::fabs((pw.x - pa.x) * dy - (pw.y - pa.y) * dx) / std::sqrt(len2);
						if (off < kOnLine && std::fabs(pw.z - (pa.z + (pb.z - pa.z) * t)) < kFloorGap) {
							on.emplace_back(t, w);
						}
					}
				}
				std::sort(on.begin(), on.end());
				for (const auto& [t, w] : on) {
					if (out.back() != w) {
						out.push_back(w);
						changed = true;
					}
				}
			}
			a_p = std::move(out);
			return changed;
		}

		bool OnSegment(const Pt& p, const Pt& a, const Pt& b, double a_tol = kOnLine)
		{
			const double dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
			if (len2 < 1e-12) {
				return false;
			}
			const double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2;
			return t > 1e-6 && t < 1.0 - 1e-6 && std::fabs((p.x - a.x) * dy - (p.y - a.y) * dx) / std::sqrt(len2) < a_tol;
		}

		// A convex polygon (corners on its sides allowed) in triangles: ears cut off, none with a corner on its new side
		bool Triangulate(const Verts& a_v, Poly a_p, double a_sign, std::vector<std::array<int, 3>>& a_out)
		{
			while (a_p.size() > 3) {
				int    best = -1;
				double bestScore = -1.0;
				const auto n = a_p.size();
				for (std::size_t i = 0; i < n; ++i) {
					const auto& pa = a_v.p[a_p[(i + n - 1) % n]];
					const auto& pb = a_v.p[a_p[i]];
					const auto& pc = a_v.p[a_p[(i + 1) % n]];
					const double ar = Cross(pa, pb, pc) * a_sign;
					if (ar <= 1e-6) {
						continue;  // (a corner along a straight side: no ear)
					}
					bool clear = true;
					for (std::size_t j = 0; j < n && clear; ++j) {
						if (j == i || j == (i + 1) % n || j == (i + n - 1) % n) {
							continue;
						}
						const auto& pj = a_v.p[a_p[j]];
						if (OnSegment(pj, pa, pc, 1e-4) || (Cross(pa, pb, pj) * a_sign > 0 && Cross(pb, pc, pj) * a_sign > 0 && Cross(pc, pa, pj) * a_sign > 0)) {
							clear = false;
						}
					}
					if (!clear) {
						continue;
					}
					// (the fullest ear first: fewer slivers)
					const double l = std::hypot(pa.x - pb.x, pa.y - pb.y) + std::hypot(pb.x - pc.x, pb.y - pc.y) + std::hypot(pc.x - pa.x, pc.y - pa.y);
					const double score = ar / (l * l + 1e-9);
					if (score > bestScore) {
						best = static_cast<int>(i), bestScore = score;
					}
				}
				if (best < 0) {
					return false;
				}
				const auto n2 = a_p.size();
				a_out.push_back({ a_p[(best + n2 - 1) % n2], a_p[best], a_p[(best + 1) % n2] });
				a_p.erase(a_p.begin() + best);
			}
			if (Cross(a_v.p[a_p[0]], a_v.p[a_p[1]], a_v.p[a_p[2]]) * a_sign <= 1e-6) {
				return false;
			}
			a_out.push_back({ a_p[0], a_p[1], a_p[2] });
			return true;
		}
	}

	namespace
	{
		NavCutResult CutOnce(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
			const std::vector<NavBox>& a_boxes, float a_margin);
	}

	NavCutResult CutNavmesh(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
		const std::vector<NavBox>& a_boxes, float a_margin)
	{
		auto r = CutOnce(a_verts, a_tris, a_protected, a_boxes, a_margin);
		if (r.ok) {
			return r;
		}
		// Something wouldn't cut (the game's navmeshes have triangles lying over each other, unjoined, here and there:
		// a box over one of those can't be cut clean). Each box that cuts clean on its own, kept if it still does with
		// those kept before it; the rest left out (as if a door's: that piece walked round by the floor plan alone)
		const std::string   why = r.why;
		std::vector<NavBox> alone;
		int                 failed = 0;
		for (const auto& b : a_boxes) {
			if (CutOnce(a_verts, a_tris, a_protected, { b }, a_margin).ok) {
				alone.push_back(b);
			} else {
				++failed;
			}
		}
		r = CutOnce(a_verts, a_tris, a_protected, alone, a_margin);
		if (!r.ok) {
			// (each clean alone, not all together: added one by one, each kept if they still cut clean)
			std::vector<NavBox> kept;
			for (const auto& b : alone) {
				kept.push_back(b);
				if (!CutOnce(a_verts, a_tris, a_protected, kept, a_margin).ok) {
					kept.pop_back();
					++failed;
				}
			}
			r = CutOnce(a_verts, a_tris, a_protected, kept, a_margin);
		}
		r.boxesFailed = failed;
		r.firstWhy = why;
		return r;
	}

	namespace
	{
	NavCutResult CutOnce(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
		const std::vector<NavBox>& a_boxes, float a_margin)
	{
		NavCutResult r;
		const int    nv = static_cast<int>(a_verts.size()), nt = static_cast<int>(a_tris.size());
		Verts        v;
		v.p.reserve(a_verts.size() + 1024);
		for (const auto& p : a_verts) {
			v.Add({ p.x, p.y, p.z });
		}
		auto live = [&](int t) { return !(a_tris[t].flags & kNavDeleted); };
		auto valid = [&](int t) {
			const auto& tr = a_tris[t];
			return tr.v[0] < nv && tr.v[1] < nv && tr.v[2] < nv;
		};
		std::vector<std::uint8_t> isProtected(nt, 0);
		for (const auto t : a_protected) {
			if (t < nt) {
				isProtected[t] = 1;
			}
		}
		for (int t = 0; t < nt; ++t) {
			if (a_tris[t].flags & kNavLinkFlags) {
				isProtected[t] = 1;
			}
		}
		auto triPoly = [&](int t) { return Poly{ a_tris[t].v[0], a_tris[t].v[1], a_tris[t].v[2] }; };
		auto midZ = [&](int t) { return (v.p[a_tris[t].v[0]].z + v.p[a_tris[t].v[1]].z + v.p[a_tris[t].v[2]].z) / 3.0; };
		auto neighbours = [&](int t, std::vector<int>& a_out) {
			for (int k = 0; k < 3; ++k) {
				const auto o = a_tris[t].n[k];
				if (!(a_tris[t].flags & (1 << k)) && o != kNavNone && o < nt) {
					a_out.push_back(o);
				}
			}
		};

		// each box, and the triangles it's over: left out if it touches a door's triangle or a link's (or one beside)
		std::vector<Box>              boxes;
		std::vector<std::vector<int>> over;  // per triangle: the boxes over it
		over.resize(nt);
		for (const auto& nb : a_boxes) {
			const Box        b = MakeBox(nb, a_margin);
			std::vector<int> under;
			for (int t = 0; t < nt; ++t) {
				if (!live(t) || !valid(t)) {
					continue;
				}
				const double z = midZ(t);
				if (z < b.z0 || z > b.z1) {
					continue;
				}
				if (Overlaps(v, triPoly(t), b)) {
					under.push_back(t);
				}
			}
			if (under.empty()) {
				continue;
			}
			// (over a door's triangle, or a link's: left out. One beside it only matters if the cut would change that
			// one too: checked once it's cut, below)
			if (std::any_of(under.begin(), under.end(), [&](int t) { return isProtected[t] != 0; })) {
				++r.boxesSkipped;
				continue;
			}
			const int bi = static_cast<int>(boxes.size());
			boxes.push_back(b);
			for (const int t : under) {
				over[t].push_back(bi);
			}
		}

		// the triangles under boxes, less the boxes: convex parts each
		std::map<int, std::vector<Poly>> parts;
		std::map<int, double>            sign;
		for (int t = 0; t < nt; ++t) {
			if (over[t].empty()) {
				continue;
			}
			const Poly   tp = triPoly(t);
			const double s = Area(v, tp) >= 0.0 ? 1.0 : -1.0;
			if (std::fabs(Area(v, tp)) < 1e-6) {
				continue;  // (a triangle with no floor: left be)
			}
			std::vector<Poly> polys{ tp };
			for (const int bi : over[t]) {
				std::vector<Poly> next;
				for (const auto& p : polys) {
					if (Overlaps(v, p, boxes[bi])) {
						auto less = Less(v, p, boxes[bi], s);
						next.insert(next.end(), less.begin(), less.end());
					} else {
						next.push_back(p);
					}
				}
				polys = std::move(next);
			}
			parts[t] = std::move(polys);
			sign[t] = s;
		}
		if (parts.empty()) {
			r.ok = true;
			return r;
		}
		std::set<int> boxesUsed;
		for (const auto& [t, ps] : parts) {
			for (const int bi : over[t]) {
				boxesUsed.insert(bi);
			}
		}
		r.boxesCut = static_cast<int>(boxesUsed.size());

		// the triangles beside them (their shared sides may have new corners on them)
		std::set<int> ring;
		for (const auto& [t, ps] : parts) {
			std::vector<int> nb;
			neighbours(t, nb);
			for (const int o : nb) {
				if (!parts.contains(o) && live(o) && valid(o)) {
					ring.insert(o);
				}
			}
		}
		// every polygon: the corners on its sides put in, from the triangle itself and from the one joined across that
		// side, never from one that merely lies there (the game's navmeshes have triangles overlapping a little,
		// unjoined). A triangle beside that gets one is changed too
		std::map<int, std::vector<int>> own;  // each triangle cut: the corners of its parts
		for (const auto& [t, ps] : parts) {
			std::set<int> c;
			for (const auto& p : ps) {
				c.insert(p.begin(), p.end());
			}
			own[t].assign(c.begin(), c.end());
		}
		auto onSide = [&](int t, int k, int id) {  // a corner on triangle t's side k (its ends included)
			const auto& a = v.p[a_tris[t].v[k]];
			const auto& b = v.p[a_tris[t].v[(k + 1) % 3]];
			const auto& p = v.p[id];
			const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
			if (l2 < 1e-12) {
				return false;
			}
			const double u = ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2;
			return u > -1e-6 && u < 1 + 1e-6 && std::fabs((p.x - a.x) * dy - (p.y - a.y) * dx) / std::sqrt(l2) < kOnLine;
		};
		// a polygon of triangle t: each side, the corners that can go on it
		auto putIn = [&](int t, Poly& p, bool a_ring) {
			bool changedAny = false;
			Poly out;
			for (std::size_t i = 0; i < p.size(); ++i) {
				const int a = p[i], b = p[(i + 1) % p.size()];
				std::vector<int> c;
				if (!a_ring) {
					c = own[t];
				}
				for (int k = 0; k < 3; ++k) {
					// (a triangle whole, beside: its sides in order, side i is edge i. That matters for one with no
					// floor, all three corners in a line, where every side lies along the others)
					const bool here = a_ring ? static_cast<std::size_t>(k) == i : onSide(t, k, a) && onSide(t, k, b);
					const auto o = a_tris[t].n[k];
					if ((a_tris[t].flags & (1 << k)) || o == kNavNone || o >= nt || !own.contains(o) || !here) {
						continue;
					}
					c.insert(c.end(), own[o].begin(), own[o].end());
				}
				Poly seg{ a, b };
				PutInCorners(v, seg, c);
				// (seg: a, what's on a-b, then b and back round to a: all but the last b)
				for (std::size_t j = 0; j + 1 < seg.size(); ++j) {
					if (seg[j] == b) {
						break;
					}
					out.push_back(seg[j]);
				}
				changedAny = changedAny || seg.size() > 2;
			}
			p = std::move(out);
			return changedAny;
		};
		std::map<int, std::vector<Poly>> changed;
		for (auto& [t, ps] : parts) {
			// (unchanged: still the one polygon, its own three corners)
			const auto& o = a_tris[t].v;
			bool        same = ps.size() == 1 && ps[0].size() == 3 &&
			            std::is_permutation(ps[0].begin(), ps[0].end(), std::begin(o), std::end(o), [](int x, std::uint16_t y) { return x == y; });
			for (auto& p : ps) {
				same = !putIn(t, p, false) && same;
			}
			if (!same) {
				changed[t] = ps;
			}
		}
		for (const int t : ring) {
			Poly p = triPoly(t);
			if (putIn(t, p, true)) {
				changed[t] = { p };
				sign[t] = Area(v, triPoly(t)) >= 0.0 ? 1.0 : -1.0;
			}
		}
		if (changed.empty()) {
			r.ok = true;
			return r;
		}
		for (const auto& [t, ps] : changed) {
			if (isProtected[t]) {
				r.why = "it would change a door's or a link's triangle (" + std::to_string(t) + ")";
				return r;
			}
		}

		// in triangles
		std::vector<std::array<int, 3>> tris;
		std::vector<int>                source;
		double                          before = 0.0, after = 0.0;
		for (const auto& [t, ps] : changed) {
			before += std::fabs(Area(v, triPoly(t))) / 2.0;
			for (const auto& p : ps) {
				std::vector<std::array<int, 3>> out;
				if (std::fabs(Area(v, triPoly(t))) < 1e-6) {
					// (a triangle with no floor, beside a cut, with a corner put on its side: a fan of them, no floor
					// still, joining what it joined)
					for (std::size_t i = 1; i + 1 < p.size(); ++i) {
						out.push_back({ p[0], p[i], p[i + 1] });
					}
				} else if (!Triangulate(v, p, sign[t], out)) {
					r.why = "a part of triangle " + std::to_string(t) + " wouldn't go into triangles";
					return r;
				}
				for (const auto& tr : out) {
					tris.push_back(tr);
					source.push_back(t);
					after += std::fabs(Cross(v.p[tr[0]], v.p[tr[1]], v.p[tr[2]])) / 2.0;
				}
			}
		}
		if (static_cast<std::size_t>(nt) + tris.size() >= 0xFFFF || v.p.size() >= 0xFFFF) {
			r.why = "more triangles or corners than a navmesh takes";
			return r;
		}

		// joined: each new triangle's sides to the new one or the unchanged one across them (by their corners)
		std::map<std::pair<int, int>, std::pair<int, int>> sideOf;  // (a, b) -> (triangle, side)
		auto add = [&](int a, int b, int tri, int k) {
			return sideOf.emplace(std::make_pair(a, b), std::make_pair(tri, k)).second;
		};
		for (std::size_t i = 0; i < tris.size(); ++i) {
			for (int k = 0; k < 3; ++k) {
				if (!add(tris[i][k], tris[i][(k + 1) % 3], nt + static_cast<int>(i), k)) {
					r.why = "two new triangles on the same side";
					return r;
				}
			}
		}
		std::set<int> unchangedBeside;
		for (const auto& [t, ps] : changed) {
			std::vector<int> nb;
			neighbours(t, nb);
			for (const int o : nb) {
				if (!changed.contains(o) && live(o) && valid(o)) {
					unchangedBeside.insert(o);
				}
			}
		}
		for (const int u : unchangedBeside) {
			for (int k = 0; k < 3; ++k) {
				add(a_tris[u].v[k], a_tris[u].v[(k + 1) % 3], u, k);
			}
		}
		r.newTris.resize(tris.size());
		for (std::size_t i = 0; i < tris.size(); ++i) {
			auto& nt3 = r.newTris[i];
			const auto& src = a_tris[source[i]];
			for (int k = 0; k < 3; ++k) {
				nt3.v[k] = static_cast<std::uint16_t>(tris[i][k]);
				const auto it = sideOf.find({ tris[i][(k + 1) % 3], tris[i][k] });
				nt3.n[k] = it != sideOf.end() ? static_cast<std::uint16_t>(it->second.first) : kNavNone;
			}
			nt3.flags = static_cast<std::uint16_t>(src.flags & ~(kNavLinkFlags | kNavDeleted));
			nt3.cover = 0;
			r.newTriSource.push_back(static_cast<std::uint16_t>(source[i]));
		}
		for (const int u : unchangedBeside) {
			std::array<std::uint16_t, 3> n{ a_tris[u].n[0], a_tris[u].n[1], a_tris[u].n[2] };
			for (int k = 0; k < 3; ++k) {
				if ((a_tris[u].flags & (1 << k)) || n[k] == kNavNone || !changed.contains(n[k])) {
					continue;
				}
				const auto it = sideOf.find({ a_tris[u].v[(k + 1) % 3], a_tris[u].v[k] });
				if (it == sideOf.end() || it->second.first < nt) {
					// (nothing across it now: right, if the box covers that side; else a new triangle's missing there)
					const auto& pa = v.p[a_tris[u].v[k]];
					const auto& pb = v.p[a_tris[u].v[(k + 1) % 3]];
					const double mx = (pa.x + pb.x) / 2.0, my = (pa.y + pb.y) / 2.0;
					const bool   covered = std::any_of(boxes.begin(), boxes.end(), [&](const Box& b) {
                        const double dx = mx - b.cx, dy = my - b.cy;
                        return std::fabs(dx * b.ax + dy * b.ay) <= b.hx + 0.05 && std::fabs(dx * b.bx + dy * b.by) <= b.hy + 0.05;
                    });
					if (!covered) {
						r.why = "triangle " + std::to_string(u) + " lost its neighbour across a side";
						return r;
					}
					n[k] = kNavNone;
					continue;
				}
				n[k] = static_cast<std::uint16_t>(it->second.first);
			}
			r.relinked.emplace_back(static_cast<std::uint16_t>(u), n);
		}
		// every join both ways
		for (std::size_t i = 0; i < r.newTris.size(); ++i) {
			for (int k = 0; k < 3; ++k) {
				const auto o = r.newTris[i].n[k];
				if (o == kNavNone || o >= nt) {
					if (o != kNavNone) {
						const auto& other = r.newTris[o - nt];
						if (std::none_of(std::begin(other.n), std::end(other.n), [&](std::uint16_t x) { return x == nt + i; })) {
							r.why = "a join one way only";
							return r;
						}
					}
					continue;
				}
				const auto rl = std::find_if(r.relinked.begin(), r.relinked.end(), [&](const auto& e) { return e.first == o; });
				if (rl == r.relinked.end() || std::none_of(rl->second.begin(), rl->second.end(), [&](std::uint16_t x) { return x == nt + i; })) {
					r.why = "a join to an unchanged triangle one way only";
					return r;
				}
			}
		}
		for (int id = nv; id < static_cast<int>(v.p.size()); ++id) {
			r.newVerts.push_back({ static_cast<float>(v.p[id].x), static_cast<float>(v.p[id].y), static_cast<float>(v.p[id].z) });
		}
		for (const auto& [t, ps] : changed) {
			r.deleted.push_back(static_cast<std::uint16_t>(t));
		}
		r.areaCut = static_cast<float>(before - after);
		r.ok = true;
		return r;
	}
	}

	NavCutResult DropUnder(const std::vector<NavVert>& a_verts, const std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
		const std::vector<NavBox>& a_boxes, float a_margin)
	{
		NavCutResult r;
		const int    nv = static_cast<int>(a_verts.size()), nt = static_cast<int>(a_tris.size());
		std::vector<std::uint8_t> keep(static_cast<std::size_t>(nt), 0), drop(static_cast<std::size_t>(nt), 0);
		for (const auto t : a_protected) {
			if (t < nt) {
				keep[t] = 1;
			}
		}
		std::vector<Box> boxes;
		for (const auto& b : a_boxes) {
			boxes.push_back(MakeBox(b, a_margin));
		}
		std::set<int> used;
		for (int t = 0; t < nt; ++t) {
			const auto& tr = a_tris[t];
			if ((tr.flags & (kNavDeleted | kNavLinkFlags)) || keep[t] || tr.v[0] >= nv || tr.v[1] >= nv || tr.v[2] >= nv) {
				continue;
			}
			const auto&  a = a_verts[tr.v[0]];
			const auto&  b = a_verts[tr.v[1]];
			const auto&  c = a_verts[tr.v[2]];
			const double mx = (a.x + b.x + c.x) / 3.0, my = (a.y + b.y + c.y) / 3.0, mz = (a.z + b.z + c.z) / 3.0;
			for (std::size_t bi = 0; bi < boxes.size(); ++bi) {
				const auto&  B = boxes[bi];
				const double dx = mx - B.cx, dy = my - B.cy;
				if (mz < a_boxes[bi].z0 || mz > a_boxes[bi].z1 || std::fabs(dx * B.ax + dy * B.ay) > B.hx || std::fabs(dx * B.bx + dy * B.by) > B.hy) {
					continue;
				}
				drop[t] = 1;
				used.insert(static_cast<int>(bi));
				r.deleted.push_back(static_cast<std::uint16_t>(t));
				r.areaCut += static_cast<float>(std::fabs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) / 2.0);
				break;
			}
		}
		// what was joined to them: unjoined (never across a link's side: its number is the other navmesh's)
		for (int u = 0; u < nt; ++u) {
			const auto& tr = a_tris[u];
			if (drop[u] || (tr.flags & kNavDeleted)) {
				continue;
			}
			std::array<std::uint16_t, 3> n{ tr.n[0], tr.n[1], tr.n[2] };
			bool                         any = false;
			for (int k = 0; k < 3; ++k) {
				if (!(tr.flags & (1 << k)) && n[k] != kNavNone && n[k] < nt && drop[n[k]]) {
					n[k] = kNavNone;
					any = true;
				}
			}
			if (any) {
				r.relinked.emplace_back(static_cast<std::uint16_t>(u), n);
			}
		}
		r.boxesCut = static_cast<int>(used.size());
		r.ok = true;
		return r;
	}

	NavWeldResult WeldNavmesh(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected)
	{
		NavWeldResult r;
		struct Side
		{
			std::uint16_t t;
			int           k;
		};
		std::vector<Side> free;
		auto              guarded = [&](std::size_t t) { return std::find(a_protected.begin(), a_protected.end(), static_cast<std::uint16_t>(t)) != a_protected.end(); };
		// First the sides lying along another whose corners don't meet (a T: one side's corner partway along the other's):
		// the long side's triangle split at that corner, in two (the original deleted, two new at the end, its
		// neighbours pointed at them), till the corners meet and they can be joined below
		auto freeSides = [&]() {
			std::vector<Side> out;
			for (std::size_t t = 0; t < a_tris.size(); ++t) {
				const auto& T = a_tris[t];
				if ((T.flags & kNavDeleted) || guarded(t) || T.v[0] >= a_verts.size() || T.v[1] >= a_verts.size() || T.v[2] >= a_verts.size()) {
					continue;
				}
				for (int k = 0; k < 3; ++k) {
					if (T.n[k] == kNavNone && !(T.flags & (1 << k))) {
						out.push_back({ static_cast<std::uint16_t>(t), k });
					}
				}
			}
			return out;
		};
		// (a 32-unit grid over the floor: what lies by a point or a side found without going through everything)
		constexpr double kB = 32.0;
		auto key = [](long long x, long long y) { return (x << 32) ^ (y & 0xFFFFFFFFll); };
		auto cellsOver = [&](double x0, double y0, double x1, double y1, auto&& a_fn) {
			for (long long y = static_cast<long long>(std::floor(y0 / kB)); y <= static_cast<long long>(std::floor(y1 / kB)); ++y) {
				for (long long x = static_cast<long long>(std::floor(x0 / kB)); x <= static_cast<long long>(std::floor(x1 / kB)); ++x) {
					a_fn(key(x, y));
				}
			}
		};
		std::unordered_map<long long, std::vector<std::uint32_t>> triAt;
		auto addTri = [&](std::size_t t) {
			const auto& T = a_tris[t];
			const auto &P = a_verts[T.v[0]], &Q = a_verts[T.v[1]], &W = a_verts[T.v[2]];
			cellsOver(std::min({ P.x, Q.x, W.x }), std::min({ P.y, Q.y, W.y }), std::max({ P.x, Q.x, W.x }), std::max({ P.y, Q.y, W.y }),
				[&](long long k) { triAt[k].push_back(static_cast<std::uint32_t>(t)); });
		};
		for (std::size_t t = 0; t < a_tris.size(); ++t) {
			if (!(a_tris[t].flags & kNavDeleted) && a_tris[t].v[0] < a_verts.size() && a_tris[t].v[1] < a_verts.size() && a_tris[t].v[2] < a_verts.size()) {
				addTri(t);
			}
		}
		// each free side's grid squares
		auto sideIndex = [&](const std::vector<Side>& a_sides) {
			std::unordered_map<long long, std::vector<std::uint32_t>> at;
			for (std::size_t i = 0; i < a_sides.size(); ++i) {
				const auto& T = a_tris[a_sides[i].t];
				const auto &P = a_verts[T.v[a_sides[i].k]], &Q = a_verts[T.v[(a_sides[i].k + 1) % 3]];
				cellsOver(std::min(P.x, Q.x), std::min(P.y, Q.y), std::max(P.x, Q.x), std::max(P.y, Q.y), [&](long long k) { at[k].push_back(static_cast<std::uint32_t>(i)); });
			}
			return at;
		};
		// the free sides near side i (within a few units of it), each once
		auto nearby = [&](const std::unordered_map<long long, std::vector<std::uint32_t>>& a_at, const std::vector<Side>& a_sides, std::size_t i) {
			const auto& T = a_tris[a_sides[i].t];
			const auto &P = a_verts[T.v[a_sides[i].k]], &Q = a_verts[T.v[(a_sides[i].k + 1) % 3]];
			std::vector<std::uint32_t> out;
			cellsOver(std::min(P.x, Q.x) - 6.0, std::min(P.y, Q.y) - 6.0, std::max(P.x, Q.x) + 6.0, std::max(P.y, Q.y) + 6.0, [&](long long k) {
				if (const auto it = a_at.find(k); it != a_at.end()) {
					out.insert(out.end(), it->second.begin(), it->second.end());
				}
			});
			std::sort(out.begin(), out.end());
			out.erase(std::unique(out.begin(), out.end()), out.end());
			return out;
		};
		// (the floor at a point well inside a live triangle, half a unit in from its sides: covered)
		auto covered = [&](double x, double y, double z, double a_in = 0.5) {
			const auto it = triAt.find(key(static_cast<long long>(std::floor(x / kB)), static_cast<long long>(std::floor(y / kB))));
			if (it == triAt.end()) {
				return false;
			}
			for (const auto t : it->second) {
				const auto& T = a_tris[t];
				if (T.flags & kNavDeleted) {
					continue;
				}
				const NavVert *P[3] = { &a_verts[T.v[0]], &a_verts[T.v[1]], &a_verts[T.v[2]] };
				if (std::fabs((P[0]->z + P[1]->z + P[2]->z) / 3.0 - z) > 40.0) {
					continue;
				}
				const double sg = ((P[1]->x - P[0]->x) * (P[2]->y - P[0]->y) - (P[1]->y - P[0]->y) * (P[2]->x - P[0]->x)) >= 0.0 ? 1.0 : -1.0;
				bool         in = true;
				for (int e = 0; e < 3 && in; ++e) {
					const auto&  u = *P[e];
					const auto&  w = *P[(e + 1) % 3];
					const double sx = w.x - u.x, sy = w.y - u.y, sl = std::sqrt(sx * sx + sy * sy);
					in = sl > 1e-6 && sg * (sx * (y - u.y) - sy * (x - u.x)) / sl > a_in;
				}
				if (in) {
					return true;
				}
			}
			return false;
		};
		for (int pass = 0; pass < 64 && a_tris.size() < 0x7FF0; ++pass) {
			const auto sides = freeSides();
			const auto sideAt = sideIndex(sides);
			int        splits = 0;
			for (std::size_t i = 0; i < sides.size() && a_tris.size() < 0x7FF0; ++i) {
				const NavTri A = a_tris[sides[i].t];  // (a copy: the list grows below)
				if ((A.flags & kNavDeleted) || (A.flags & kNavLinkFlags)) {
					continue;  // (split already this pass; or linked to another navmesh: its link data goes by its number)
				}
				const int   k = sides[i].k;
				const auto &a0 = a_verts[A.v[k]], &a1 = a_verts[A.v[(k + 1) % 3]], &a2 = a_verts[A.v[(k + 2) % 3]];
				const double dx = a1.x - a0.x, dy = a1.y - a0.y, L = std::sqrt(dx * dx + dy * dy);
				if (L < 6.0) {
					continue;
				}
				const double ux = dx / L, uy = dy / L;
				// (out from this side: away from its third corner)
				const double outS = ((a2.x - a0.x) * uy - (a2.y - a0.y) * ux) > 0.0 ? -1.0 : 1.0;
				auto         off = [&](const NavVert& q) { return outS * ((q.x - a0.x) * uy - (q.y - a0.y) * ux); };
				// a corner of another unjoined side running the other way along this one, close by (on it: a T; up to 5
				// units out, the floor between them in no triangle: a crack), nearest this side's first end. Split there,
				// at that very corner: the crack's floor taken into this triangle, the two sides the same and joined below
				std::uint16_t m = kNavNone;
				double        mt = L;
				for (const std::size_t j : nearby(sideAt, sides, i)) {
					const NavTri& B = a_tris[sides[j].t];
					if (sides[j].t == sides[i].t || (B.flags & kNavDeleted)) {
						continue;
					}
					const std::uint16_t bv[2] = { B.v[sides[j].k], B.v[(sides[j].k + 1) % 3] };
					const auto &        c = a_verts[bv[0]], &d = a_verts[bv[1]];
					const double        ex = d.x - c.x, ey = d.y - c.y, M = std::sqrt(ex * ex + ey * ey);
					if (M < 1.0 || (ux * ex + uy * ey) / M > -0.98) {
						continue;  // (not running the other way along it)
					}
					const double oc = off(c), od = off(d);
					if (oc < -0.5 || od < -0.5 || oc > 5.0 || od > 5.0) {
						continue;  // (not just past it)
					}
					const double sc = (c.x - a0.x) * ux + (c.y - a0.y) * uy, sd = (d.x - a0.x) * ux + (d.y - a0.y) * uy;
					const double lo = std::max(0.0, std::min(sc, sd)), hi = std::min(L, std::max(sc, sd));
					if (hi - lo < 2.0) {
						continue;
					}
					// (a crack: its floor between them, half way along where they run together, in no triangle)
					if (std::max(oc, od) > 1.5) {
						const double s = (lo + hi) / 2.0, f = (s - sc) / (sd - sc);
						const double gx = (a0.x + ux * s + c.x + ex * f) / 2.0, gy = (a0.y + uy * s + c.y + ey * f) / 2.0;
						if (covered(gx, gy, a0.z + (a1.z - a0.z) * s / L)) {
							continue;
						}
					}
					for (const auto q : bv) {
						const auto&  Q = a_verts[q];
						const double t = (Q.x - a0.x) * ux + (Q.y - a0.y) * uy;
						if (t < 3.0 || t > L - 3.0 || t >= mt || q == A.v[0] || q == A.v[1] || q == A.v[2] ||
							std::fabs(Q.z - (a0.z + (a1.z - a0.z) * t / L)) > 20.0) {
							continue;
						}
						m = q;
						mt = t;
					}
				}
				if (m == kNavNone) {
					continue;
				}
				// m a hair off the side (2 units or less): A split at a corner of its own on the side, where m comes to it
				// (A's floor just as it was: a hair moved, a sliver of a triangle with its third corner almost on that side
				// had come to lie over the next ones), joined to the other side all the same below (corners within 2)
				if (const auto& Q = a_verts[m]; std::fabs(off(Q)) > 0.02 && off(Q) <= 2.0) {
					if (a_verts.size() >= kNavNone - 1) {
						continue;
					}
					const double t = (Q.x - a0.x) * ux + (Q.y - a0.y) * uy;
					a_verts.push_back({ static_cast<float>(a0.x + ux * t), static_cast<float>(a0.y + uy * t), static_cast<float>(a0.z + (a1.z - a0.z) * t / L) });
					m = static_cast<std::uint16_t>(a_verts.size() - 1);
				} else if (off(Q) > 2.0) {
					// (further off, across a crack: the crack's floor comes into A. Only if it's floor nothing else is on:
					// no other triangle's corner in it, its middle in none)
					const double cx = (a0.x + Q.x + a1.x) / 3.0, cy = (a0.y + Q.y + a1.y) / 3.0;
					bool         clash = covered(cx, cy, (a0.z + Q.z + a1.z) / 3.0);
					auto         inside = [&](const NavVert& p) {
                        auto sd = [&](const NavVert& u, const NavVert& w) { return (w.x - u.x) * (p.y - u.y) - (w.y - u.y) * (p.x - u.x); };
                        const double d1 = sd(a0, Q), d2 = sd(Q, a1), d3 = sd(a1, a0);
                        return (d1 > 1e-6 && d2 > 1e-6 && d3 > 1e-6) || (d1 < -1e-6 && d2 < -1e-6 && d3 < -1e-6);
					};
					cellsOver(std::min({ a0.x, Q.x, a1.x }), std::min({ a0.y, Q.y, a1.y }), std::max({ a0.x, Q.x, a1.x }), std::max({ a0.y, Q.y, a1.y }),
						[&](long long kk) {
							const auto it = triAt.find(kk);
							if (clash || it == triAt.end()) {
								return;
							}
							for (const auto t : it->second) {
								const auto& T = a_tris[t];
								for (int e = 0; e < 3 && !clash && !(T.flags & kNavDeleted); ++e) {
									const auto& p = a_verts[T.v[e]];
									clash = T.v[e] != m && T.v[e] != A.v[k] && T.v[e] != A.v[(k + 1) % 3] && std::fabs(p.z - Q.z) < 40.0 && inside(p);
								}
							}
						});
					if (clash) {
						continue;
					}
				}
				// A split at m: (v[k], m, v[k+2]) and (m, v[k+1], v[k+2]), both turning A's way with some width, its other
				// two neighbours pointed at the new ones
				const std::uint16_t ai = sides[i].t;
				const std::uint16_t v0 = A.v[k], v1 = A.v[(k + 1) % 3], v2 = A.v[(k + 2) % 3];
				auto turn = [&](std::uint16_t p, std::uint16_t q, std::uint16_t w) {
					const auto &P = a_verts[p], &Q = a_verts[q], &W = a_verts[w];
					return (Q.x - P.x) * (W.y - P.y) - (Q.y - P.y) * (W.x - P.x);
				};
				const double t0 = turn(v0, v1, v2), t1 = turn(v0, m, v2), t2 = turn(m, v1, v2);
				auto width = [&](double a_turn, std::uint16_t p, std::uint16_t q, std::uint16_t w) {
					const auto &P = a_verts[p], &Q = a_verts[q], &W = a_verts[w];
					const double lg = std::max({ std::hypot(Q.x - P.x, Q.y - P.y), std::hypot(W.x - Q.x, W.y - Q.y), std::hypot(P.x - W.x, P.y - W.y) });
					return lg > 0.0 ? std::fabs(a_turn) / lg : 0.0;
				};
				if (t1 * t0 <= 0.0 || t2 * t0 <= 0.0 || width(t1, v0, m, v2) < 0.05 || width(t2, m, v1, v2) < 0.05) {
					continue;
				}
				const std::uint16_t n1 = A.n[(k + 1) % 3], n2 = A.n[(k + 2) % 3];
				const auto          i1 = static_cast<std::uint16_t>(a_tris.size()), i2 = static_cast<std::uint16_t>(a_tris.size() + 1);
				NavTri              T1, T2;
				T1.v[0] = v0, T1.v[1] = m, T1.v[2] = v2;
				T1.n[0] = kNavNone, T1.n[1] = i2, T1.n[2] = n2;
				T2.v[0] = m, T2.v[1] = v1, T2.v[2] = v2;
				T2.n[0] = kNavNone, T2.n[1] = n1, T2.n[2] = i1;
				T1.flags = T2.flags = static_cast<std::uint16_t>(A.flags & ~(kNavLinkFlags | kNavDeleted));
				auto repoint = [&](std::uint16_t nb, std::uint16_t to) {
					if (nb == kNavNone || nb >= a_tris.size()) {
						return;
					}
					for (int e = 0; e < 3; ++e) {
						if (a_tris[nb].n[e] == ai) {
							a_tris[nb].n[e] = to;
						}
					}
				};
				repoint(n2, i1);
				repoint(n1, i2);
				a_tris[ai].flags |= kNavDeleted;
				a_tris[ai].n[0] = a_tris[ai].n[1] = a_tris[ai].n[2] = kNavNone;
				a_tris.push_back(T1);
				a_tris.push_back(T2);
				addTri(i1);
				addTri(i2);
				++r.split;
				++splits;
			}
			if (splits) {
				continue;
			}
			// a wedge: two unjoined sides from one corner, running back along each other, their far ends within a few
			// units, the floor between in no triangle. Filled with a triangle of its own (joined to both below)
			const auto sides2 = freeSides();
			const auto side2At = sideIndex(sides2);
			double     winding = 0.0;
			for (const auto& t : a_tris) {
				if (!(t.flags & kNavDeleted)) {
					const auto &P = a_verts[t.v[0]], &Q = a_verts[t.v[1]], &W = a_verts[t.v[2]];
					winding += ((Q.x - P.x) * (W.y - P.y) - (Q.y - P.y) * (W.x - P.x)) > 0.0 ? 1.0 : -1.0;
				}
			}
			const double sgn = winding >= 0.0 ? 1.0 : -1.0;
			std::vector<char> usedSide(sides2.size(), 0);
			int               wedges = 0;
			for (std::size_t i = 0; i < sides2.size(); ++i) {
				if (usedSide[i]) {
					continue;
				}
				const auto&         TA = a_tris[sides2[i].t];
				const std::uint16_t A = TA.v[sides2[i].k], B = TA.v[(sides2[i].k + 1) % 3];
				for (const std::size_t j : nearby(side2At, sides2, i)) {
					if (j == i || usedSide[j] || sides2[j].t == sides2[i].t) {
						continue;
					}
					const auto&         TC = a_tris[sides2[j].t];
					const std::uint16_t C = TC.v[sides2[j].k], D = TC.v[(sides2[j].k + 1) % 3];
					// (A->B, and C->D back along it: the gap between them is A, D, C, B round. One corner shared: a triangle;
					// else two, the gap a thin four-sided crack, its two short sides another's or open)
					if ((B != C && std::hypot(a_verts[B].x - a_verts[C].x, a_verts[B].y - a_verts[C].y) > 5.0) ||
						(A != D && std::hypot(a_verts[A].x - a_verts[D].x, a_verts[A].y - a_verts[D].y) > 5.0) || (A == D && B == C) ||
						std::fabs(a_verts[B].z - a_verts[C].z) > 20.0 || std::fabs(a_verts[A].z - a_verts[D].z) > 20.0) {
						continue;
					}
					std::vector<std::array<std::uint16_t, 3>> put;
					auto good = [&](std::uint16_t p, std::uint16_t q, std::uint16_t w) {
						const auto &P = a_verts[p], &Q = a_verts[q], &W = a_verts[w];
						const double turn = (Q.x - P.x) * (W.y - P.y) - (Q.y - P.y) * (W.x - P.x);
						const double lg = std::max({ std::hypot(Q.x - P.x, Q.y - P.y), std::hypot(W.x - Q.x, W.y - Q.y), std::hypot(P.x - W.x, P.y - W.y) });
						return turn * sgn > 0.0 && lg > 0.0 && std::fabs(turn) / lg >= 0.05 ? std::fabs(turn) / lg : 0.0;
					};
					if (B == C) {
						if (good(B, A, D) > 0.0) {
							put.push_back({ B, A, D });
						}
					} else if (A == D) {
						if (good(B, A, C) > 0.0) {
							put.push_back({ B, A, C });
						}
					} else {
						// (the diagonal giving the wider pair)
						const double w1 = std::min(good(A, D, C), good(A, C, B)), w2 = std::min(good(A, D, B), good(D, C, B));
						if (w1 > 0.0 && w1 >= w2) {
							put.push_back({ A, D, C }), put.push_back({ A, C, B });
						} else if (w2 > 0.0) {
							put.push_back({ A, D, B }), put.push_back({ D, C, B });
						}
					}
					if (put.empty()) {
						continue;  // (turning the wrong way: not a gap between them, they lie over each other)
					}
					double gx = 0.0, gy = 0.0, gz = 0.0;
					for (const auto q : { A, B, C, D }) {
						gx += a_verts[q].x / 4.0, gy += a_verts[q].y / 4.0, gz += a_verts[q].z / 4.0;
					}
					// (nor its triangles' middles in any there already, by a hair: a gap found again from its other sides,
					// filled already)
					bool already = covered(gx, gy, gz);
					for (const auto& c : put) {
						const auto &P = a_verts[c[0]], &Q = a_verts[c[1]], &W = a_verts[c[2]];
						already = already || covered((P.x + Q.x + W.x) / 3.0, (P.y + Q.y + W.y) / 3.0, (P.z + Q.z + W.z) / 3.0, 1e-3);
					}
					if (already) {
						continue;
					}
					const std::uint16_t flags = static_cast<std::uint16_t>(TA.flags & ~(kNavLinkFlags | kNavDeleted));
					const std::size_t   first = a_tris.size();
					for (const auto& c : put) {
						NavTri nt;
						nt.v[0] = c[0], nt.v[1] = c[1], nt.v[2] = c[2];
						nt.flags = flags;
						a_tris.push_back(nt);
						addTri(a_tris.size() - 1);
					}
					// joined at once to the two sides they fill between, and to each other (else those two still free next
					// time round, and the gap, too thin to be found covered, filled again and again)
					auto join = [&](std::size_t x, std::size_t y) {
						for (int e = 0; e < 3; ++e) {
							for (int f = 0; f < 3; ++f) {
								auto &X = a_tris[x], &Y = a_tris[y];
								if (X.v[e] == Y.v[(f + 1) % 3] && X.v[(e + 1) % 3] == Y.v[f] && X.n[e] == kNavNone && Y.n[f] == kNavNone &&
									!(X.flags & (1 << e)) && !(Y.flags & (1 << f))) {
									X.n[e] = static_cast<std::uint16_t>(y);
									Y.n[f] = static_cast<std::uint16_t>(x);
								}
							}
						}
					};
					for (std::size_t q = first; q < a_tris.size(); ++q) {
						join(q, sides2[i].t);
						join(q, sides2[j].t);
						for (std::size_t o = first; o < q; ++o) {
							join(q, o);
						}
					}
					usedSide[i] = usedSide[j] = 1;
					++r.wedges;
					++wedges;
					break;
				}
			}
			if (!wedges) {
				break;
			}
		}
		// then the sides meeting corner to corner, joined both ways
		free = freeSides();
		const auto freeAt = sideIndex(free);
		auto P = [&](const Side& s, int e) -> const NavVert& { return a_verts[a_tris[s.t].v[(s.k + e) % 3]]; };
		auto same = [](const NavVert& a, const NavVert& b) { return std::fabs(a.x - b.x) < 2.0f && std::fabs(a.y - b.y) < 2.0f && std::fabs(a.z - b.z) < 40.0f; };
		std::vector<char> used(free.size(), 0);
		for (std::size_t i = 0; i < free.size(); ++i) {
			if (used[i]) {
				continue;
			}
			const auto &a0 = P(free[i], 0), &a1 = P(free[i], 1);
			for (const std::size_t j : nearby(freeAt, free, i)) {
				if (j <= i || used[j] || free[j].t == free[i].t) {
					continue;
				}
				const auto &b0 = P(free[j], 0), &b1 = P(free[j], 1);
				if ((same(a0, b1) && same(a1, b0)) || (same(a0, b0) && same(a1, b1))) {
					a_tris[free[i].t].n[free[i].k] = free[j].t;
					a_tris[free[j].t].n[free[j].k] = free[i].t;
					used[i] = used[j] = 1;
					++r.joined;
					break;
				}
			}
		}
		// what's left: a side lying along another (both on one line, overlapping, facing each other)
		for (std::size_t i = 0; i < free.size(); ++i) {
			if (used[i]) {
				continue;
			}
			const auto &a0 = P(free[i], 0), &a1 = P(free[i], 1);
			const float dx = a1.x - a0.x, dy = a1.y - a0.y, L = std::sqrt(dx * dx + dy * dy);
			if (L < 4.0f) {
				continue;
			}
			const float ux = dx / L, uy = dy / L;
			for (const std::size_t j : nearby(freeAt, free, i)) {
				if (j == i || used[j] || free[j].t == free[i].t) {
					continue;
				}
				const auto &b0 = P(free[j], 0), &b1 = P(free[j], 1);
				auto off = [&](const NavVert& q) { return std::fabs((q.x - a0.x) * uy - (q.y - a0.y) * ux); };
				if (off(b0) > 2.0f || off(b1) > 2.0f || std::fabs((b0.z + b1.z) - (a0.z + a1.z)) > 80.0f) {
					continue;
				}
				const float s0 = (b0.x - a0.x) * ux + (b0.y - a0.y) * uy, s1 = (b1.x - a0.x) * ux + (b1.y - a0.y) * uy;
				const float lo = (std::max)(0.0f, (std::min)(s0, s1)), hi = (std::min)(L, (std::max)(s0, s1));
				if (hi - lo > 4.0f) {
					++r.open;
					if (r.openAt.size() < 12) {
						r.openAt.push_back({ a0.x + ux * (lo + hi) * 0.5f, a0.y + uy * (lo + hi) * 0.5f, hi - lo });
					}
					break;
				}
			}
		}
		return r;
	}
}

