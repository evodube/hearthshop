// Hearthshop - the economy and the walk grid, without the game.
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -o build/shop_test tests/shop_test.cpp src/sim/Economy.cpp src/sim/WalkGrid.cpp
#include "../src/sim/Economy.h"
#include "../src/sim/WalkGrid.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

static int g_fail = 0;
#define CHECK(c)                                                         \
	do {                                                                 \
		if (!(c)) {                                                      \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);     \
			++g_fail;                                                    \
		}                                                                \
	} while (0)

using namespace sim;

static std::vector<StockItem> GeneralStock()
{
	return {
		{ 1, ItemCat::Food, 4, 30 },
		{ 2, ItemCat::Potion, 40, 10 },
		{ 3, ItemCat::Ingredient, 2, 40 },
		{ 4, ItemCat::Misc, 10, 10 },
		{ 5, ItemCat::Drink, 8, 20 },
		{ 6, ItemCat::Weapon, 120, 3 },
	};
}

static void TestPrices()
{
	CHECK(PriceOf(10, 1.0f) == 10);
	CHECK(PriceOf(10, 1.25f) == 13);
	CHECK(PriceOf(0, 2.0f) == 1);  // never free
	ShopState s;
	s.kind = ShopKind::GeneralGoods;
	s.markup = Profile(s.kind).suggestedMarkup;
	CHECK(std::fabs(PriceAppeal(s) - 1.0f) < 1e-4f);
	s.markup = 0.5f;
	CHECK(PriceAppeal(s) > 1.3f);
	s.markup = 3.0f;
	CHECK(PriceAppeal(s) < 0.05f);
}

static void TestTraffic()
{
	auto      stock = GeneralStock();
	ShopState s;
	s.kind = ShopKind::GeneralGoods;
	s.markup = 1.1f;
	s.open = true;
	const float noon = ArrivalsPerHour(s, stock, 13.0f);
	CHECK(noon > 0.5f);
	CHECK(ArrivalsPerHour(s, stock, 3.0f) == 0.0f);   // closed at night
	s.open = false;
	CHECK(ArrivalsPerHour(s, stock, 13.0f) == 0.0f);  // closed by the player
	s.open = true;
	std::vector<StockItem> empty;
	CHECK(ArrivalsPerHour(s, empty, 13.0f) == 0.0f);  // bare shelves
	s.reputation = 90.0f;
	CHECK(ArrivalsPerHour(s, stock, 13.0f) > noon);   // reputation brings people
	s.reputation = 25.0f;
	s.markup = 2.5f;
	CHECK(ArrivalsPerHour(s, stock, 13.0f) < noon * 0.5f);  // so does a fair price
	// a tavern is open past midnight
	ShopState t;
	t.kind = ShopKind::Tavern;
	t.open = true;
	std::vector<StockItem> mead = { { 1, ItemCat::Drink, 20, 30 }, { 2, ItemCat::Food, 6, 30 } };
	CHECK(ArrivalsPerHour(t, mead, 1.0f) > 0.0f);
	CHECK(ArrivalsPerHour(t, mead, 6.0f) == 0.0f);
	// variety: a smithy full of food isn't much of a smithy
	CHECK(Variety(ShopKind::Blacksmith, { { 1, ItemCat::Food, 4, 10 } }) == 0.0f);
	CHECK(Variety(ShopKind::Blacksmith, { { 1, ItemCat::Weapon, 4, 10 }, { 2, ItemCat::Armor, 4, 10 } }) > 0.5f);
}

static void TestVisits()
{
	std::mt19937 rng(1234);
	ShopState    s;
	s.kind = ShopKind::GeneralGoods;
	s.markup = 1.1f;
	s.open = true;
	int sold = 0, gold = 0;
	for (int i = 0; i < 400; ++i) {
		auto  stock = GeneralStock();
		float d = 0.0f;
		auto  c = MakeCustomer(s, RollKind(s, rng), rng);
		const int purse = c.purse;
		auto  sales = Visit(s, c, stock, rng, d);
		int   spent = 0;
		for (const auto& x : sales) {
			sold += x.count;
			spent += x.gold;
			CHECK(x.count > 0);
		}
		CHECK(spent <= purse);  // nobody pays more than they have
		gold += spent;
	}
	CHECK(sold > 50);
	CHECK(gold > 200);
	// gouging sells (almost) nothing
	s.markup = 4.0f;
	int dear = 0;
	for (int i = 0; i < 400; ++i) {
		auto  stock = GeneralStock();
		float d = 0.0f;
		for (const auto& x : Visit(s, MakeCustomer(s, RollKind(s, rng), rng), stock, rng, d)) {
			dear += x.count;
		}
	}
	CHECK(dear < sold / 10);
	// a jeweller's customer won't buy bread there
	ShopState j;
	j.kind = ShopKind::Jewelry;
	auto     c = MakeCustomer(j, CustomerKind::Noble, rng);
	StockItem bread{ 1, ItemCat::Food, 2, 10 };
	CHECK(BuyChance(j, c, bread) == 0.0f);
}

static void TestAway()
{
	std::mt19937 rng(99);
	ShopState    s;
	s.kind = ShopKind::GeneralGoods;
	s.markup = 1.1f;
	s.open = true;
	s.reputation = 25.0f;  // (known in town: an unknown shop's trade is the flyers', below)
	auto stock = GeneralStock();
	int  before = 0;
	for (const auto& x : stock) {
		before += x.count;
	}
	// two days away, from 8 in the morning
	auto r = SimulateAway(s, stock, 8.0, 8.0 + 48.0, rng);
	int  after = 0;
	for (const auto& x : stock) {
		after += x.count;
	}
	int sold = 0;
	for (const auto& x : r.sales) {
		sold += x.count;
	}
	CHECK(r.visitors > 5);
	CHECK(before - after == sold);
	CHECK(r.gold > 0);
	CHECK(r.upkeep == 2 * Profile(s.kind).upkeepPerDay);
	// unknown, no flyers out: a walk-in a day or so; flyers out: the trade comes
	{
		ShopState u = s;
		u.reputation = 0.0f;
		auto st = GeneralStock();
		std::mt19937 rng2(7);
		const auto quiet = SimulateAway(u, st, 0.0, 24.0 * 10.0, rng2);
		CHECK(quiet.visitors <= 12);
		u.word = 1.3f;
		auto st2 = GeneralStock();
		const auto busy = SimulateAway(u, st2, 0.0, 24.0 * 10.0, rng2);
		CHECK(busy.visitors > quiet.visitors);
	}
	// closed: nothing happens but the upkeep
	s.open = false;
	auto stock2 = GeneralStock();
	auto r2 = SimulateAway(s, stock2, 8.0, 56.0, rng);
	CHECK(r2.visitors == 0 && r2.sales.empty());
	// backwards or no time: nothing
	auto r3 = SimulateAway(s, stock2, 50.0, 40.0, rng);
	CHECK(r3.visitors == 0 && r3.upkeep == 0);
}

static void TestGrid()
{
	WalkGrid g;
	g.Reset(0.0f, 0.0f, 20, 20, 32.0f);  // a 640 x 640 room
	auto p = g.FindPath({ 16, 16 }, { 600, 600 });
	CHECK(p.size() == 2);  // open floor: one straight line
	// a wall across the middle with a gap on the right
	for (int x = 0; x < 17; ++x) {
		g.SetBlocked(x, 10, true);
	}
	p = g.FindPath({ 16, 16 }, { 16, 600 });
	CHECK(p.size() >= 3);
	for (std::size_t i = 1; i < p.size(); ++i) {
		CHECK(g.LineFree(p[i - 1], p[i]));
	}
	// close the gap: no way through
	for (int x = 17; x < 20; ++x) {
		g.SetBlocked(x, 10, true);
	}
	CHECK(g.FindPath({ 16, 16 }, { 16, 600 }).empty());
	CHECK(g.Reachable({ 16, 16 }) == 20 * 10);
	// a turned shelf blocks its footprint, and there's a spot to stand in front of it
	WalkGrid h;
	h.Reset(0.0f, 0.0f, 30, 30, 32.0f);
	const float yaw = 3.14159265f * 0.5f;  // facing +X
	h.BlockBox({ 480, 480 }, 100, 20, yaw);
	int x, y;
	h.ToCell({ 480, 560 }, x, y);  // along its length (turned to lie along Y)
	CHECK(h.Blocked(x, y));
	h.ToCell({ 560, 480 }, x, y);  // in front of it
	CHECK(!h.Blocked(x, y));
	bool ok = false;
	auto spot = h.BrowseSpot({ 480, 480 }, 100, 20, yaw, 40, { 50, 50 }, ok);
	CHECK(ok);
	CHECK(spot.x > 480 + 20);  // on its front (+X) side
	CHECK(std::fabs(spot.y - 480) < 40);
	// a case with its +Y side a body's width off a wall: they stand on the open -Y side, not squeezed in behind it
	{
		WalkGrid w;
		w.Reset(0.0f, 0.0f, 30, 30, 32.0f);
		for (int x = 0; x < 30; ++x) {
			w.SetBlocked(x, 20, true);  // the wall
		}
		w.BlockBox({ 480, 560 }, 100, 30, 0.0f);  // (its +Y edge at 590: two cells off the wall at 640)
		bool ok2 = false;
		const auto at = w.BrowseSpot({ 480, 560 }, 100, 30, 0.0f, 30, { 50, 50 }, ok2);
		CHECK(ok2);
		CHECK(at.y < 560);
		// and told its back is -Y, it isn't stood at there
		const auto at2 = w.BrowseSpot({ 480, 300 }, 100, 30, 0.0f, 30, { 50, 50 }, ok2, 3);
		CHECK(ok2);
		CHECK(at2.y > 300);
	}
	// a long shelf (+Y its front) with its middle's front blocked off: slid along it, there's a spot off to one end;
	// centre only, none (never stood at its end)
	{
		WalkGrid w;
		w.Reset(0.0f, 0.0f, 30, 30, 32.0f);
		w.BlockBox({ 480, 480 }, 200, 20, 0.0f);
		w.BlockBox({ 480, 560 }, 60, 40, 0.0f);  // (something stood right in front of its middle)
		bool ok3 = false;
		const auto slid = w.SideSpot({ 480, 480 }, 200, 20, 0.0f, 30, { 50, 50 }, ok3, 0);
		CHECK(ok3 && std::fabs(slid.x - 480) > 40);
		w.SideSpot({ 480, 480 }, 200, 20, 0.0f, 30, { 50, 50 }, ok3, 0, true);
		CHECK(!ok3);
		// nothing in front of it: centre only, at its middle
		WalkGrid v;
		v.Reset(0.0f, 0.0f, 30, 30, 32.0f);
		v.BlockBox({ 480, 480 }, 200, 20, 0.0f);
		const auto mid = v.SideSpot({ 480, 480 }, 200, 20, 0.0f, 30, { 50, 50 }, ok3, 0, true);
		CHECK(ok3 && std::fabs(mid.x - 480) <= 48 && mid.y > 500);
	}
	// nearest free cell out of a blocked spot
	auto nf = h.NearestFree({ 480, 480 }, ok);
	CHECK(ok);
	h.ToCell(nf, x, y);
	CHECK(!h.Blocked(x, y));
	// inflate keeps bodies off walls
	WalkGrid k;
	k.Reset(0, 0, 10, 10, 32);
	k.SetBlocked(5, 5, true);
	k.Inflate(1);
	CHECK(k.Blocked(4, 5) && k.Blocked(6, 6) && !k.Blocked(3, 5));
	// two floors joined by a stair: a ground floor (z 0) x 0..9, a stair up along x 10..19 (rising 20 a cell) in rows
	// 0..3, an upper floor (z 220) over x 0..9 too, reached only by the stair
	WalkGrid u;
	u.Reset(0, 0, 25, 10, 24, false);
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 25; ++x) {
			if (x < 10) {
				u.AddFloor(x, y, 0.0f, false);
				u.AddFloor(x, y, 220.0f, false);  // (the floor above, over the same ground)
			} else if (x < 21 && y < 4) {
				u.AddFloor(x, y, 20.0f * static_cast<float>(x - 10), false);  // the stair
			} else if (x >= 21 && y < 4) {
				u.AddFloor(x, y, 220.0f, false);  // the landing at the top
			}
		}
	}
	const Vec2 down{ 12, 200, 0 }, up{ 12, 200, 220 };
	auto       sp = u.FindPath(down, { 21 * 24 + 12, 50, 220 });
	CHECK(!sp.empty());
	CHECK(!sp.empty() && std::fabs(sp.back().z - 220.0f) < 1.0f);
	// the upper floor over the ground floor is a different place: no way there from below, but for the stair
	u.Reset(0, 0, 25, 10, 24, false);
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			u.AddFloor(x, y, 0.0f, false);
			u.AddFloor(x, y, 220.0f, false);
		}
	}
	CHECK(u.FindPath(down, up).empty() || std::fabs(u.FindPath(down, up).back().z - 220.0f) > 1.0f);
	bool ok2 = false;
	CHECK(std::fabs(u.NearestFree(up, ok2).z - 220.0f) < 1.0f && ok2);
	CHECK(std::fabs(u.NearestFree(down, ok2).z) < 1.0f && ok2);
	// a piece upstairs blocks the upper floor under it: its nearest floor is still upstairs, beside it, not the ground
	// floor right under it
	u.Reset(0, 0, 25, 10, 24, false);
	for (int y = 0; y < 10; ++y) {
		for (int x = 0; x < 10; ++x) {
			u.AddFloor(x, y, 0.0f, false);
			u.AddFloor(x, y, 220.0f, x == 5 && y == 5);  // (the piece's spot upstairs: blocked)
		}
	}
	const auto beside = u.NearestFree({ 5 * 24 + 12, 5 * 24 + 12, 220.0f }, ok2);
	CHECK(ok2 && std::fabs(beside.z - 220.0f) < 1.0f);
}

int main()
{
	TestPrices();
	TestTraffic();
	TestVisits();
	TestAway();
	TestGrid();
	if (g_fail) {
		std::printf("%d check(s) failed\n", g_fail);
		return 1;
	}
	std::printf("all shop tests passed\n");
	return 0;
}
