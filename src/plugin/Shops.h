// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "../sim/Economy.h"
#include "EspIds.h"

// The player's shops: what they own, where it stands, what's on the shelves, the till, the ledger's history. Kept in
// the SKSE co-save. The six kinds each have one room in Hearthshop.esp, so one shop of each.
namespace Shops
{
	struct LogLine
	{
		double      hours = 0;  // game time
		std::string text;
		int         gold = 0;
	};

	struct Shop
	{
		int           id = 0;
		sim::ShopKind kind = sim::ShopKind::GeneralGoods;
		std::string   name;

		// outside
		RE::FormID building = 0;   // the house front
		RE::FormID door = 0;       // the front door
		RE::FormID outside = 0;    // a marker on the street in front of the door, facing out: where you come out
		std::vector<RE::FormID> moreDoors;    // the building's other doorways' doors (they take you in too)
		std::vector<RE::FormID> moreOutside;  // a marker in front of each of those: where you come out by the room's
		                                      // matching door
		std::vector<RE::FormID> extras;       // working furniture round the building (a smithy's forge, workbench...)
		RE::FormID worldspace = 0;
		RE::NiPoint3 pos;          // the building's
		float        yaw = 0.0f;

		// inside: what the player put there
		std::vector<RE::FormID> furniture;
		std::map<RE::FormID, std::string> names;  // furniture you've named (the Furnish page)
		std::vector<RE::FormID> yard;  // pieces put outside, round the building (not the customers': only for show)
		std::map<RE::FormID, std::vector<RE::FormID>> parts;  // a piece's parts placed with it (a lamp's light, a pit's fire)

		// the business
		sim::ShopState state;
		int            till = 0;           // gold waiting to be collected
		double         lastSim = 0.0;      // game hours, when the away-simulation last ran
		int            soldToday = 0, goldToday = 0;
		int            dayOfToday = -1;
		int            soldTotal = 0, goldTotal = 0, visitorsTotal = 0;
		std::map<std::string, int> bestSellers;  // item name -> how many
		std::deque<LogLine> log;                 // the latest first, at most 60
		int            lastUpkeepDay = -1;
		// the days it was open at some time (an hour's enough): only those are paid for, rent and taxes and its hands'
		// and bard's wages; shut all day, nothing's owed. openFrom: open since that day (till it's shut), -1: shut
		std::vector<int> openDays;
		int              openFrom = -1;
		int            wageTakings = 0;  // gold taken since the hands were last paid: theirs is a tenth of it each, a day
		int            awayVisitors = 0, awayGold = 0;  // since the player was last here (told when they come back)
		bool           present = false;
		// a hired hand (one): paid from the till each day, keep the hours, serve and restock
		struct Hire
		{
			RE::FormID actor = 0;
			int        wage = 10;     // gold a day
			int        lastPaidDay = -1;
			int        unpaid = 0;    // days they've gone unpaid (past Staff::kOverdueDays: they quit)
			int        owed = 0;      // the gold of those days, not paid them yet
			RE::FormID lean = 0;      // her lean marker (persistent), the middle of where she goes about the shop: her
			                          // link to it isn't kept by the save, so it's made again from this as a game loads
		};
		std::vector<Hire> hires;
		// goods put out for sale by hand (Goods.h): each the thing itself, standing still where it was put
		struct Good
		{
			RE::FormID ref = 0;
			RE::FormID on = 0;  // the furniture it stands on (customers come there to look), or 0
			// where it was put, and turned (kept: each time its 3D comes in it's put back just so, before the game's
			// physics moves it; in a case, on the sloping bed, things slid and turned each visit)
			RE::NiPoint3 pos;
			RE::NiPoint3 rot;
			bool         placed = false;
			// what it is, so it sells while you're away (the room unloaded, the thing itself isn't in the game to ask),
			// and sold so: taken off the shelf the next time the room loads
			RE::FormID   base = 0;
			bool         soldAway = false;
		};
		std::vector<Good> goods;
		// where a good sold: a hired hand puts another of the same there, when there's one in storage
		struct Gap
		{
			RE::FormID   base = 0;
			RE::NiPoint3 pos;
			float        yaw = 0.0f;
			RE::FormID   on = 0;
			float        tilt = 0.0f;  // (flipped: turned end over end)
		};
		std::vector<Gap> gaps;
		bool           heldShut = false;   // closed by you: a hand won't open it again till you do
		bool           counterRoom = false;  // a Hired Counter with room behind it (as last seen in the shop)
		int            maxAtOnce = 4;        // customers in it at the same time (its Business page; 0: nobody comes in)
		bool           serveYourself = true;  // with you in it and no hand at work, customers wait at the counter for you (its Business page)
		bool           takeOrders = true;     // now and then a customer orders something it hasn't out (its Business page)
		int            bard = -1;             // the tavern's bard (EspIds::kBards), hired in its ledger; -1: none
		RE::FormID     bardRef = 0;           // where they are (made the first time you're in with them hired)
		int            bardPaidDay = -1;      // the last day the bard was paid for (Bard::kWage a day)
		int            bardUnpaid = 0;        // days the bard has gone unpaid (past Staff::kOverdueDays: they leave)
		int            bardOwed = 0;          // gold owed the bard for them
		int            cook = -1;             // the tavern's cook (EspIds::kCooks), hired in its ledger; -1: none
		RE::FormID     cookRef = 0;           // where they are (made the first time you're in with them hired)
		int            cookPaidDay = -1;      // the last day the cook was paid for (Cook::kWage a day)
		int            cookUnpaid = 0;        // days the cook has gone unpaid (past Staff::kOverdueDays: they leave)
		int            cookOwed = 0;          // gold owed the cook for them
		std::vector<RE::FormID> built;        // pieces paid for in materials (Settings: Materials): given back when put away
		float          groundReach = 350.0f;  // how far past its walls the ground is eased back into the land (350: 5 m, the most)
		bool           packed = false;  // picked up: put away, set up again later from the ledger
		// what customers asked for that wasn't out (Config orders): brought from your pack (the ledger) by the day it's
		// due, paid for well; let go by, the shop's name suffers a little
		struct Order
		{
			int         id = 0;
			RE::FormID  item = 0;
			int         count = 1;
			int         pay = 0;      // all of them together
			double      due = 0.0;    // game hours
			std::string who;
			RE::FormID  actor = 0;
		};
		std::vector<Order> orders;
		// flyers (Flyers.h): handed to people round the land. Each town or place they're handed out in knows of the
		// shop for a while (its people come from there, however far), and each person handed one knows of it; more
		// trade for the word going round
		struct Reach
		{
			RE::FormID loc = 0;    // the town or place (a BGSLocation)
			RE::FormID world = 0;  // its worldspace, if outdoors (its people are looked for there)
			int        given = 0;
			double     last = 0.0;  // game hours, the last handed out there
		};
		std::vector<Reach>      reach;
		std::vector<RE::FormID> known;  // people handed one (the latest kMaxKnown)
		// what's past a Staff Door (furniture and goods put out there): no customer goes there, nothing's sold from
		// it. Worked out from the shop's floor plan each time it's laid out (Customers), kept for while you're away
		std::vector<RE::FormID> closedOff;
	};

	inline constexpr float kMaxGroundReach = 350.0f;  // 5 m

	// The shop the player is in (inside its room), or null
	Shop* Current();
	Shop* ById(int a_id);
	std::vector<Shop>& All();

	bool InteriorTaken(sim::ShopKind a_kind);  // the one room of that kind is in use
	// the customers in at once a shop of that kind's room takes well (General Goods 4, the Apothecary 3, the Blacksmith 2;
	// else 12): a new shop starts at it at most
	inline int RecommendedAtOnce(sim::ShopKind a_kind)
	{
		switch (a_kind) {
		case sim::ShopKind::GeneralGoods:
			return 4;
		case sim::ShopKind::Alchemy:
			return 3;
		case sim::ShopKind::Blacksmith:
			return 2;
		case sim::ShopKind::Jewelry:
		case sim::ShopKind::Clothing:
			return 4;
		case sim::ShopKind::Tavern:
			return 6;
		default:
			return 12;
		}
	}
	// the most it can be set to: two over that (past it, the room's crowded: customers may get in each other's way
	// or stuck, and the ledger says so)
	inline int MaxAtOnceCap(sim::ShopKind a_kind) { return RecommendedAtOnce(a_kind) + 2; }
	int  Price(sim::ShopKind a_kind);

	// Buying: placement starts (the building's preview in front of you); paid when it's put down
	bool StartBuying(sim::ShopKind a_kind, std::string& a_why);
	// Called by placement when the building is put down
	void Founded(sim::ShopKind a_kind, RE::TESObjectREFR* a_building);
	// The building was moved: its door and the marker outside go where they belong on it
	void Moved(Shop& a_shop);
	// While it's being moved: its doors shown where they'll be with the building at a_pos,
	// a_yaw (put properly by Moved when it's put down); a_show: brought out if packed away
	void PreviewParts(Shop& a_shop, const RE::NiPoint3& a_pos, float a_yaw, bool a_show);
	void HideParts(Shop& a_shop);  // (setting up a packed shop given up: its doors away again)
	// The shop's doors made real teleport doors, each linked to its partner in the room (both ways): the game takes you
	// through itself, preloading the other side as you come to the door, and your followers come too
	void LinkDoors(Shop& a_shop);
	// The front door goes by the shop's name ("Open <name>")
	void NameDoor(const Shop& a_shop);
	// After a load: every shop's pieces put back where they belong (and reloaded flat), for saves from builds that
	// left them where they were first put down
	void Repair();
	// Picked up (everything kept, nothing traded, no rent) and set up again
	bool Pack(Shop& a_shop, std::string& a_why);
	void Unpacked(Shop& a_shop);

	// Everything on a shop's shelves, as the economy sees it (and how to find each stack again)
	struct Stack
	{
		RE::FormID          shelf = 0;    // where customers look at it (the furniture it's on)
		RE::TESBoundObject* item = nullptr;
		int                 count = 0;
		RE::FormID          good = 0;     // a good put out by hand: the thing itself
		std::vector<RE::FormID> goods;    // (all of that kind put out on that furniture: a sale of several takes from them)
	};
	std::vector<sim::StockItem> Stock(const Shop& a_shop, std::vector<Stack>& a_stacks);
	bool                        NothingOut(const Shop& a_shop);
	// the tavern with a hand at its counter (or you serving): its customers ask there for what's in its Shop Chest
	bool                        ServesFromChest(const Shop& a_shop);  // no goods put out: it can't open (and shuts)
	// what's in its chests and barrels, as stock: sold while you're away, once nothing's left out
	std::vector<sim::StockItem> StorageStock(const Shop& a_shop, std::vector<Stack>& a_stacks);
	bool                        SomethingToSell(const Shop& a_shop);  // goods out; or, away, in storage
	// ---- the yard: a square round a shop's building outside (Config's size out from its middle, turned with it),
	// to furnish: never on or against the building itself
	Shop* YardAt(const RE::NiPoint3& a_pos, RE::FormID a_worldspace);  // the shop whose yard that is (none: nullptr)
	// the yard's edges, in the building's own axes: YardSize out each way, and always 4 m past its walls (a big building)
	void  YardBox(const Shop& a_shop, float& a_x0, float& a_y0, float& a_x1, float& a_y1);
	bool  InYard(const Shop& a_shop, const RE::NiPoint3& a_pos, std::string* a_why = nullptr);
	// where you're furnishing: your shop's room (Current), else the yard you stand in outside (a_outside)
	Shop* Furnishing(bool* a_outside = nullptr);
	sim::ItemCat                CatOf(const RE::TESBoundObject* a_item);

	// A sale happened (a customer in the shop, or the away-simulation): the item leaves the shelf, the gold goes in the till
	void Sold(Shop& a_shop, const Stack& a_stack, int a_count, int a_gold, sim::CustomerKind a_who, const char* a_buyer, bool a_toast);
	// the two halves of a sale, for a customer who takes things from the shelves and pays at the counter (a hand
	// there): off the shelf (how many went), then paid for
	int  TakeOff(Shop& a_shop, const Stack& a_stack, int a_count);
	void Paid(Shop& a_shop, const RE::TESBoundObject* a_item, int a_count, int a_gold, sim::CustomerKind a_who, const char* a_buyer, bool a_toast);
	void AddLog(Shop& a_shop, std::string a_text, int a_gold);
	// a little over the price, for being served quickly (served by you at the counter)
	void Tip(Shop& a_shop, int a_gold, const char* a_who);
	// Orders: asked for (false: the shop has as many as it takes, or that one's asked for already); brought from your
	// pack (false, and why, if you haven't them); turned down
	bool AddOrder(Shop& a_shop, const RE::TESBoundObject* a_item, int a_count, int a_pay, const char* a_who, RE::FormID a_actor);
	bool FillOrder(Shop& a_shop, int a_id, std::string& a_why);
	void DropOrder(Shop& a_shop, int a_id);
	// Flyers' word of mouth (x trade); a town or place's name, as the reach shows it
	float       WordOfMouth(const Shop& a_shop);
	std::string PlaceName(RE::FormID a_loc);
	bool        Reached(const Shop::Reach& a_r);  // still talked of (handed out there within kReachDays)
	inline constexpr int    kMaxKnown = 300;
	inline constexpr double kReachDays = 10.0;
	inline constexpr int kMaxOrders = 3;  // a shop's at once
	// a piece of the Staff only group (a Staff Door, a bed, bedroom furniture): never shopped from
	bool StaffPiece(const RE::TESObjectREFR* a_ref);
	bool StaffDoor(const RE::TESObjectREFR* a_ref);
	// not for customers: a staff piece, or past a Staff Door (a good: on such a piece, or standing past one)
	bool Private(const Shop& a_shop, RE::FormID a_ref);
	inline constexpr double kOrderHours = 168.0;  // a week to bring it

	// The away-simulation, from when it last ran up to now (on coming back, opening the ledger, every few game hours)
	void CatchUp(Shop& a_shop, bool a_report);

	void Collect(Shop& a_shop, int a_amount = -1, bool a_notify = true);
	int  PutIn(Shop& a_shop, int a_amount);  // that much of your purse into the till (what you have of it): what went in  // the till (or that much of it) into the player's purse (a_notify: the note in the corner, with the sound of gold)
	void SetOpen(Shop& a_shop, bool a_open);
	// A tavern opens only with a hired hand (they pour; nobody else does)
	bool NeedsHand(const Shop& a_shop);
	// The days it's been open on, up to today (call before anything's paid, and as it opens or shuts); how many of the
	// days a_from to a_to (not a_to: today, not over yet) it was open at some time
	void NoteOpen(Shop& a_shop);
	int  OpenDays(const Shop& a_shop, int a_from, int a_to);

	// The door between the street and the room
	// a_by: the door used (each doorway has its own way in and out; 0: the front)
	void GoInside(Shop& a_shop, RE::Actor* a_who, RE::FormID a_by = 0);
	void GoOutside(Shop& a_shop, RE::Actor* a_who, RE::FormID a_by = 0);
	bool IsShopDoor(const RE::TESObjectREFR* a_ref, Shop** a_shop, bool& a_inside);

	// Which room a cell is (an interior shop's), or null
	Shop*                    ByCell(const RE::TESObjectCELL* a_cell);
	const EspIds::ShopForms* Forms(sim::ShopKind a_kind);  // an interior kind's room, or null
	// A container of the shop's that's for sale (a shelf, a display, a table, a counter), not storage
	// (chests, barrels: back stock, any goods, not shown or sold)
	bool ForSale(const RE::TESObjectREFR* a_ref);
	// The front door's sill (its bottom edge: the doorstep), relative to the building's origin. A door's own origin is
	// higher up the door (its model reaches below it)
	float DoorSill(sim::ShopKind a_kind);
	float GroundLevel(sim::ShopKind a_kind);  // its level ground outside, up from the building: the sill, or the foot of its stairs

	void OnDataLoaded();
	void Tick(float a_dt);  // the main thread, every frame the game runs

	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // the 'SHPS' record
	void Revert(SKSE::SerializationInterface* a_intfc);
}
