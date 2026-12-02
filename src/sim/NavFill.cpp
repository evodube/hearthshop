// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "NavFill.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_set>
#include <utility>

namespace sim
{
	namespace
	{
		struct P
		{
			double x = 0.0, y = 0.0;
		};

		double Cross(P a, P b, P c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

		double Area2(const std::vector<P>& a_p)
		{
			double s = 0.0;
			for (std::size_t i = 0, j = a_p.size() - 1; i < a_p.size(); j = i++) {
				s += a_p[j].x * a_p[i].y - a_p[i].x * a_p[j].y;
			}
			return s;
		}

		// the part of a convex polygon on one side of the line a->b: a_sign * Cross(a, b, p) >= 0 kept
		std::vector<P> Clip(const std::vector<P>& a_poly, P a, P b, double a_sign)
		{
			std::vector<P> out;
			const std::size_t n = a_poly.size();
			for (std::size_t i = 0; i < n; ++i) {
				const P      p = a_poly[i], q = a_poly[(i + 1) % n];
				const double dp = a_sign * Cross(a, b, p), dq = a_sign * Cross(a, b, q);
				if (dp >= 0.0) {
					out.push_back(p);
				}
				if ((dp >= 0.0) != (dq >= 0.0)) {
					const double t = dp / (dp - dq);
					out.push_back({ p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t });
				}
			}
			// (corners the same, or all but on one line: nothing left)
			std::vector<P> clean;
			for (const auto& p : out) {
				if (clean.empty() || std::hypot(p.x - clean.back().x, p.y - clean.back().y) > 1e-6) {
					clean.push_back(p);
				}
			}
			while (clean.size() > 1 && std::hypot(clean.front().x - clean.back().x, clean.front().y - clean.back().y) <= 1e-6) {
				clean.pop_back();
			}
			if (clean.size() < 3 || std::fabs(Area2(clean)) < 1e-6) {
				clean.clear();
			}
			return clean;
		}

		// Triangulated by cutting off ears (a convex polygon with corners along its sides as well): each ear at a
		// corner that turns (not one on a straight side), nothing else in it or on its new side
		bool Ears(std::vector<int> a_loop, const std::vector<NavVert>& a_v, double a_sign, std::vector<std::array<int, 3>>& a_out)
		{
			auto pt = [&](int i) { return P{ a_v[i].x, a_v[i].y }; };
			int  guard = 0;
			while (a_loop.size() > 3 && guard++ < 4096) {
				bool cut = false;
				// (the corner turning most first: the ears come out as round as they can)
				int    best = -1;
				double bestTurn = 0.0;
				const int n = static_cast<int>(a_loop.size());
				for (int i = 0; i < n; ++i) {
					const P      a = pt(a_loop[(i + n - 1) % n]), b = pt(a_loop[i]), c = pt(a_loop[(i + 1) % n]);
					const double turn = a_sign * Cross(a, b, c);
					const double la = std::hypot(b.x - a.x, b.y - a.y), lc = std::hypot(c.x - b.x, c.y - b.y);
					const double lac = std::hypot(c.x - a.x, c.y - a.y);
					if (la < 1e-6 || lc < 1e-6 || turn <= 2e-3 * la * lc || turn / std::max({ la, lc, lac }) < 0.05) {
						continue;  // (a corner on a straight side, or so nearly: an ear there would have no width)
					}
					bool clear = true;
					for (int k = 0; k < n && clear; ++k) {
						if (k == i || k == (i + n - 1) % n || k == (i + 1) % n) {
							continue;
						}
						const P p = pt(a_loop[k]);
						const double d1 = a_sign * Cross(a, b, p), d2 = a_sign * Cross(b, c, p), d3 = a_sign * Cross(c, a, p);
						const double tol = 1e-6 * (la + lc) * (la + lc);
						if (d1 >= -tol && d2 >= -tol && d3 >= -tol) {
							clear = false;  // (in it, or on its new side)
						}
					}
					if (!clear) {
						continue;
					}
					const double s = turn / (la * lc);  // (the sine of the corner: the roundest ear)
					if (best < 0 || s > bestTurn) {
						best = i;
						bestTurn = s;
					}
				}
				if (best >= 0) {
					a_out.push_back({ a_loop[(best + n - 1) % n], a_loop[best], a_loop[(best + 1) % n] });
					a_loop.erase(a_loop.begin() + best);
					cut = true;
				}
				if (!cut) {
					return false;
				}
			}
			if (a_loop.size() == 3) {
				const P a = pt(a_loop[0]), b = pt(a_loop[1]), c = pt(a_loop[2]);
				if (a_sign * Cross(a, b, c) <= 1e-9) {
					return false;
				}
				a_out.push_back({ a_loop[0], a_loop[1], a_loop[2] });
			}
			return true;
		}

		// a piece of floor to fill: convex, on one floor at its height
		struct Shape
		{
			std::vector<P> p;
			double         z = 0.0;
		};

		// the navmesh's triangles' winding (all one way): +1 or -1
		double Winding(const std::vector<NavVert>& a_v, const std::vector<NavTri>& a_t)
		{
			double sum = 0.0;
			for (const auto& t : a_t) {
				if (!(t.flags & kNavDeleted)) {
					const P a{ a_v[t.v[0]].x, a_v[t.v[0]].y }, b{ a_v[t.v[1]].x, a_v[t.v[1]].y }, c{ a_v[t.v[2]].x, a_v[t.v[2]].y };
					sum += Cross(a, b, c) > 0.0 ? 1.0 : -1.0;
				}
			}
			return sum >= 0.0 ? 1.0 : -1.0;
		}

		bool Good(const std::array<int, 3>& t, const std::vector<NavVert>& a_v, double a_sign)
		{
			const P      a{ a_v[t[0]].x, a_v[t[0]].y }, b{ a_v[t[1]].x, a_v[t[1]].y }, c{ a_v[t[2]].x, a_v[t[2]].y };
			const double turn = a_sign * Cross(a, b, c);
			const double longest = std::max({ std::hypot(b.x - a.x, b.y - a.y), std::hypot(c.x - b.x, c.y - b.y), std::hypot(a.x - c.x, a.y - c.y) });
			return turn > 0.0 && longest > 0.0 && turn / longest >= 0.05;  // (some width to it: 0.05 units across at least)
		}

		// A convex piece (corners along its sides too) in triangles, every one with some width: by ears, else from a
		// corner put in its middle. False: not to be had (a sliver, or folded on itself)
		bool Triangulate(std::vector<int> a_loop, std::vector<NavVert>& a_v, double a_sign, std::vector<std::array<int, 3>>& a_out)
		{
			// (a spike: the side going out to a corner and straight back, the piece folded there: the corner left out)
			for (bool again = true; again && a_loop.size() > 3;) {
				again = false;
				const std::size_t n = a_loop.size();
				for (std::size_t i = 0; i < n; ++i) {
					const auto& A = a_v[a_loop[(i + n - 1) % n]];
					const auto& B = a_v[a_loop[i]];
					const auto& C = a_v[a_loop[(i + 1) % n]];
					const double ux = B.x - A.x, uy = B.y - A.y, wx = C.x - B.x, wy = C.y - B.y;
					const double lu = std::hypot(ux, uy), lw = std::hypot(wx, wy);
					// (a fold: the corner with no width to it. Not a sharp corner of a long thin piece: a 2.6-unit-wide
					// sliver's corner had been taken for one, the piece left with a hole where it had been)
					const double lac = std::hypot(C.x - A.x, C.y - A.y);
					if (lu < 1e-9 || lw < 1e-9 || ((ux * wx + uy * wy) < 0.0 && std::fabs(ux * wy - uy * wx) / std::max({ lu, lw, lac }) < 0.05)) {
						a_loop.erase(a_loop.begin() + static_cast<std::ptrdiff_t>(i));
						again = true;
						break;
					}
				}
			}
			if (a_loop.size() < 3) {
				return false;
			}
			std::vector<std::array<int, 3>> out;
			if (Ears(a_loop, a_v, a_sign, out) && std::all_of(out.begin(), out.end(), [&](const auto& t) { return Good(t, a_v, a_sign); })) {
				a_out.insert(a_out.end(), out.begin(), out.end());
				return true;
			}
			double cx = 0.0, cy = 0.0, cz = 0.0;
			for (const int i : a_loop) {
				cx += a_v[i].x, cy += a_v[i].y, cz += a_v[i].z;
			}
			const double n = static_cast<double>(a_loop.size());
			a_v.push_back({ static_cast<float>(cx / n), static_cast<float>(cy / n), static_cast<float>(cz / n) });
			const int c = static_cast<int>(a_v.size() - 1);
			out.clear();
			for (std::size_t i = 0; i < a_loop.size(); ++i) {
				out.push_back({ c, a_loop[i], a_loop[(i + 1) % a_loop.size()] });
				if (!Good(out.back(), a_v, a_sign)) {
					a_v.pop_back();
					return false;
				}
			}
			a_out.insert(a_out.end(), out.begin(), out.end());
			return true;
		}
	}

	namespace
	{
		// The shapes (convex, each on one floor at its height) less the navmesh there, put in: corners shared, every
		// corner on a side put into it, triangulated, joined. False (a_r.why): nothing to be applied
		bool FillShapes(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
			const std::vector<Shape>& a_shapes, NavFillResult& r)
		{
			auto fail = [&](std::string a_why) {
				r.why = std::move(a_why);
				return false;
			};
			const std::size_t nT = a_tris.size();
			auto live = [&](std::size_t t) { return !(a_tris[t].flags & kNavDeleted); };
			auto tp = [&](std::size_t t, int k) { return P{ a_verts[a_tris[t].v[k]].x, a_verts[a_tris[t].v[k]].y }; };
			const double sign = Winding(a_verts, a_tris);

			// ---- each less the navmesh there (its triangles on that floor: within a step or so of it)
			struct Piece
			{
				std::vector<P> p;
				double         z;
			};
			std::vector<Piece> pieces;
			std::vector<std::size_t> near;  // (the navmesh's triangles by the floor filled: the ones given new corners)
			std::vector<std::uint8_t> isNear(nT, 0);
			for (const auto& rc : a_shapes) {
				double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
				for (const auto& q : rc.p) {
					x0 = std::min(x0, q.x), y0 = std::min(y0, q.y), x1 = std::max(x1, q.x), y1 = std::max(y1, q.y);
				}
				std::vector<std::vector<P>> cur{ rc.p };
				if (Area2(cur[0]) * sign < 0.0) {
					std::reverse(cur[0].begin(), cur[0].end());
				}
				for (std::size_t t = 0; t < nT && !cur.empty(); ++t) {
					if (!live(t)) {
						continue;
					}
					double zmin = 1e30, zmax = -1e30, bx0 = 1e30, by0 = 1e30, bx1 = -1e30, by1 = -1e30;
					for (int k = 0; k < 3; ++k) {
						const auto& v = a_verts[a_tris[t].v[k]];
						zmin = std::min<double>(zmin, v.z), zmax = std::max<double>(zmax, v.z);
						bx0 = std::min<double>(bx0, v.x), bx1 = std::max<double>(bx1, v.x);
						by0 = std::min<double>(by0, v.y), by1 = std::max<double>(by1, v.y);
					}
					if (zmax < rc.z - 60.0 || zmin > rc.z + 60.0) {
						continue;  // (another floor)
					}
					if (bx1 < x0 - 1.0 || bx0 > x1 + 1.0 || by1 < y0 - 1.0 || by0 > y1 + 1.0) {
						continue;
					}
					if (!isNear[t]) {
						isNear[t] = 1;
						near.push_back(t);
					}
					const P a = tp(t, 0), b = tp(t, 1), c = tp(t, 2);
					const double ts = Cross(a, b, c) >= 0.0 ? 1.0 : -1.0;  // (this one's own winding)
					const P side[3][2] = { { a, b }, { b, c }, { c, a } };
					std::vector<std::vector<P>> next;
					for (auto& poly : cur) {
						auto rest = poly;
						for (int k = 0; k < 3 && !rest.empty(); ++k) {
							auto out = Clip(rest, side[k][0], side[k][1], -ts);
							if (!out.empty()) {
								next.push_back(std::move(out));
							}
							rest = Clip(rest, side[k][0], side[k][1], ts);
						}
					}
					cur = std::move(next);
				}
				for (auto& poly : cur) {
					double perim = 0.0;
					for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
						perim += std::hypot(poly[i].x - poly[j].x, poly[i].y - poly[j].y);
					}
					const double area = std::fabs(Area2(poly)) / 2.0;
					// (every piece with any floor to it: a sliver between the navmesh's edge and the next piece, left out,
					// was a crack the game walked nobody across, a wall nobody could see across the way between two pillars.
					// Only crumbs under half a square unit, from a corner a hair off another, go)
					if (area >= 0.5 && perim > 0.0) {
						pieces.push_back({ std::move(poly), rc.z });
					}
				}
			}
			if (pieces.empty()) {
				r.ok = true;
				return true;
			}

			// ---- corners: the navmesh's own where one's there, else new (shared between pieces)
			auto corner = [&](P p, double z) -> int {
				int    best = -1;
				double bd = 0.5;
				for (std::size_t i = 0; i < a_verts.size(); ++i) {
					const auto& v = a_verts[i];
					if (std::fabs(v.z - z) > 60.0) {
						continue;
					}
					const double d = std::hypot(v.x - p.x, v.y - p.y);
					if (d < bd) {
						bd = d;
						best = static_cast<int>(i);
					}
				}
				if (best >= 0) {
					return best;
				}
				a_verts.push_back({ static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(z) });
				return static_cast<int>(a_verts.size() - 1);
			};
			std::vector<std::vector<int>> loops;
			for (const auto& pc : pieces) {
				std::vector<int> loop;
				for (const auto& p : pc.p) {
					const int i = corner(p, pc.z);
					if (loop.empty() || loop.back() != i) {
						loop.push_back(i);
					}
				}
				while (loop.size() > 1 && loop.front() == loop.back()) {
					loop.pop_back();
				}
				// (a spike out and back, two corners made one: the piece a sliver there; left out)
				auto sorted = loop;
				std::sort(sorted.begin(), sorted.end());
				const bool twice = std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end();
				if (loop.size() >= 3 && !twice) {
					loops.push_back(std::move(loop));
					r.area += static_cast<float>(std::fabs(Area2(pc.p)) / 2.0);
				}
			}
			if (a_verts.size() > 0xFFF0) {
				return fail("too many corners");
			}
			r.pieces = static_cast<int>(loops.size());

			// ---- every corner on a side put into it: the new pieces' sides take any corner there; the navmesh's own
			// (not a door's, not one with a link) the new corners on theirs
			std::unordered_set<int> newCorners;
			for (const auto& l : loops) {
				newCorners.insert(l.begin(), l.end());
			}
			std::vector<int> candidates(newCorners.begin(), newCorners.end());
			for (const auto t : near) {
				for (int k = 0; k < 3; ++k) {
					candidates.push_back(a_tris[t].v[k]);
				}
			}
			std::sort(candidates.begin(), candidates.end());
			candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
			auto insertOn = [&](std::vector<int>& a_loop, bool a_onlyNew) {
				std::vector<int> out;
				const std::size_t n = a_loop.size();
				bool              any = false;
				for (std::size_t i = 0; i < n; ++i) {
					const int a = a_loop[i], b = a_loop[(i + 1) % n];
					out.push_back(a);
					const auto& A = a_verts[a];
					const auto& B = a_verts[b];
					const double dx = B.x - A.x, dy = B.y - A.y, len2 = dx * dx + dy * dy;
					if (len2 < 1e-6) {
						continue;
					}
					std::vector<std::pair<double, int>> on;
					for (const int c : candidates) {
						if (c == a || c == b || (a_onlyNew && !newCorners.contains(c)) || std::find(a_loop.begin(), a_loop.end(), c) != a_loop.end() || std::find(out.begin(), out.end(), c) != out.end()) {
							continue;
						}
						const auto&  C = a_verts[c];
						const double t = ((C.x - A.x) * dx + (C.y - A.y) * dy) / len2;
						if (t <= 1e-4 || t >= 1.0 - 1e-4) {
							continue;
						}
						const double px = A.x + dx * t - C.x, py = A.y + dy * t - C.y;
						const double pz = A.z + (B.z - A.z) * t - C.z;
						// (near the side, and in line with it: close by a corner a point is near both sides that meet there)
						const double off = std::sqrt(px * px + py * py), along = std::sqrt(len2) * std::min(t, 1.0 - t);
						if (off < 0.3 && off < 0.01 * along && std::fabs(pz) < 40.0) {
							on.push_back({ t, c });
						}
					}
					std::sort(on.begin(), on.end());
					for (const auto& [t, c] : on) {
						if (out.back() != c) {
							out.push_back(c);
							any = true;
						}
					}
				}
				a_loop = std::move(out);
				return any;
			};
			for (auto& l : loops) {
				insertOn(l, false);
			}
			std::unordered_set<std::uint16_t> prot(a_protected.begin(), a_protected.end());
			std::vector<std::pair<std::size_t, std::vector<int>>> remade;
			for (const auto t : near) {
				if (prot.contains(static_cast<std::uint16_t>(t)) || (a_tris[t].flags & kNavLinkFlags)) {
					continue;
				}
				std::vector<int> l{ a_tris[t].v[0], a_tris[t].v[1], a_tris[t].v[2] };
				if (insertOn(l, true)) {
					remade.push_back({ t, std::move(l) });
				}
			}

			// ---- triangulated, in
			// Each group (a triangle of the navmesh's own made again, a piece) in whole or not at all: never along a side
			// another already has the same way round (lying over it: a hair's fold where corners were made one)
			struct Group
			{
				std::vector<std::array<int, 3>> tris;
				std::uint16_t                   flags = 0;
				std::size_t                     replaces = static_cast<std::size_t>(-1);
				double                          area = 0.0;
			};
			std::vector<Group> groups;
			int                kept = 0;
			for (auto& [t, l] : remade) {
				Group g;
				if (!Triangulate(l, a_verts, sign, g.tris)) {
					++kept;  // (a sliver of the game's own, the corners not quite on it: left as it is, that side unjoined)
					continue;
				}
				g.flags = static_cast<std::uint16_t>(a_tris[t].flags & ~(kNavLinkFlags | kNavDeleted));
				g.replaces = t;
				g.area = 1e30;  // (first)
				groups.push_back(std::move(g));
			}
			for (auto& l : loops) {
				std::vector<P> pts;
				for (const int i : l) {
					pts.push_back({ a_verts[i].x, a_verts[i].y });
				}
				if (Area2(pts) * sign < 0.0) {
					std::reverse(l.begin(), l.end());
				}
				Group g;
				if (!Triangulate(l, a_verts, sign, g.tris)) {
					++r.dropped;  // (a sliver, or folded: left out)
					continue;
				}
				g.area = std::fabs(Area2(pts));
				groups.push_back(std::move(g));
			}
			std::stable_sort(groups.begin(), groups.end(), [](const Group& x, const Group& y) { return x.area > y.area; });
			std::map<std::pair<int, int>, std::size_t> side;
			for (std::size_t t = 0; t < a_tris.size(); ++t) {
				if (!live(t)) {
					continue;
				}
				for (int k = 0; k < 3; ++k) {
					side.emplace(std::make_pair<int, int>(a_tris[t].v[k], a_tris[t].v[(k + 1) % 3]), t);
				}
			}
			const std::size_t first = a_tris.size();
			for (const auto& g : groups) {
				const bool replacing = g.replaces != static_cast<std::size_t>(-1);
				bool       clear = true;
				for (const auto& c : g.tris) {
					for (int k = 0; k < 3 && clear; ++k) {
						const auto o = side.find({ c[k], c[(k + 1) % 3] });
						clear = o == side.end() || (replacing && o->second == g.replaces);
					}
				}
				if (!clear) {
					(replacing ? kept : r.dropped) += 1;
					continue;
				}
				if (a_tris.size() + g.tris.size() > 0x7FF0) {
					return fail("too many triangles");
				}
				if (replacing) {
					auto& old = a_tris[g.replaces];
					for (int k = 0; k < 3; ++k) {
						side.erase({ old.v[k], old.v[(k + 1) % 3] });
					}
					old.flags |= kNavDeleted;
					old.n[0] = old.n[1] = old.n[2] = kNavNone;
					++r.remade;
				}
				for (const auto& c : g.tris) {
					NavTri t;
					for (int k = 0; k < 3; ++k) {
						t.v[k] = static_cast<std::uint16_t>(c[k]);
						side[{ c[k], c[(k + 1) % 3] }] = a_tris.size();
					}
					t.flags = g.flags;
					a_tris.push_back(t);
				}
			}
			r.unjoined = kept;
			r.added = static_cast<int>(a_tris.size() - first);
			r.pieces -= r.dropped;

			// ---- joined: each side to the one across it (the same two corners the other way round)
			for (std::size_t t = 0; t < a_tris.size(); ++t) {
				if (!live(t)) {
					continue;
				}
				auto& tr = a_tris[t];
				for (int k = 0; k < 3; ++k) {
					if (tr.flags & (1 << k)) {
						continue;  // (a link to another navmesh: as it is)
					}
					const bool stale = tr.n[k] == kNavNone || tr.n[k] >= a_tris.size() || !live(tr.n[k]);
					if (t < first && !stale) {
						continue;
					}
					const auto o = side.find({ tr.v[(k + 1) % 3], tr.v[k] });
					tr.n[k] = o != side.end() ? static_cast<std::uint16_t>(o->second) : kNavNone;
				}
			}
			r.ok = true;
			return true;
		}
	}

	NavFillResult FillNavmesh(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected,
		const NavFillArea& a_area)
	{
		NavFillResult r;
		const auto    keepV = a_verts;
		const auto    keepT = a_tris;
		auto          fail = [&](std::string a_why) {
            a_verts = keepV;
            a_tris = keepT;
            r = NavFillResult{};
            r.why = std::move(a_why);
            return r;
		};
		const int w = a_area.w, h = a_area.h;
		if (w <= 0 || h <= 0 || a_area.fill.size() != static_cast<std::size_t>(w) * h || a_area.z.size() != a_area.fill.size()) {
			return fail("no squares");
		}
		// ---- the squares, in rectangles (up to 12 by 12: the triangles no bigger than the game's own)
		struct Rect
		{
			int    x0, y0, x1, y1;  // (inclusive)
			double z;
		};
		std::vector<Rect>         rects;
		std::vector<std::uint8_t> used(a_area.fill.size(), 0);
		auto at = [&](int x, int y) { return static_cast<std::size_t>(y) * w + x; };
		auto open = [&](int x, int y, float z) { return a_area.fill[at(x, y)] && !used[at(x, y)] && std::fabs(a_area.z[at(x, y)] - z) < 20.0f; };
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				if (!a_area.fill[at(x, y)] || used[at(x, y)]) {
					continue;
				}
				const float z = a_area.z[at(x, y)];
				int         x1 = x;
				while (x1 + 1 < w && x1 + 1 - x < 12 && open(x1 + 1, y, z)) {
					++x1;
				}
				int y1 = y;
				while (y1 + 1 < h && y1 + 1 - y < 12) {
					bool row = true;
					for (int k = x; k <= x1 && row; ++k) {
						row = open(k, y1 + 1, z);
					}
					if (!row) {
						break;
					}
					++y1;
				}
				double zs = 0.0;
				for (int yy = y; yy <= y1; ++yy) {
					for (int xx = x; xx <= x1; ++xx) {
						used[at(xx, yy)] = 1;
						zs += a_area.z[at(xx, yy)];
					}
				}
				rects.push_back({ x, y, x1, y1, zs / ((x1 - x + 1) * (y1 - y + 1)) });
			}
		}
		r.rects = static_cast<int>(rects.size());
		if (rects.empty()) {
			r.ok = true;
			return r;
		}
		std::vector<Shape> shapes;
		for (const auto& rc : rects) {
			const double x0 = a_area.ox + rc.x0 * a_area.cell, y0 = a_area.oy + rc.y0 * a_area.cell;
			const double x1 = a_area.ox + (rc.x1 + 1) * a_area.cell, y1 = a_area.oy + (rc.y1 + 1) * a_area.cell;
			shapes.push_back({ { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }, rc.z });
		}
		if (!FillShapes(a_verts, a_tris, a_protected, shapes, r)) {
			return fail(r.why);
		}
		return r;
	}

	NavOverlapResult FixOverlaps(std::vector<NavVert>& a_verts, std::vector<NavTri>& a_tris, const std::vector<std::uint16_t>& a_protected)
	{
		NavOverlapResult r;
		const auto       keepV = a_verts;
		const auto       keepT = a_tris;
		constexpr std::uint16_t kOverlap = 0x20;
		const std::unordered_set<std::uint16_t> prot(a_protected.begin(), a_protected.end());
		auto live = [&](std::size_t t) { return !(a_tris[t].flags & kNavDeleted); };
		auto pt = [&](std::size_t t, int k) { return P{ a_verts[a_tris[t].v[k]].x, a_verts[a_tris[t].v[k]].y }; };
		auto zAt = [&](std::size_t t) { return (a_verts[a_tris[t].v[0]].z + a_verts[a_tris[t].v[1]].z + a_verts[a_tris[t].v[2]].z) / 3.0; };
		// the floor two triangles both cover (none: 0)
		auto shared = [&](std::size_t a, std::size_t b, P& a_mid) {
			std::vector<P> poly{ pt(a, 0), pt(a, 1), pt(a, 2) };
			const double sb = Cross(pt(b, 0), pt(b, 1), pt(b, 2)) >= 0.0 ? 1.0 : -1.0;
			for (int k = 0; k < 3 && !poly.empty(); ++k) {
				poly = Clip(poly, pt(b, k), pt(b, (k + 1) % 3), sb);
			}
			if (poly.empty()) {
				return 0.0;
			}
			a_mid = {};
			for (const auto& q : poly) {
				a_mid.x += q.x / static_cast<double>(poly.size()), a_mid.y += q.y / static_cast<double>(poly.size());
			}
			return std::fabs(Area2(poly)) / 2.0;
		};
		// a triangle's floor height at a point (on its plane)
		auto planeZ = [&](std::size_t t, const P& q) {
			const auto &A = a_verts[a_tris[t].v[0]], &B = a_verts[a_tris[t].v[1]], &C = a_verts[a_tris[t].v[2]];
			const double d = (B.y - C.y) * (A.x - C.x) + (C.x - B.x) * (A.y - C.y);
			if (std::fabs(d) < 1e-9) {
				return (A.z + B.z + C.z) / 3.0;
			}
			const double l1 = ((B.y - C.y) * (q.x - C.x) + (C.x - B.x) * (q.y - C.y)) / d;
			const double l2 = ((C.y - A.y) * (q.x - C.x) + (A.x - C.x) * (q.y - C.y)) / d;
			return l1 * A.z + l2 * B.z + (1.0 - l1 - l2) * C.z;
		};
		auto joined = [&](std::size_t a, std::size_t b) {
			return a_tris[a].n[0] == b || a_tris[a].n[1] == b || a_tris[a].n[2] == b || a_tris[b].n[0] == a || a_tris[b].n[1] == a || a_tris[b].n[2] == a;
		};
		auto fixable = [&](std::size_t t) { return !prot.contains(static_cast<std::uint16_t>(t)) && !(a_tris[t].flags & kNavLinkFlags); };
		for (int pass = 0; pass < 16; ++pass) {
			// pairs on one floor (within a step of each other there), covering more than a square unit together
			std::vector<std::pair<std::size_t, std::size_t>> pairs;
			std::vector<double> lap(a_tris.size(), 0.0);
			std::vector<int>    count(a_tris.size(), 0);
			std::vector<std::array<double, 4>> box(a_tris.size());
			for (std::size_t t = 0; t < a_tris.size(); ++t) {
				if (!live(t)) {
					continue;
				}
				box[t] = { 1e30, 1e30, -1e30, -1e30 };
				for (int k = 0; k < 3; ++k) {
					const auto& v = a_verts[a_tris[t].v[k]];
					box[t] = { std::min<double>(box[t][0], v.x), std::min<double>(box[t][1], v.y), std::max<double>(box[t][2], v.x), std::max<double>(box[t][3], v.y) };
				}
			}
			for (std::size_t a = 0; a < a_tris.size(); ++a) {
				if (!live(a) || (a_tris[a].flags & kOverlap)) {
					continue;
				}
				for (std::size_t b = a + 1; b < a_tris.size(); ++b) {
					if (!live(b) || (a_tris[b].flags & kOverlap) || box[a][2] < box[b][0] || box[b][2] < box[a][0] || box[a][3] < box[b][1] ||
						box[b][3] < box[a][1] || std::fabs(zAt(a) - zAt(b)) > 60.0 || joined(a, b)) {
						continue;
					}
					P          mid;
					const auto area = shared(a, b, mid);
					if (area <= 1.0 || std::fabs(planeZ(a, mid) - planeZ(b, mid)) > 20.0) {
						continue;  // (none to speak of; or one floor over another there, a step or more apart: no overlap)
					}
					if (pairs.empty() && pass == 0) {
						r.atX = static_cast<float>(mid.x), r.atY = static_cast<float>(mid.y);
					}
					pairs.push_back({ a, b });
					lap[a] += area, lap[b] += area;
					++count[a], ++count[b];
				}
			}
			if (pass == 0) {
				r.found = static_cast<int>(pairs.size());
			}
			if (pairs.empty()) {
				break;
			}
			// the one lying over the most (then over the most floor) that can be taken out
			std::size_t worst = a_tris.size();
			for (const auto& [a, b] : pairs) {
				for (const auto t : { a, b }) {
					if (fixable(t) && (worst == a_tris.size() || count[t] > count[worst] || (count[t] == count[worst] && lap[t] > lap[worst]))) {
						worst = t;
					}
				}
			}
			if (worst == a_tris.size()) {
				r.left = static_cast<int>(pairs.size());
				break;
			}
			// out, and the floor it covered filled in again round the rest
			Shape sh;
			sh.p = { pt(worst, 0), pt(worst, 1), pt(worst, 2) };
			sh.z = zAt(worst);
			auto& w = a_tris[worst];
			for (int k = 0; k < 3; ++k) {
				if (!(w.flags & (1 << k)) && w.n[k] != kNavNone && w.n[k] < a_tris.size()) {
					auto& o = a_tris[w.n[k]];
					for (int e = 0; e < 3; ++e) {
						if (!(o.flags & (1 << e)) && o.n[e] == worst) {
							o.n[e] = kNavNone;  // (joined again below, to what's put in its place)
						}
					}
				}
			}
			w.flags |= kNavDeleted;
			w.n[0] = w.n[1] = w.n[2] = kNavNone;
			const std::size_t before = a_tris.size();
			NavFillResult     fr;
			if (!FillShapes(a_verts, a_tris, a_protected, { sh }, fr)) {
				a_verts = keepV;
				a_tris = keepT;
				r = NavOverlapResult{};
				r.why = fr.why;
				return r;
			}
			++r.removed;
			r.added += static_cast<int>(a_tris.size() - before);
		}
		r.ok = true;
		return r;
	}
}
