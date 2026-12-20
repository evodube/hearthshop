// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Customers.h"
#include "sim/NavCut.h"
#include "sim/NavFill.h"

#include <fstream>
#include <map>
#include <unordered_set>

#include "Config.h"
#include "EspIds.h"
#include "Shops.h"
#include "Staff.h"
#include "Talk.h"
#include "Bard.h"
#include "Cook.h"
#include "Perf.h"
#include "World.h"
#include "Workshop.h"
#include "Display.h"
#include "Lang.h"
#include "Flyers.h"
#include "Placement.h"
#include "Goods.h"

namespace Customers
{
	namespace
	{
		enum class Phase
		{
			Walking,   // to the next stop, leg by leg
			Browsing,  // looking over a shelf
			Paying,    // at the counter
			Leaving,   // back to the door (or off into the street)
			Wandering, // just in: a few steps about, looking round, before heading anywhere
			Taking,    // beside the thing they're buying: picking it up
			Seated,    // the tavern: sat at a table, eating and drinking what they bought
		};

		// Papyrus' Actor.PathToReference, called from here: it walks them on the navmesh to a marker and reports when
		// they're there (or can't get there). Each leg is a straight run on our own grid, so the navmesh never has to
		// find its way round furniture it doesn't know about.
		struct PathFlag
		{
			std::atomic<int> state{ 0 };  // 0 walking, 1 there, 2 couldn't
		};

		class PathDone final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit PathDone(std::shared_ptr<PathFlag> a_flag) :
				flag_(std::move(a_flag)) {}
			void operator()(RE::BSScript::Variable a_result) override { flag_->state = a_result.GetBool() ? 1 : 2; }
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::shared_ptr<PathFlag> flag_;
		};

		struct Visitor
		{
			RE::FormID                actor = 0;
			RE::FormID                home = 0;    // a marker where they were (they go back there, out of sight)
			RE::FormID                marker = 0;  // the marker they walk to
			int                       shop = 0;
			bool                      interior = true;
			Phase                     phase = Phase::Walking;
			Phase                     after = Phase::Browsing;  // what they do when the walk ends
			std::vector<sim::Vec2>    path;
			std::size_t               leg = 0;
			std::shared_ptr<PathFlag> flag;
			float                     legAge = 0.0f;
			float                     timer = 0.0f;
			float                     still = 0.0f;
			float                     wander = 0.0f;  // seconds left of looking round (between shelves, now and then)
			int                       waitedFor = 0;  // times running they've waited for someone else to finish at a shelf
			float                     browseFor = 0.0f;  // how long at this shelf (rolled once a shelf: not every frame)
			float                     age = 0.0f;     // seconds since they came in
			bool                      toldStuck = false;
			int                       retries = 0;  // walks asked for again, stuck on this leg
			float                     torchCheck = 0.0f;
			// their torches, taken while they're in (in a dim room their AI lights one: they'd draw it, if only for a
			// moment); given back as they go
			std::vector<std::pair<RE::FormID, std::int32_t>> torches;
			RE::NiPoint3              lastPos;
			std::vector<RE::FormID>   plan;  // shelves to look at
			std::size_t               planAt = 0;
			std::vector<RE::FormID>   visited;  // shelves they've been to this visit: never again
			// the tavern: what they bought to eat and drink here, and their time at a table
			int        food = 0, drinks = 0;
			bool       ate = false;         // (at a table and done, or none free: on their way)
			RE::FormID seat = 0;            // (the chair or bench they're making for, or sat in)
			float      sitFor = 0.0f;       // (how long they'll sit, once sat)
			float      sat = 0.0f;          // (how long they've sat so far)
			float      seatedFor = 0.0f;    // (since they were given the seat: not sat in 20 s, given up)
			float      seatWait = -1.0f;    // (waiting for a seat to come free: up to 20 s)
			// (the tavern: not always straight up to the counter. A while about the room first, stood here and there, or
			// sat at a table, then up to ask for what they'll have)
			float      lingerFor = 0.0f;    // (seconds left of it)
			float      idleAt = 0.0f;       // (stood where they are, lingering: then somewhere else, or up to ask)
			bool       sitFirst = false;    // (to pass it sat at a table, if one's free)
			bool       idleSit = false;     // (sat passing the time: nothing to eat or drink yet, up after to ask)
			int        mouthful = 0;        // (0 not yet, 1 eating, 2 drinking)
			float      standing = -1.0f;    // (getting up: how long)
			bool                      paid = false;            // been to the counter: next, the way out
			RE::FormID                looking = 0;  // the shelf (or counter) being walked to / looked at
			int                       payTries = 0;  // (no way to the counter's front: tried again this many times)
			std::optional<float>      facing;        // (stood in front of a piece: the way to face it, square on)
			sim::Customer             wants;
			int                       bought = 0;
			float                     closeDoorIn = 0.0f;
			bool                      toDoor = false;      // (leaving: the last steps, up to the door itself)
			bool                      climbStopped = false;  // (stopped going up stairs that aren't theirs: till back down)
			bool                      doorOpened = false;  // (it's opened for them as they came up to it)
			struct Pick
			{
				Shops::Stack stack;
				sim::Sale    sale;
			};
			std::vector<Pick>         picks;  // what they've chosen at a shelf: taken once they're beside it
			// taken from the shelves, to pay for at the counter (a hand there to take the money)
			struct Owed
			{
				const RE::TESBoundObject* item = nullptr;
				int                       count = 0;
				int                       gold = 0;
				sim::CustomerKind         who{};
				RE::FormID                chest = 0;  // (asked for at the tavern's counter: brought from this chest when paid)
			};
			std::vector<Owed> owed;
			float             waitPay = 0.0f;  // at the counter, waiting for the hand
			float             lastSaid = -99.0f;  // (their age when they last said anything)
			bool              tookIt = false;     // (taking: in their hands now)
			bool              servedHello = false;  // (the hand's greeted them at the counter)
			bool              greetedYou = false;   // (a word to you as they passed you, once a visit)
			bool              toasted = false;      // (the tavern: a word over their drink, once)
			float             cheerIn = 8.0f;       // (the bard playing, they stood listening: till they next clap, or dance)
			float             dancing = 0.0f;       // (dancing: seconds left of it)
			bool              queueing = false;   // (waiting for the one at the counter to finish)
			bool              inLine = false;     // (told the log they're waiting: once a wait)
			float             lineSince = -1.0f;  // (when they joined the line: their place in it, kept as others move about)
			float             payWalkFrom = -1.0f;  // (when they set out for the counter to pay)
			bool              called = false;      // (their turn to pay: called up by CallToPay; theirs till they're off the counter's front)
			float             calledAt = -1.0f;
			float             payFrom = -1.0f;    // (when they first wanted to pay: the line taken in that order, the line full or not)
			bool              grumbled = false;   // (kept waiting in the line: a word about it, once a visit)
			float             payTryAt = -10.0f;  // (when the last try for the Hired Counter's front was, by their age)
			float             yieldFor = 0.0f;    // (giving way to someone just ahead: stood a moment)
			float             aheadCheck = 0.0f;
			float             eyeCheck = 0.0f;
			float             skipCheck = 0.0f;   // (walking: the next leg's point looked for in clear sight)    // (stood still: the marker their eyes are on put at eye height ahead)
			RE::FormID        dodgeFor = 0;       // (seen to, looking ahead: who, and when; not again for a few seconds)
			float             dodgeAt = -10.0f;
			int               blockedBy = 0;      // (times running someone stood in their way)
			int               jams = 0;           // (run into someone this walk: times stood still for them, or gone round)
			float             doorCheck = 0.0f;   // (since they were last looked at for heading out of the door)
			float             doorD = 1e9f;       // (how far from the door at that look)
			int               turnedBack = 0;     // (times turned back from the door mid-visit)
			bool              examine = false;    // (taking: a look at it after)
			bool              forYou = false;     // (at the counter, waiting for you to serve them: no hand at work)
			bool              servedByYou = false;  // (you talked to them at the counter: the sale's yours)
			float             tipShare = 0.0f;    // (served by you: a little over, the sooner the more)
			bool              asked = false;      // (asked for something you hadn't out: an order, once a visit)
			bool              toOrder = false;    // (up to the hand at the counter, to ask for something)
			int               sweeps = 0;         // (looks round the shop for somewhere free, nothing bought yet: so many)
			bool              seatNudged = false;  // (making for their seat: used by them once, as the game uses furniture)
			int               slides = 0;         // (side steps along whatever they walked into, this walk)
			int               reroutes = 0;       // (ways found round whatever stopped them, this walk)
			// Stuck on the way somewhere and carried on from where they stood: where it was (just ahead of them), so the
			// next way there goes round it, and how many walks to that one place have stuck (the third goes by the
			// game's own way there). Cleared when they get somewhere
			std::vector<sim::Vec2> stuckAt;
			// stuck again and again on the one spot (sunk into the floor, pinned by a shelf's corner: Horgeir, 30 times
			// at a clothing shelf, everyone else waiting to pay behind him): how many times running, and where
			sim::Vec2         pinnedAt{};
			int               pinned = 0;
			RE::FormID        stuckFor = 0;
			int               stuckWalks = 0;
			// Stepped aside for someone in a tight spot (an aisle one wide): where they were going, and what then, picked
			// up again once that one's by. Both had stood still for each other, or one had gone the long way round the
			// other through the same gap they stood in, back and forth
			bool              aside = false;
			sim::Vec2         resumeTo{};
			sim::Vec2         asideFrom{};
			Phase             resumeAfter = Phase::Wandering;
			RE::FormID        asideFor = 0;
			float             asideWait = 0.0f;
			float             resumeWander = 0.0f;
			RE::FormID        roundBlocker = 0;   // (the one they last went round on this walk, and how many times)
			int               roundTries = 0;
			RE::NiPoint3      lastGood{};         // (the last place they stood on the shop's floor: back there if they fall through it)
			bool              hasGood = false;
		};

		std::vector<Visitor> g_visitors;
		std::map<int, float> g_paidAt;  // (by shop: when the last customer paid at its counter, by g_chatClock)

		sim::WalkGrid        g_grid;
		int                  g_gridShop = 0;
		bool                 g_gridDirty = true;
		int                  g_navCutTries = 0;      // (the navmesh left uncut for the game's own cuts in it: tries so far)
		float                g_navCutRetry = 0.0f;   // (and the next in this many seconds)
		std::vector<RE::FormID> g_navOut;            // (things put out of the game a moment, the game's navmesh cuts round them gone)
		// spots people were stopped at, with nobody there to stop them (a table's corner the floor plan missed, a gap the
		// game's own walking won't take): off the floor plan for everyone, till the shop's laid out again
		std::vector<sim::Vec2> g_learned;
		bool                 g_blocked = false;
		std::string          g_blockedWhy;       // (for the log, the warning's reason)
		int                  g_lookedThrough = 0;  // (rays that went through someone, as the floor plan was made)
		float                g_floorZ = 0.0f;
		double               g_lastHours = 0.0;
		float                g_arrival = 0.0f;   // accumulated chance of the next arrival
		float                g_sinceArrival = 999.0f;
		int                  g_lastShop = 0;
		std::mt19937         g_rng{ std::random_device{}() };
		std::set<RE::FormID> g_recent;          // who came lately: not again for a while
		std::deque<std::pair<double, RE::FormID>> g_recentAt;

		// whose visit the lines being logged are about (every line about a customer names them: with several in the
		// shop at once, the lines between one's and another's are mixed)
		// who has the way between two customers who ran into each other (lower id first in the key), till when, and
		// whether it's been handed over once already
		struct WayOf
		{
			RE::FormID who = 0;
			float      until = 0.0f;
			bool       swapped = false;
		};
		std::map<std::pair<RE::FormID, RE::FormID>, WayOf> g_way;

		std::string g_who;
		struct Who
		{
			std::string was;
			explicit Who(RE::Actor* a_a) :
				was(g_who)
			{
				const char* n = a_a ? a_a->GetDisplayFullName() : nullptr;
				g_who = n && *n ? std::string(n) : (a_a ? fmt::format("{:08X}", a_a->GetFormID()) : std::string());
			}
			~Who() { g_who = was; }
			Who(const Who&) = delete;
			Who& operator=(const Who&) = delete;
		};

		void Log(const std::string& a_s)
		{
			if (!Config::Get().logCustomers) {
				return;
			}
			if (g_who.empty() || a_s.find(g_who) != std::string::npos) {
				spdlog::info("[customers] {}", a_s);
				return;
			}
			const auto lead = a_s.find_first_not_of(' ');
			const auto at = lead == std::string::npos ? a_s.size() : lead;
			spdlog::info("[customers] {}{}: {}", a_s.substr(0, at), g_who, a_s.substr(at));
		}

		RE::Actor* ActorOf(const Visitor& a_v) { return RE::TESForm::LookupByID<RE::Actor>(a_v.actor); }

		// ---- chatter: the game's own lines, in their own voices. One voice at a time in a shop (a few seconds
		// between), and nobody chattering on: a customer has a while between their own
		float g_chatClock = 0.0f;
		float g_lastChat = -99.0f;

		// One of the shops' own lines (Talk: the game's, in the speaker's voice), now and then: one voice at a time in a
		// shop, and (a customer's) not on and on. a_v: the customer saying it, if it's a customer
		bool ChatLine(RE::Actor* a_who, EspIds::ChatPool a_pool, float a_chance, Visitor* a_v = nullptr, bool a_important = false)
		{
			if (!a_who || !Config::Get().customerChatter || std::uniform_real_distribution<float>(0.0f, 1.0f)(g_rng) > a_chance) {
				return false;
			}
			if (!a_important && (g_chatClock - g_lastChat < 3.0f || (a_v && a_v->age - a_v->lastSaid < 12.0f))) {
				return false;
			}
			if (!Talk::Say(a_who, a_pool)) {
				return false;
			}
			g_lastChat = g_chatClock;
			if (a_v) {
				a_v->lastSaid = a_v->age;
			}
			return true;
		}

		// the hand's words: what's for sale here, by the shop
		EspIds::ChatPool ServePool(sim::ShopKind a_k)
		{
			using P = EspIds::ChatPool;
			switch (a_k) {
			case sim::ShopKind::Alchemy: return P::ServeAlchemy;
			case sim::ShopKind::Jewelry: return P::ServeJewelry;
			case sim::ShopKind::Clothing: return P::ServeClothing;
			case sim::ShopKind::Blacksmith: return P::ServeBlacksmith;
			case sim::ShopKind::Tavern: return P::ServeTavern;
			default: return P::ServeGeneral;
			}
		}
		float g_handSaid = -100.0f;  // (the hand's last word: not one after another, to everyone who comes in)


		// held where they are (their own AI would take them straight back out to whatever they were doing), or let go
		void Hold(RE::Actor* a_a, bool a_hold)
		{
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy || !a_a) {
				return;
			}
			const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, a_a);
			if (handle == policy->EmptyHandle()) {
				return;
			}
			// (not SetDontMove: it can stop the game walking them at all, and then they were only ever nudged along)
			if (a_hold) {
				HoldStill(a_a);
			}
		}

		bool WalkTo(Visitor& a_v, const sim::Vec2& a_p)
		{
			auto* actor = ActorOf(a_v);
			auto* marker = World::ByID(a_v.marker);
			if (!actor || !marker) {
				return false;
			}
			Hold(actor, false);  // (free to walk this leg; held again where it ends)
			// the do-nothing package lifted, or it overrides the walk too (they accepted it and stood there)
			if (auto* proc = actor->GetActorRuntimeData().currentProcess; proc && proc->currentPackage.package &&
																			proc->currentPackage.package->GetFormID() == 0x000654E2) {
				actor->EvaluatePackage(false, false);
			}
			World::MoveRef(marker, RE::NiPoint3(a_p.x, a_p.y, a_p.z + 4.0f), 0.0f);  // (on its floor: upstairs too)
			auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return false;
			}
			const auto handle = policy->GetHandleForObject(RE::Actor::FORMTYPE, actor);
			if (handle == policy->EmptyHandle()) {
				return false;
			}
			a_v.flag = std::make_shared<PathFlag>();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new PathDone(a_v.flag));
			// the speed is a share of their walking pace (the game's own PathToReference: 0x94BC80 -> 0x603660 puts it,
			// unchanged, as the path's wanted speed): 0 was asking them to walk at no speed at all, so they took the
			// walk and stood there. 1: their normal walking pace (0.5 was a slow amble)
			auto* args = RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(marker), 1.0f);
			const bool ok = vm->DispatchMethodCall2(handle, "Actor", "PathToReference", args, cb);  // (the VM packs the arguments)
			a_v.legAge = 0.0f;
			return ok;
		}

		sim::Vec2 V2(const RE::NiPoint3& a_p) { return { a_p.x, a_p.y, a_p.z }; }

		// A new walk, to somewhere new: what counts for one walk starts again (a walk to the counter had kept the last
		// walk's way round, so the first stop on it gave it up at once, and the next, and the next: one customer stood
		// going nowhere for minutes, every other queued behind her to pay)
		void NewWalk(Visitor& a_v)
		{
			a_v.leg = 0;
			a_v.legAge = 0.0f;
			a_v.flag.reset();
			a_v.reroutes = 0;
			a_v.slides = 0;
			a_v.retries = 0;
			a_v.jams = 0;
			a_v.blockedBy = 0;
			a_v.still = 0.0f;
			a_v.toldStuck = false;
			a_v.roundBlocker = 0;
			a_v.roundTries = 0;
		}

		// ---- keeping out of each other's way. While a customer's way is found, the floor round every other customer
		// (where they stand, and where they're walking to) is blocked for the moment: paths go round them, and nobody
		// picks a spot someone's on or making for. (Never round where the one finding their way stands: they start
		// there.) Put back exactly as it was after
		struct AvoidOthers
		{
			std::vector<std::tuple<int, int, std::uint32_t>> cells;
			AvoidOthers(const void* a_me, int a_shop, sim::Vec2 a_from);
			~AvoidOthers()
			{
				for (auto it = cells.rbegin(); it != cells.rend(); ++it) {
					g_grid.SetColumnState(std::get<0>(*it), std::get<1>(*it), std::get<2>(*it));
				}
			}
		};

		AvoidOthers::AvoidOthers(const void* a_me, int a_shop, sim::Vec2 a_from)
		{
			int        fx = 0, fy = 0;
			const bool haveFrom = g_grid.ToCell(a_from, fx, fy);
			for (const auto& o : g_visitors) {
				if (&o == a_me || o.shop != a_shop) {
					continue;
				}
				sim::Vec2 pts[2];
				int       n = 0;
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(o.actor)) {
					const auto p = a->GetPosition();
					pts[n++] = { p.x, p.y, p.z };
				}
				if (o.phase == Phase::Walking && !o.path.empty()) {
					pts[n++] = o.path.back();
				}
				for (int i = 0; i < n; ++i) {
					int x, y;
					if (!g_grid.ToCell(pts[i], x, y)) {
						continue;
					}
					for (int dy = -1; dy <= 1; ++dy) {
						for (int dx = -1; dx <= 1; ++dx) {
							const int cx = x + dx, cy = y + dy;
							if ((haveFrom && std::abs(cx - fx) <= 1 && std::abs(cy - fy) <= 1) || g_grid.Blocked(cx, cy)) {
								continue;
							}
							cells.emplace_back(cx, cy, g_grid.ColumnState(cx, cy));
							g_grid.SetBlocked(cx, cy, true);
						}
					}
				}
			}
		}

		// a way round the others (none that way: the plain way, through them)
		RE::NiPoint3 EntryPoint(const Shops::Shop& a_s);
		bool         IsCounter(const RE::TESObjectREFR* a_ref);

		// Something nobody can get past, found by someone stopped at it: off the floor plan for everyone. Never by the
		// door (the way in for everyone after), and never if it shuts anything off from the door (a crowd's jostle
		// taken for a wall, over and over, had sealed the door off: everyone after bought from the doorway and went)
		bool LearnBlock(const Shops::Shop& a_s, sim::Vec2 a_p)
		{
			const auto door = V2(EntryPoint(a_s));
			if (std::hypot(a_p.x - door.x, a_p.y - door.y) < 200.0f) {
				return false;
			}
			// (nor by a counter: its front is where everyone pays and waits, and one stopped by the line there took it
			// for a wall: the front shut off for everyone after, they went round to pay behind it)
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				if (r && IsCounter(r) && std::hypot(a_p.x - r->GetPosition().x, a_p.y - r->GetPosition().y) < 230.0f) {
					return false;
				}
			}
			const sim::WalkGrid before = g_grid;
			const int           was = g_grid.Reachable(door);
			g_grid.BlockAround(a_p, 1);
			const int now = g_grid.Reachable(door);
			if (now < was - 12) {
				g_grid = before;
				static sim::Vec2 told{ 1e9f, 1e9f, 0.0f };  // (once for a spot, not every frame someone stands there)
				if (std::hypot(a_p.x - told.x, a_p.y - told.y) < 24.0f) {
					return false;
				}
				told = a_p;
				Log(fmt::format("  (not taken off the floor plan at {:.0f},{:.0f}: {} of {} floor squares from the door would be cut off)", a_p.x, a_p.y,
					was - now, was));
				return false;
			}
			return true;
		}

		// Where this one got stuck on their way here before (stuckAt): off the floor plan for the moment, so the way
		// found goes round it (never where they stand)
		struct AvoidStuck
		{
			std::vector<std::tuple<int, int, std::uint32_t>> cells;
			AvoidStuck(const Visitor& a_v, sim::Vec2 a_from)
			{
				int        fx = 0, fy = 0;
				const bool haveFrom = g_grid.ToCell(a_from, fx, fy);
				for (const auto& p : a_v.stuckAt) {
					int x, y;
					if (!g_grid.ToCell(p, x, y)) {
						continue;
					}
					for (int dy = -1; dy <= 1; ++dy) {
						for (int dx = -1; dx <= 1; ++dx) {
							const int cx = x + dx, cy = y + dy;
							if ((haveFrom && std::abs(cx - fx) <= 1 && std::abs(cy - fy) <= 1) || g_grid.Blocked(cx, cy)) {
								continue;
							}
							cells.emplace_back(cx, cy, g_grid.ColumnState(cx, cy));
							g_grid.SetBlocked(cx, cy, true);
						}
					}
				}
			}
			~AvoidStuck()
			{
				for (auto it = cells.rbegin(); it != cells.rend(); ++it) {
					g_grid.SetColumnState(std::get<0>(*it), std::get<1>(*it), std::get<2>(*it));
				}
			}
			AvoidStuck(const AvoidStuck&) = delete;
			AvoidStuck& operator=(const AvoidStuck&) = delete;
		};

		// a way there round where they got stuck before (no other way: the plain way)
		std::vector<sim::Vec2> FindWay(const Visitor& a_v, sim::Vec2 a_from, sim::Vec2 a_to)
		{
			if (!a_v.stuckAt.empty()) {
				AvoidStuck avoid(a_v, a_from);
				auto       p = g_grid.FindPath(a_from, a_to);
				if (!p.empty()) {
					return p;
				}
			}
			return g_grid.FindPath(a_from, a_to);
		}

		std::vector<sim::Vec2> PathAround(const Visitor& a_v, sim::Vec2 a_from, sim::Vec2 a_to)
		{
			{
				AvoidOthers avoid(&a_v, a_v.shop, a_from);
				auto        p = FindWay(a_v, a_from, a_to);
				if (!p.empty()) {
					return p;
				}
			}
			return FindWay(a_v, a_from, a_to);
		}

		// how close a point comes to someone's way on from where they stand (the next 400 or so of it)
		float NearWay(const Visitor& a_v, sim::Vec2 a_from, sim::Vec2 a_p)
		{
			float     best = std::hypot(a_p.x - a_from.x, a_p.y - a_from.y), run = 0.0f;
			sim::Vec2 a = a_from;
			for (std::size_t i = a_v.leg; i < a_v.path.size() && run < 400.0f; ++i) {
				const sim::Vec2 b = a_v.path[i];
				const float     dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
				const float     t = l2 > 1.0f ? std::clamp(((a_p.x - a.x) * dx + (a_p.y - a.y) * dy) / l2, 0.0f, 1.0f) : 0.0f;
				best = (std::min)(best, std::hypot(a_p.x - (a.x + dx * t), a_p.y - (a.y + dy * t)));
				run += std::sqrt(l2);
				a = b;
			}
			return best;
		}

		// In a tight spot, two face to face: the one giving way steps aside, off the other's way, to a spot a few steps
		// off (back the way they came if there's nothing beside them), and waits there till the other's by, then on to
		// where they were going. Standing still where they were, they stood in the very gap the other had to go through
		// (the "way round" them went the long way, or through them all the same). Only when the other's way comes close
		// by them; only walking or looking round (never from a shelf they're at, nor the counter)
		bool Footprint(RE::TESObjectREFR* a_ref, sim::Vec2& a_c, float& a_hx, float& a_hy, float& a_yaw);
		bool IsFire(const RE::TESObjectREFR* a_ref);  // (below: a hearth's flames, embers, burn hazard)

		// In front of a counter: where the one paying stands and walks off from (out to 110 straight out from it, along
		// its length). Nobody waits or steps aside there: they had, and the one paying was boxed in behind them
		bool ByCounterFront(int a_shop, const sim::Vec2& a_p)
		{
			const auto* s = Shops::ById(a_shop);
			if (!s) {
				return false;
			}
			for (const auto id : s->furniture) {
				auto* r = World::ByID(id);
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (!r || !IsCounter(r) || !Footprint(r, c, hx, hy, yaw)) {
					continue;
				}
				// (in its own axes: along it, and out from it, front or back: both are kept clear, the hand's side too)
				const float dx = a_p.x - c.x, dy = a_p.y - c.y, sn = std::sin(yaw), cn = std::cos(yaw);
				const float lx = dx * cn - dy * sn, ly = dx * sn + dy * cn;
				if (std::fabs(lx) < hx + 20.0f && std::fabs(ly) < hy + 110.0f) {
					return true;
				}
			}
			return false;
		}

		bool StepAside(Visitor& a_y, const Visitor& a_goer)
		{
			auto* ya = ActorOf(a_y);
			auto* ga = ActorOf(a_goer);
			if (!ya || !ga || a_y.aside || a_goer.path.empty() || (a_y.phase != Phase::Walking && a_y.phase != Phase::Wandering)) {
				return false;
			}
			const auto      yp = ya->GetPosition(), gp = ga->GetPosition();
			const sim::Vec2 y = V2(yp), g = V2(gp);
			if (NearWay(a_goer, g, y) > 70.0f) {
				return false;  // (not in their way: standing still does)
			}
			// (where the goer's going is where they stand: at a shelf, still looking. They stay; the goer waits its turn.
			// Stepped aside, Vigdis was bumped off the shelf she was at by Katla, come to the same one)
			if (const auto& end = a_goer.path.back(); std::hypot(end.x - y.x, end.y - y.y) < 110.0f) {
				return false;
			}
			const float awayX = y.x - g.x, awayY = y.y - g.y, awayL = (std::max)(1.0f, std::hypot(awayX, awayY));
			std::vector<sim::Vec2> bestWay;
			float                  bestScore = 1e9f;
			{
				AvoidOthers avoid(&a_y, a_y.shop, y);
				for (const float r : { 60.0f, 90.0f, 130.0f, 180.0f }) {
					for (int k = 0; k < 12; ++k) {
						const float     ang = k * 3.14159265f / 6.0f;
						const sim::Vec2 want{ y.x + std::cos(ang) * r, y.y + std::sin(ang) * r, y.z };
						bool            ok = false;
						const auto      q = g_grid.NearestFree(want, ok, 1);
						if (!ok || std::fabs(q.z - y.z) > 60.0f || NearWay(a_goer, g, q) < 75.0f || ByCounterFront(a_y.shop, q)) {
							continue;
						}
						auto way = g_grid.FindPath(y, q);
						if (way.size() < 2) {
							continue;
						}
						float len = 0.0f;
						for (std::size_t i = 1; i < way.size(); ++i) {
							len += std::hypot(way[i].x - way[i - 1].x, way[i].y - way[i - 1].y);
						}
						if (len > 260.0f) {
							continue;
						}
						// (never nearer the other on the way there than where they stood: Jerulith's step aside, its end
						// off Katla's way, went past Katla to get there, and the two ran into each other again and again)
						const float startD = std::hypot(y.x - g.x, y.y - g.y);
						bool        pastThem = false;
						for (std::size_t i = 1; i < way.size() && !pastThem; ++i) {
							const float sx = way[i].x - way[i - 1].x, sy = way[i].y - way[i - 1].y, sl = std::hypot(sx, sy);
							for (float t = 0.0f; t <= sl; t += 12.0f) {
								const float px = way[i - 1].x + (sl > 0.0f ? sx / sl * t : 0.0f), py = way[i - 1].y + (sl > 0.0f ? sy / sl * t : 0.0f);
								if (std::hypot(px - g.x, py - g.y) < (std::min)(startD, 90.0f) - 8.0f) {
									pastThem = true;
									break;
								}
							}
						}
						if (pastThem) {
							continue;
						}
						// (shortest; toward the other only if nothing else: stepping into them is no step aside)
						const float toward = ((q.x - y.x) * -awayX + (q.y - y.y) * -awayY) / awayL;
						const float score = len + (toward > 0.0f ? 200.0f + toward : 0.0f);
						if (score < bestScore) {
							bestScore = score;
							bestWay = std::move(way);
						}
					}
					if (bestScore < 1e8f && bestScore < 200.0f) {
						break;  // (a near one, not toward them: no need to look further off)
					}
				}
			}
			if (bestWay.size() < 2) {
				return false;
			}
			a_y.aside = true;
			a_y.resumeWander = a_y.wander;
			a_y.wander = 0.0f;  // (their looking round, or their wait in line, put off till they're back: its end replans them)
			a_y.asideFrom = y;
			a_y.asideFor = a_goer.actor;
			a_y.asideWait = 0.0f;
			if (a_y.phase == Phase::Walking && !a_y.path.empty()) {
				a_y.resumeTo = a_y.path.back();
				a_y.resumeAfter = a_y.after;
			} else {
				a_y.resumeTo = y;  // (looking round: back to where they stood)
				a_y.resumeAfter = a_y.phase;
			}
			const auto& q = bestWay.back();
			Log(fmt::format("{}: steps aside for {}, to {:.0f},{:.0f} ({:.0f} off), till they're by", ya->GetDisplayFullName() ? ya->GetDisplayFullName() : "?",
				ga->GetDisplayFullName() ? ga->GetDisplayFullName() : "?", q.x, q.y, std::hypot(q.x - y.x, q.y - y.y)));
			a_y.path = std::move(bestWay);
			NewWalk(a_y);
			a_y.yieldFor = 0.0f;
			a_y.phase = Phase::Walking;
			a_y.after = a_y.resumeAfter;  // (kept, should the step aside be cut short)
			return true;
		}


		// a piece of furniture's footprint on the grid: its bounds' centre, half sizes and facing
		bool Footprint(RE::TESObjectREFR* a_ref, sim::Vec2& a_c, float& a_hx, float& a_hy, float& a_yaw)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			const auto& bd = base->boundData;
			const float sc = a_ref->GetScale();
			const float cx = (bd.boundMin.x + bd.boundMax.x) * 0.5f * sc, cy = (bd.boundMin.y + bd.boundMax.y) * 0.5f * sc;
			a_hx = (bd.boundMax.x - bd.boundMin.x) * 0.5f * sc;
			a_hy = (bd.boundMax.y - bd.boundMin.y) * 0.5f * sc;
			a_yaw = a_ref->GetAngleZ();
			const float s = std::sin(a_yaw), c = std::cos(a_yaw);
			const auto  p = a_ref->GetPosition();
			a_c = { p.x + cx * c + cy * s, p.y - cx * s + cy * c, p.z };
			return true;
		}

		// Shops whose floor above is never the customers' (their hands go up): the Blacksmith's, the Alchemy's
		bool GroundFloorOnly(sim::ShopKind a_k) { return a_k == sim::ShopKind::Blacksmith || a_k == sim::ShopKind::Alchemy; }

		// a piece's catalog entry (what it's for: a shelf, decor, a light), or null
		const EspIds::CatalogEntry* CatalogEntryOf(const RE::TESObjectREFR* a_ref)
		{
			const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return nullptr;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					return &e;
				}
			}
			return nullptr;
		}

		// a crate (by its catalog name, or its model's): never looked into, whatever's in it (customers had gone to look
		// into one standing in a passage, walked into it, and stuck there, the rest stuck behind them)
		bool IsCrate(const RE::TESObjectREFR* a_ref)
		{
			if (const auto* e = a_ref ? CatalogEntryOf(a_ref) : nullptr; e && std::string_view(e->name).find("Crate") != std::string_view::npos) {
				return true;
			}
			const auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			const auto* model = base ? base->As<RE::TESModel>() : nullptr;
			std::string m = model && model->GetModel() ? model->GetModel() : "";
			std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return m.find("crate") != std::string::npos;
		}

		// somewhere customers go to look: what's put out by hand (on its furniture); a display case, a barrel, a chest or
		// a sack with something in it (its Shop Chest never: Stock leaves it out); never a crate
		bool LookedAt(const Shops::Stack& a_st)
		{
			if (a_st.good) {
				return true;
			}
			const auto* r = a_st.shelf ? World::ByID(a_st.shelf) : nullptr;
			return r && !IsCrate(r);
		}

		// The floor a piece is on: by its bottom, not its origin. A rack hung on the wall downstairs has its origin up
		// near the floor above; by that it was taken for upstairs, and customers went up the stairs to stand over it.
		// Its bottom under 200 over the ground floor: the ground floor's (no floor above is that low)
		float PieceFloorZ(const RE::TESObjectREFR* a_ref)
		{
			auto*       base = a_ref ? a_ref->GetBaseObject() : nullptr;
			const float z = a_ref ? a_ref->GetPosition().z : 0.0f;
			if (!base) {
				return z;
			}
			const float bottom = z + static_cast<float>(base->boundData.boundMin.z) * a_ref->GetScale();
			return bottom - g_floorZ < 200.0f ? g_floorZ : (std::min)(z, bottom);
		}

		// Which side of a piece is its back, in its own axes (0 +Y, 1 +X, 2 -X, 3 -Y), as WalkGrid::BrowseSpot takes
		// it: the side its model starts right at its origin (a shelf's, a case's back edge), as Placement hangs it on a
		// wall; -1 if none is
		int BackOf(const RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return -1;
			}
			const auto& bd = base->boundData;
			const float at[4] = { std::fabs(static_cast<float>(bd.boundMax.y)), std::fabs(static_cast<float>(bd.boundMax.x)),
				std::fabs(static_cast<float>(bd.boundMin.x)), std::fabs(static_cast<float>(bd.boundMin.y)) };
			int best = 0;
			for (int k = 1; k < 4; ++k) {
				if (at[k] < at[best]) {
					best = k;
				}
			}
			// (only when it's plainly at the edge, and the piece is deeper than that: a piece centred on its origin has none)
			const float depth = (best == 0 || best == 3) ? float(bd.boundMax.y - bd.boundMin.y) : float(bd.boundMax.x - bd.boundMin.x);
			return at[best] <= 3.0f && depth > 12.0f ? best : -1;
		}

		// which side of a piece a point is on, in its own axes (0 +Y, 1 +X, 2 -X, 3 -Y); -1 if no footprint
		int SideOf(RE::TESObjectREFR* a_piece, const RE::NiPoint3& a_p)
		{
			sim::Vec2 cc;
			float     hx, hy, yaw;
			if (!Footprint(a_piece, cc, hx, hy, yaw)) {
				return -1;
			}
			const float s = std::sin(yaw), co = std::cos(yaw);
			const float dx = a_p.x - cc.x, dy = a_p.y - cc.y;
			const float px = dx * co - dy * s, py = dx * s + dy * co;
			// (by how far out past each half its size: a hand stood behind a long counter near one end had been taken
			// for at its end, and customers sent round to pay at its side, by her)
			return std::fabs(py) / (std::max)(hy, 1.0f) >= std::fabs(px) / (std::max)(hx, 1.0f) ? (py > 0.0f ? 0 : 3) : (px > 0.0f ? 1 : 2);
		}
		int Opposite(int a_side) { return a_side == 0 ? 3 : a_side == 3 ? 0 : a_side == 1 ? 2 : a_side == 2 ? 1 : -1; }
		// the way a body stands facing a piece from that side: toward it, square on
		float FacingFrom(float a_yaw, int a_side)
		{
			const float lx[4] = { 0.0f, 1.0f, -1.0f, 0.0f };
			const float ly[4] = { 1.0f, 0.0f, 0.0f, -1.0f };
			const float s = std::sin(a_yaw), c = std::cos(a_yaw);
			const float ox = lx[a_side] * c + ly[a_side] * s, oy = -lx[a_side] * s + ly[a_side] * c;  // (out from it)
			return std::atan2(-ox, -oy);  // (the game's heading: 0 north (+Y), turning to +X)
		}

		// a piece nobody walks into: a light (hung, on a wall, on a table), a rug, a wall hanging
		bool WalkedUnder(const RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			if (base->Is(RE::FormType::Light)) {
				return true;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					const std::string_view sub = e.sub ? e.sub : "";
					// (a lamp post or a fire pit is in the Lighting group but stands in the way)
					return sub == "Rugs" || sub == "Wall Hangers" || sub == "Banners" || sub == "Mounted Heads" || sub == "Shop Signs" ||
					       (e.cat == EspIds::Cat::Light && sub != "Street Lamps" && sub != "Fires");
				}
			}
			return false;
		}

		// stairs you've put down: walked on, their treads are floor (not a piece's top)
		bool WalkedOn(const RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					return e.sub && std::string_view(e.sub) == "Stairs";
				}
			}
			return false;
		}

		bool IsCounter(const RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && e.cat == EspIds::Cat::Counter && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					return true;
				}
			}
			return false;
		}

		RE::NiPoint3 EntryPoint(const Shops::Shop& a_s)
		{
			if (const auto* f = Shops::Forms(a_s.kind)) {
				if (auto* e = World::ByID(World::Ours(f->entry))) {
					return e->GetPosition();
				}
			}
			return a_s.pos;
		}

		// ---- the walk grid, drawn into the log (north at the top): the ground floor, and what's above it (stairs, the
		// upper floor). D the door, C a counter, S a shelf or other piece; o free and reached from the door, . free but
		// not reached, # something in the way, = no room to stand (something low over it), + beside a wall or
		// something in the way, ~ off the room's navmesh, blank no floor. Above: a letter for the height (a 20 units up, b 40...), capital if
		// it's reached from the door, lower case if not
		void LogMap(const Shops::Shop& a_s, float a_floorZ, const sim::Vec2& a_from)
		{
			if (!Config::Get().logCustomers) {
				return;
			}
			const auto mask = g_grid.ReachMask(a_from);
			const int  w = g_grid.Width(), h = g_grid.Height(), K = sim::WalkGrid::kLevels;
			std::vector<std::string> ground(h, std::string(w, ' ')), above(h, std::string(w, ' ')), heights(h, std::string(w, ' '));
			{
				// the stairs, step by step (floors 30 to 230 over the ground floor): each square's height, and whether it's
				// free and reached, or why not (where a way up stops, there it shows)
				std::string steps;
				int         n = 0;
				for (int y = 0; y < h && n < 120; ++y) {
					for (int x = 0; x < w && n < 120; ++x) {
						for (int k = 0; k < K; ++k) {
							float z = 0.0f;
							bool  free = false;
							if (!g_grid.FloorAt(x, y, k, z, free) || z < a_floorZ + 30.0f || z > a_floorZ + 230.0f) {
								continue;
							}
							const auto wp = g_grid.ToWorld(x, y);
							const bool reached = mask[static_cast<std::size_t>((y * w + x) * K + k)] != 0;
							steps += fmt::format(" {:.0f},{:.0f} at {:.0f} {};", wp.x, wp.y, z,
								free ? (reached ? "free, reached" : "free, NOT reached") : sim::WalkGrid::WhyWord(g_grid.Why(x, y, k)));
							++n;
						}
					}
				}
				if (n) {
					Log(fmt::format("  the stairs' squares ({}{}):{}", n, n >= 120 ? ", the first 120" : "", steps));
				}
			}
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					for (int k = 0; k < K; ++k) {
						float z = 0.0f;
						bool  free = false;
						if (!g_grid.FloorAt(x, y, k, z, free)) {
							continue;
						}
						const bool reached = mask[static_cast<std::size_t>((y * w + x) * K + k)] != 0;
						const int  row = h - 1 - y;  // (north at the top)
						const int  why = g_grid.Why(x, y, k);
						if (z > a_floorZ + 30.0f) {
							// heights: the lowest floor above the ground floor (a stair's steps show as a run of letters)
							const int band = std::clamp(static_cast<int>(std::lround((z - a_floorZ) / 20.0f)), 1, 26);
							char&     hc = heights[row][x];
							if (hc == ' ' || hc > static_cast<char>('a' + band - 1)) {
								hc = static_cast<char>('a' + band - 1);
							}
						}
						if (std::fabs(z - a_floorZ) <= 30.0f) {
							ground[row][x] = !free ? (why == 2 ? '+' : why == 3 ? '=' : why == 4 ? '~' : '#') : reached ? 'o' : '.';
						} else if (z > a_floorZ) {
							const int band = std::clamp(static_cast<int>(std::lround((z - a_floorZ) / 20.0f)), 1, 26);
							const char c = static_cast<char>((reached ? 'A' : 'a') + band - 1);
							char&      at = above[row][x];
							if (!free) {
								at = at == ' ' ? (why == 2 ? '+' : why == 3 ? '=' : why == 4 ? '~' : '#') : at;
							} else if (at == ' ' || at == '#' || (reached && std::islower(static_cast<unsigned char>(at)))) {
								at = c;
							}
						}
					}
				}
			}
			auto mark = [&](const RE::NiPoint3& a_p, char a_c) {
				int x, y;
				if (g_grid.ToCell({ a_p.x, a_p.y, a_p.z }, x, y)) {
					auto& rows = std::fabs(a_p.z - a_floorZ) <= 60.0f ? ground : above;
					rows[h - 1 - y][x] = a_c;
				}
			};
			for (const auto id : a_s.furniture) {
				if (auto* r = World::ByID(id); r && !WalkedUnder(r)) {
					mark(r->GetPosition(), IsCounter(r) ? 'C' : 'S');
				}
			}
			mark(EntryPoint(a_s), 'D');
			Log("  the ground floor:");
			for (const auto& row : ground) {
				Log("  |" + row + "|");
			}
			Log("  above it (stairs, the floor upstairs):");
			for (const auto& row : above) {
				Log("  |" + row + "|");
			}
			Log("  the height of the lowest floor above the ground floor (a 20 up, b 40, ... l 240):");
			for (const auto& row : heights) {
				Log("  |" + row + "|");
			}
			// Where the floor reached from the door stops short of free floor beside it (the foot or head of a stair, a
			// step up): each such pair, nearest in height first, and the heights. A stair whose floors never joined
			// showed only as letters in lower case, with nothing to say why
			struct Miss
			{
				float dz;
				int   x, y, nx, ny;
				float z, nz;
			};
			std::vector<Miss> miss;
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					for (int k = 0; k < K; ++k) {
						float z = 0.0f;
						bool  free = false;
						if (!g_grid.FloorAt(x, y, k, z, free) || !free || mask[static_cast<std::size_t>((y * w + x) * K + k)]) {
							continue;
						}
						const int nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
						for (const auto& d : nb) {
							const int nx = x + d[0], ny = y + d[1];
							if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
								continue;
							}
							for (int kk = 0; kk < K; ++kk) {
								float nz = 0.0f;
								bool  nfree = false;
								if (g_grid.FloorAt(nx, ny, kk, nz, nfree) && nfree && mask[static_cast<std::size_t>((ny * w + nx) * K + kk)]) {
									miss.push_back({ std::fabs(z - nz), x, y, nx, ny, z, nz });
								}
							}
						}
					}
				}
			}
			std::sort(miss.begin(), miss.end(), [](const Miss& a, const Miss& b) { return a.dz < b.dz; });
			std::string out;
			for (std::size_t i = 0; i < miss.size() && i < 8; ++i) {
				const auto a = g_grid.ToWorld(miss[i].x, miss[i].y), b = g_grid.ToWorld(miss[i].nx, miss[i].ny);
				out += fmt::format(" {:.0f},{:.0f} at {:.0f} (not reached) beside {:.0f},{:.0f} at {:.0f}: {:.0f} apart;", a.x, a.y, miss[i].z, b.x, b.y,
					miss[i].nz, miss[i].dz);
			}
			Log(miss.empty() ? std::string("  every free floor beside the door's is reached from it") :
			                   fmt::format("  free floor not reached from the door, beside floor that is (a step up or down of more than {:.0f} isn't taken):{}",
								   sim::WalkGrid::kStep, out));
		}

		// ---- the room's navmesh, cut round the furniture (sim/NavCut): the game's own pathing (which walks customers,
		// the hands, anyone) goes right up to a piece and round it, never into it. The floor under each piece's footprint,
		// a body's half wider, comes out of the navmesh; the triangles round it are split at its edge. Before each cut
		// the navmesh is put back as the game loaded it (kept the first time it's seen), so cuts never pile up; the
		// navmesh's arrays get room enough then that a cut never moves them under the game. All of it under the game's
		// own locks on its navmeshes.

		struct NavOriginal
		{
			const void*                             tris = nullptr;  // (the arrays' storage: another is the navmesh loaded fresh)
			const void*                             verts = nullptr;
			std::uint32_t                           nTris = 0, nVerts = 0;
			std::uint32_t                           cutTris = 0, cutVerts = 0;  // (sizes with our cut in)
			std::vector<RE::BSNavmeshTriangle>      triangles;
			std::vector<std::vector<std::uint16_t>> grid;
		};
		std::unordered_map<RE::FormID, NavOriginal> g_navOrig;
		RE::FormID                                  g_navCell = 0;  // (the room whose navmesh is cut)
		std::unordered_map<RE::FormID, std::vector<std::uint8_t>> g_navReached;  // (each triangle: reached from the door by its joins, as last checked)

		bool InTri(const RE::NiPoint3& a_p, const RE::NiPoint3& a, const RE::NiPoint3& b, const RE::NiPoint3& c)
		{
			auto s = [](const RE::NiPoint3& p, const RE::NiPoint3& u, const RE::NiPoint3& v) {
				return (p.x - v.x) * (u.y - v.y) - (u.x - v.x) * (p.y - v.y);
			};
			const float d1 = s(a_p, a, b), d2 = s(a_p, b, c), d3 = s(a_p, c, a);
			return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
		}

		using NavFlag = RE::BSNavmeshTriangle::TriangleFlag;
		std::uint16_t RawFlags(const RE::BSNavmeshTriangle& a_t)
		{
			std::uint16_t f;
			std::memcpy(&f, &a_t.triangleFlags, sizeof(f));
			return f;
		}
		void SetRawFlags(RE::BSNavmeshTriangle& a_t, std::uint16_t a_f) { std::memcpy(&a_t.triangleFlags, &a_f, sizeof(a_f)); }

		// Something solid right in front of them (rays at shin, waist and chest height toward where they're going, a
		// little past the spot they'd take off the plan), not a person: what a stop has to show before it's taken off the
		// floor plan for everyone. Stopped with nothing there (the game's pathing balking in a narrow way, a jostle) is
		// no wall: a narrow way between two pillars had been pinched shut a spot at a time, everyone sent round
		bool SolidAhead(RE::Actor* a_a, const sim::Vec2& a_to)
		{
			const auto  pos = a_a->GetPosition();
			float       dx = a_to.x - pos.x, dy = a_to.y - pos.y;
			const float len = std::sqrt(dx * dx + dy * dy);
			if (len < 1.0f) {
				return false;
			}
			dx /= len, dy /= len;
			for (const float h : { 25.0f, 60.0f, 100.0f }) {
				World::Hit         hit;
				const RE::NiPoint3 from(pos.x + dx * 15.0f, pos.y + dy * 15.0f, pos.z + h);
				const RE::NiPoint3 to(pos.x + dx * 90.0f, pos.y + dy * 90.0f, pos.z + h);
				if (World::Ray(from, to, hit, a_a) && !(hit.ref && hit.ref->As<RE::Actor>())) {
					return true;
				}
			}
			return false;
		}

		// For the log: the room's navmesh triangle a point is on (a live one)
		// For the log, someone stuck: what's in front of them toward where they're going (rays at shin, waist and chest
		// height, up to 1.5 m or there), and who's standing close (anyone within 1.5 m: people jam in a narrow way)
		std::string InTheWay(RE::Actor* a_a, const RE::NiPoint3& a_to)
		{
			if (!a_a) {
				return {};
			}
			const auto pos = a_a->GetPosition();
			float      dx = a_to.x - pos.x, dy = a_to.y - pos.y;
			const float len = std::sqrt(dx * dx + dy * dy);
			std::string out;
			if (len > 1.0f) {
				dx /= len, dy /= len;
				const float reach = (std::min)(len, 100.0f);
				for (const float h : { 25.0f, 60.0f, 100.0f }) {
					World::Hit hit;
					const RE::NiPoint3 from(pos.x + dx * 15.0f, pos.y + dy * 15.0f, pos.z + h);
					const RE::NiPoint3 to(pos.x + dx * (15.0f + reach), pos.y + dy * (15.0f + reach), pos.z + h);
					out += fmt::format(" at {:.0f} up: ", h);
					if (!World::Ray(from, to, hit, a_a)) {
						out += "clear;";
						continue;
					}
					const float d = std::hypot(hit.point.x - pos.x, hit.point.y - pos.y);
					if (hit.ref) {
						const char* n = hit.ref->GetDisplayFullName();
						auto*       b = hit.ref->GetBaseObject();
						out += fmt::format("{} {:08X}{}{} {:.0f} off;", hit.ref->As<RE::Actor>() ? "person" : "thing", hit.ref->GetFormID(),
							n && *n ? fmt::format(" ({})", n) : std::string(), b ? fmt::format(" base {:08X}", b->GetFormID()) : std::string(), d);
					} else {
						out += fmt::format("the room ({}) {:.0f} off;", hit.object && hit.object->name.c_str() && *hit.object->name.c_str() ? hit.object->name.c_str() : "no name", d);
					}
				}
			}
			std::string closeBy;
			if (auto* pl = RE::ProcessLists::GetSingleton()) {
				for (auto& hd : pl->highActorHandles) {
					auto  ptr = hd.get();
					auto* o = ptr.get();
					if (!o || o == a_a || o->GetParentCell() != a_a->GetParentCell()) {
						continue;
					}
					const auto  op = o->GetPosition();
					const float d = std::hypot(op.x - pos.x, op.y - pos.y);
					if (d < 150.0f && std::fabs(op.z - pos.z) < 80.0f) {
						const char* n = o->GetDisplayFullName();
						closeBy += fmt::format(" {} {:.0f} off{};", n && *n ? n : "?", d, IsCustomer(o) ? " (a customer)" : o->IsPlayerRef() ? " (you)" : "");
					}
				}
			}
			return fmt::format("ahead:{} close by:{}", out, closeBy.empty() ? " nobody" : closeBy);
		}

		// A spot the game's own way goes to: on its navmesh, or it refuses the walk (upstairs our floor plan isn't
		// checked against the navmesh, and spots by the walls there were off it: "couldn't walk them", again and again,
		// people stood stuck on the stair). On a triangle there, on that floor: kept; else the middle of the nearest one
		// within a_max on that floor; none: false
		bool OntoNavmesh(sim::Vec2& a_p, float a_max)
		{
			auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(g_navCell);
			auto* arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return true;  // (nothing to go by: as it was)
			}
			const RE::NiPoint3 p(a_p.x, a_p.y, a_p.z);
			float              best = a_max * a_max;
			bool               found = false;
			sim::Vec2          to = a_p;
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto& vs = nm->vertices;
				for (std::uint32_t i = 0; i < nm->triangles.size(); ++i) {
					const auto& t = nm->triangles[i];
					if (t.vertices[0] >= vs.size() || t.vertices[1] >= vs.size() || t.vertices[2] >= vs.size() || (RawFlags(t) & sim::kNavDeleted)) {
						continue;
					}
					const auto &a = vs[t.vertices[0]].location, &b = vs[t.vertices[1]].location, &c = vs[t.vertices[2]].location;
					const float mz = (a.z + b.z + c.z) / 3.0f;
					if (std::fabs(mz - a_p.z) > 60.0f) {
						continue;
					}
					if (InTri(p, a, b, c)) {
						return true;
					}
					const float mx = (a.x + b.x + c.x) / 3.0f, my = (a.y + b.y + c.y) / 3.0f;
					const float d = (mx - a_p.x) * (mx - a_p.x) + (my - a_p.y) * (my - a_p.y);
					if (d < best) {
						best = d;
						to = { mx, my, mz };
						found = true;
					}
				}
			}
			if (found) {
				a_p = to;
			}
			return found;
		}

		// Somewhere to stand the game can walk them to: on a triangle of the room's navmesh reached from the door by its
		// joins, and joined on two sides or more (not a sliver along a wall). The game couldn't walk them onto the cut's
		// triangles that weren't (the Alchemy's back room, upstairs at the General Goods): they stood stuck, and went.
		// Moved to the nearest such within a_max; false if none
		bool OntoWalkable(sim::Vec2& a_p, float a_max)
		{
			auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(g_navCell);
			auto* arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr || g_navReached.empty()) {
				return true;  // (nothing to go by: as it was)
			}
			const RE::NiPoint3 p(a_p.x, a_p.y, a_p.z);
			float              best = a_max * a_max;
			bool               found = false;
			sim::Vec2          to = a_p;
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto  r = g_navReached.find(nm->GetFormID());
				const auto& vs = nm->vertices;
				for (std::uint32_t i = 0; i < nm->triangles.size(); ++i) {
					const auto&         t = nm->triangles[i];
					const std::uint16_t fl = RawFlags(t);
					if (t.vertices[0] >= vs.size() || t.vertices[1] >= vs.size() || t.vertices[2] >= vs.size() || (fl & sim::kNavDeleted)) {
						continue;
					}
					if (r == g_navReached.end() || i >= r->second.size() || !r->second[i]) {
						continue;  // (not reached from the door)
					}
					int joined = 0;
					for (int k = 0; k < 3; ++k) {
						joined += ((fl & (1 << k)) || t.triangles[k] != sim::kNavNone) ? 1 : 0;
					}
					if (joined < 2) {
						continue;
					}
					const auto &a = vs[t.vertices[0]].location, &b = vs[t.vertices[1]].location, &c = vs[t.vertices[2]].location;
					const float mz = (a.z + b.z + c.z) / 3.0f;
					if (std::fabs(mz - a_p.z) > 60.0f) {
						continue;
					}
					if (InTri(p, a, b, c)) {
						return true;
					}
					const float mx = (a.x + b.x + c.x) / 3.0f, my = (a.y + b.y + c.y) / 3.0f;
					const float d = (mx - a_p.x) * (mx - a_p.x) + (my - a_p.y) * (my - a_p.y);
					if (d < best) {
						best = d;
						to = { mx, my, mz };
						found = true;
					}
				}
			}
			if (found) {
				a_p = to;
			}
			return found;
		}

		std::string NavAt(const RE::NiPoint3& a_p)
		{
			auto* cell = RE::TESForm::LookupByID<RE::TESObjectCELL>(g_navCell);
			auto* arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return "no navmesh";
			}
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto& vs = nm->vertices;
				const auto  it = g_navOrig.find(nm->GetFormID());
				for (std::uint32_t i = 0; i < nm->triangles.size(); ++i) {
					const auto& t = nm->triangles[i];
					if (t.vertices[0] >= vs.size() || t.vertices[1] >= vs.size() || t.vertices[2] >= vs.size() || (RawFlags(t) & sim::kNavDeleted)) {
						continue;
					}
					const auto &a = vs[t.vertices[0]].location, &b = vs[t.vertices[1]].location, &c = vs[t.vertices[2]].location;
					if (std::fabs((a.z + b.z + c.z) / 3.0f - a_p.z) > 80.0f || !InTri(a_p, a, b, c)) {
						continue;
					}
					int links = 0;
					for (int k = 0; k < 3; ++k) {
						links += t.triangles[k] != 0xFFFF ? 1 : 0;
					}
					const bool added = it != g_navOrig.end() && i >= it->second.nTris;
					const auto r = g_navReached.find(nm->GetFormID());
					const char* from = r == g_navReached.end() || i >= r->second.size() ? "" : r->second[i] ? ", reached from the door" : ", NOT reached from the door";
					return fmt::format("navmesh {:08X} triangle {} ({}, {} of 3 sides joined{})", nm->GetFormID(), i, added ? "one of the cut's" : "the game's",
						links, from);
				}
			}
			return "off the navmesh";
		}

		// The navmesh as the game loaded it: kept the first time (and room made in its arrays), put back after
		bool NavPutBack(RE::BSNavmesh* a_nm, NavOriginal& a_o)
		{
			auto&      tris = a_nm->triangles;
			auto&      vs = a_nm->vertices;
			auto&      grid = a_nm->meshGrid.gridData;
			const bool ours = a_o.tris && tris.data() == a_o.tris && vs.data() == a_o.verts &&
			                  (tris.size() == a_o.nTris || tris.size() == a_o.cutTris) && (vs.size() == a_o.nVerts || vs.size() == a_o.cutVerts) &&
			                  a_o.grid.size() == grid.size();
			if (!ours) {
				// (first seen, or loaded fresh since: as the game has it, uncut. Room for a cut's worth more)
				a_o = NavOriginal{};
				tris.reserve(tris.size() + 6000);
				vs.reserve(vs.size() + 4000);
				a_o.grid.resize(grid.size());
				for (std::uint32_t c = 0; c < grid.size(); ++c) {
					auto& cellList = grid[c];
					a_o.grid[c].assign(cellList.begin(), cellList.end());
					cellList.reserve(cellList.size() * 4 + 48);
				}
				a_o.tris = tris.data();
				a_o.verts = vs.data();
				a_o.nTris = a_o.cutTris = tris.size();
				a_o.nVerts = a_o.cutVerts = vs.size();
				a_o.triangles.assign(tris.begin(), tris.end());
				return true;
			}
			if (tris.size() == a_o.nTris && a_o.cutTris == a_o.nTris) {
				return true;  // (not cut)
			}
			tris.resize(a_o.nTris);
			for (std::uint32_t i = 0; i < a_o.nTris; ++i) {
				tris[i] = a_o.triangles[i];
			}
			vs.resize(a_o.nVerts);
			for (std::uint32_t c = 0; c < grid.size(); ++c) {
				auto& cellList = grid[c];
				cellList.clear();
				for (const auto t : a_o.grid[c]) {
					cellList.push_back(t);
				}
			}
			a_o.cutTris = a_o.nTris;
			a_o.cutVerts = a_o.nVerts;
			return true;
		}

		std::vector<std::uint8_t> g_navFill;  // (the walk grid's squares the navmesh was filled out over: on it now)

		// The squares of open floor the room's navmesh doesn't cover, to fill it out over. The navmesh came with the room
		// it was made for: in another building its holes (where that room's walls and furniture stood) are open floor,
		// where the game walks nobody. Open floor: the ground floor free in the walk grid, or under a piece the cut takes
		// out again (so the cut, not the squares, sets how near people go); a square off from anything else (a wall),
		// the way the game's navmeshes keep; only what joins the navmesh
		sim::NavFillArea FillArea(const Shops::Shop& a_s, const std::vector<sim::NavBox>& a_boxes, const std::vector<sim::NavVert>& a_verts,
			const std::vector<sim::NavTri>& a_tris)
		{
			sim::NavFillArea a;
			const int        w = g_grid.Width(), h = g_grid.Height();
			const float      cs = g_grid.Cell();
			const auto       c0 = g_grid.ToWorld(0, 0);
			a.ox = c0.x - cs * 0.5f;
			a.oy = c0.y - cs * 0.5f;
			a.cell = cs;
			a.w = w;
			a.h = h;
			const std::size_t n = static_cast<std::size_t>(w) * h;
			a.fill.assign(n, 0);
			a.z.assign(n, g_floorZ);
			std::vector<std::uint8_t> open(n, 0), on(n, 0), floor(n, 0);
			auto at = [&](int x, int y) { return static_cast<std::size_t>(y) * w + x; };
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					const auto p = g_grid.ToWorld(x, y);
					for (int k = 0; k < sim::WalkGrid::kLevels; ++k) {
						float z;
						bool  free;
						if (!g_grid.FloorAt(x, y, k, z, free) || std::fabs(z - g_floorZ) > 40.0f) {
							continue;
						}
						floor[at(x, y)] = 1;
						a.z[at(x, y)] = z;
						bool under = false;
						for (const auto& b : a_boxes) {
							const float sn = std::sin(b.yaw), cn = std::cos(b.yaw), dx = p.x - b.cx, dy = p.y - b.cy;
							under = under || (std::fabs(dx * cn - dy * sn) < b.hx && std::fabs(dx * sn + dy * cn) < b.hy);
						}
						open[at(x, y)] = free || under;
						break;
					}
					// under a piece and no floor seen there at all (a shelf solid to the ground: the rays stop on it): the
					// floor's still there, the cut takes it out again. Left a hole, the squares beside it weren't filled
					// either, and a shelf's front, a body's width of floor off the navmesh, couldn't be walked to
					if (!floor[at(x, y)]) {
						for (const auto& b : a_boxes) {
							const float sn = std::sin(b.yaw), cn = std::cos(b.yaw), dx = p.x - b.cx, dy = p.y - b.cy;
							if (std::fabs(dx * cn - dy * sn) < b.hx && std::fabs(dx * sn + dy * cn) < b.hy) {
								open[at(x, y)] = 1;
								break;
							}
						}
					}
				}
			}
			for (const auto& t : a_tris) {
				if (t.flags & sim::kNavDeleted) {
					continue;
				}
				const auto &A = a_verts[t.v[0]], &B = a_verts[t.v[1]], &C = a_verts[t.v[2]];
				if (std::fabs((A.z + B.z + C.z) / 3.0f - g_floorZ) > 40.0f) {
					continue;
				}
				const int x0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ A.x, B.x, C.x }) - a.ox) / cs)));
				const int x1 = (std::min)(w - 1, static_cast<int>(std::floor(((std::max)({ A.x, B.x, C.x }) - a.ox) / cs)));
				const int y0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ A.y, B.y, C.y }) - a.oy) / cs)));
				const int y1 = (std::min)(h - 1, static_cast<int>(std::floor(((std::max)({ A.y, B.y, C.y }) - a.oy) / cs)));
				for (int y = y0; y <= y1; ++y) {
					for (int x = x0; x <= x1; ++x) {
						const auto p = g_grid.ToWorld(x, y);
						if (InTri(RE::NiPoint3(p.x, p.y, 0.0f), RE::NiPoint3(A.x, A.y, 0.0f), RE::NiPoint3(B.x, B.y, 0.0f), RE::NiPoint3(C.x, C.y, 0.0f))) {
							on[at(x, y)] = 1;
						}
					}
				}
			}
			// Open floor off the navmesh only if it's got to from the navmesh with nothing in the way: square to square,
			// a clear line at a knee's and a chest's height. Rays from above find the floor inside a pillar (in at its top
			// far up, out again under it: room enough over the floor by that), and it was filled: the navmesh ran through
			// the pillar by the door, and the game walked people into it. Our own pieces and people don't count as in
			// the way (the cut takes the furniture out; people move)
			auto clearLine = [&](int x0, int y0, int x1, int y1) {
				const auto p0 = g_grid.ToWorld(x0, y0), p1 = g_grid.ToWorld(x1, y1);
				for (const float up : { 45.0f, 100.0f }) {
					World::Hit hit;
					const RE::NiPoint3 from(p0.x, p0.y, a.z[at(x0, y0)] + up), to(p1.x, p1.y, a.z[at(x1, y1)] + up);
					if (!World::Ray(from, to, hit, nullptr)) {
						continue;
					}
					auto* r = hit.ref;
					const bool ours = r && (r->As<RE::Actor>() || Goods::IsGood(r) ||
											   std::find(a_s.furniture.begin(), a_s.furniture.end(), r->GetFormID()) != a_s.furniture.end());
					if (!ours) {
						return false;
					}
				}
				return true;
			};
			std::vector<std::uint8_t> got(n, 0);
			{
				std::vector<int> walk;
				const int        nb4[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
				for (int y = 0; y < h; ++y) {
					for (int x = 0; x < w; ++x) {
						if (!open[at(x, y)] || on[at(x, y)]) {
							continue;
						}
						for (const auto& d : nb4) {
							const int xx = x + d[0], yy = y + d[1];
							if (xx >= 0 && yy >= 0 && xx < w && yy < h && on[at(xx, yy)] && floor[at(xx, yy)] && clearLine(xx, yy, x, y)) {
								got[at(x, y)] = 1;
								walk.push_back(static_cast<int>(at(x, y)));
								break;
							}
						}
					}
				}
				while (!walk.empty()) {
					const int c = walk.back();
					walk.pop_back();
					const int x = c % w, y = c / w;
					for (const auto& d : nb4) {
						const int xx = x + d[0], yy = y + d[1];
						if (xx >= 0 && yy >= 0 && xx < w && yy < h && open[at(xx, yy)] && !on[at(xx, yy)] && !got[at(xx, yy)] && clearLine(x, y, xx, yy)) {
							got[at(xx, yy)] = 1;
							walk.push_back(static_cast<int>(at(xx, yy)));
						}
					}
				}
				int solid = 0;
				for (std::size_t i = 0; i < n; ++i) {
					if (open[i] && !on[i] && !got[i]) {
						open[i] = 0;  // (inside something, or behind it: not open floor)
						++solid;
					}
				}
				Log(fmt::format("  the room's floor: {} square(s) off the navmesh with no clear way to them from it (inside a pillar, behind a wall): "
								"not open floor",
					solid));
			}
			// off the navmesh, open, nothing but open floor or navmesh round it
			std::vector<std::uint8_t> f(n, 0);
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					if (!open[at(x, y)] || on[at(x, y)]) {
						continue;
					}
					bool clear = true;
					for (int dy = -1; dy <= 1 && clear; ++dy) {
						for (int dx = -1; dx <= 1 && clear; ++dx) {
							const int xx = x + dx, yy = y + dy;
							clear = xx >= 0 && yy >= 0 && xx < w && yy < h && (open[at(xx, yy)] || on[at(xx, yy)]);
						}
					}
					f[at(x, y)] = clear ? 1 : 0;
				}
			}
			// only what joins the navmesh (a stretch beyond a wall, say, left)
			std::vector<std::uint8_t> keep(n, 0);
			std::vector<int>          todo;
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					if (!f[at(x, y)]) {
						continue;
					}
					const int nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
					for (const auto& d : nb) {
						const int xx = x + d[0], yy = y + d[1];
						if (xx >= 0 && yy >= 0 && xx < w && yy < h && on[at(xx, yy)] && floor[at(xx, yy)] && !keep[at(x, y)]) {
							keep[at(x, y)] = 1;
							todo.push_back(static_cast<int>(at(x, y)));
						}
					}
				}
			}
			while (!todo.empty()) {
				const int c = todo.back();
				todo.pop_back();
				const int x = c % w, y = c / w;
				const int nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
				for (const auto& d : nb) {
					const int xx = x + d[0], yy = y + d[1];
					if (xx >= 0 && yy >= 0 && xx < w && yy < h && f[at(xx, yy)] && !keep[at(xx, yy)]) {
						keep[at(xx, yy)] = 1;
						todo.push_back(static_cast<int>(at(xx, yy)));
					}
				}
			}
			g_navFill = keep;
			// (the other way: navmesh where the rays found no floor, or something standing that isn't the furniture: a
			// wall, a pillar the room keeps. The game's own navmesh for this very room: a few along its walls, no more)
			int over = 0, total = 0;
			for (std::size_t i = 0; i < n; ++i) {
				total += on[i];
				over += on[i] && (!floor[i] || !open[i]) ? 1 : 0;
			}
			int filled = 0;
			for (const auto q : keep) {
				filled += q;
			}
			Log(fmt::format("  the room's floor and its navmesh: {} square(s) on the navmesh, {} of them where the rays found a wall, no floor or no "
							"room (its edges); {} square(s) of open floor off it, to fill",
				total, over, filled));
			// the squares filled, and those on the navmesh beside them (the part of each off its edge: up to it exactly)
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					bool fill = keep[at(x, y)];
					for (int dy = -1; dy <= 1 && !fill && on[at(x, y)] && floor[at(x, y)]; ++dy) {
						for (int dx = -1; dx <= 1 && !fill; ++dx) {
							const int xx = x + dx, yy = y + dy;
							fill = xx >= 0 && yy >= 0 && xx < w && yy < h && keep[at(xx, yy)];
						}
					}
					a.fill[at(x, y)] = fill ? 1 : 0;
				}
			}
			return a;
		}

		void DumpNavmesh(RE::FormID a_id, const std::vector<sim::NavVert>& a_v, const std::vector<sim::NavTri>& a_t, const std::vector<std::uint16_t>& a_doors,
			const sim::NavFillArea& a_area)
		{
			auto dir = SKSE::log::log_directory();
			if (!dir) {
				return;
			}
			std::ofstream f(*dir / fmt::format("Hearthshop-navmesh-{:08X}.txt", a_id));
			if (!f) {
				return;
			}
			f << a_v.size() << ' ' << a_t.size() << ' ' << a_doors.size() << '\n';
			for (const auto& q : a_v) {
				f << fmt::format("{:.4f} {:.4f} {:.4f}\n", q.x, q.y, q.z);
			}
			for (const auto& t : a_t) {
				f << t.v[0] << ' ' << t.v[1] << ' ' << t.v[2] << ' ' << t.n[0] << ' ' << t.n[1] << ' ' << t.n[2] << ' ' << t.flags << ' ' << t.cover << '\n';
			}
			for (const auto d : a_doors) {
				f << d << '\n';
			}
			f << fmt::format("area {:.4f} {:.4f} {:.4f} {} {}\n", a_area.ox, a_area.oy, a_area.cell, a_area.w, a_area.h);
			for (int y = 0; y < a_area.h; ++y) {
				for (int x = 0; x < a_area.w; ++x) {
					f << (a_area.fill[static_cast<std::size_t>(y) * a_area.w + x] ? '1' : '0');
				}
				f << '\n';
			}
			for (std::size_t i = 0; i < a_area.z.size(); ++i) {
				f << fmt::format("{:.1f}{}", a_area.z[i], (i + 1) % static_cast<std::size_t>(a_area.w) ? ' ' : '\n');
			}
		}

		bool CutsRound(RE::TESObjectREFR* r)
		{
			return r && !r->IsDisabled() && !r->As<RE::Actor>() && !WalkedUnder(r) && !WalkedOn(r) && !IsCounter(r) &&
			       !(r->GetBaseObject() && r->GetBaseObject()->Is(RE::FormType::Furniture));
		}

		// The room's navmesh as it is for this layout: as the game loaded it, filled out over the open floor it doesn't
		// cover, cut round the furniture. Made again from the original every time. Needs the walk grid's rays (the floor)
		// The cut navmesh into the game's: the new corners and triangles added, the game's own changed (joins, deleted),
		// the grid's squares given the new ones over them. Returns how many new triangles lie beyond its grid's bounds
		int WriteNavmesh(RE::BSNavmesh* nm, NavOriginal& o, const std::vector<sim::NavVert>& verts, const std::vector<sim::NavTri>& tris)
		{
			// in: the new corners and triangles, the game's own changed (joins, deleted), the grid's squares given
			// the new ones over them (by their bounds: a square listing one more triangle only costs the game a test)
			for (std::size_t i = o.nVerts; i < verts.size(); ++i) {
				RE::BSNavmeshVertex nv{};
				nv.location = RE::NiPoint3(verts[i].x, verts[i].y, verts[i].z);
				nm->vertices.push_back(nv);
			}
			for (std::size_t i = 0; i < tris.size(); ++i) {
				const auto& t = tris[i];
				if (i < o.nTris) {
					auto& g = nm->triangles[i];
					for (int k = 0; k < 3; ++k) {
						g.triangles[k] = t.n[k];
					}
					SetRawFlags(g, t.flags);
					continue;
				}
				RE::BSNavmeshTriangle nt{};
				for (int k = 0; k < 3; ++k) {
					nt.vertices[k] = t.v[k];
					nt.triangles[k] = t.n[k];
				}
				SetRawFlags(nt, t.flags);
				std::memset(&nt.traversalFlags, 0, sizeof(nt.traversalFlags));
				nm->triangles.push_back(nt);
			}
			auto&     mg = nm->meshGrid;
			auto&     grid = mg.gridData;
			const int gs = static_cast<int>(mg.gridSize);
			int       outside = 0;
			for (std::uint32_t c = 0; c < grid.size(); ++c) {
				auto&                      cellList = grid[c];
				std::vector<std::uint16_t> now;
				for (const auto t : cellList) {
					if (t < tris.size() && !(tris[t].flags & sim::kNavDeleted)) {
						now.push_back(t);
					}
				}
				cellList.clear();
				for (const auto t : now) {
					cellList.push_back(t);
				}
			}
			if (gs > 0 && grid.size() == static_cast<std::size_t>(gs) * gs && mg.columnSectionLen > 0.0f && mg.rowSectionLen > 0.0f) {
				for (std::size_t i = o.nTris; i < tris.size(); ++i) {
					const auto& t = tris[i];
					if (t.flags & sim::kNavDeleted) {
						continue;
					}
					const auto &A = verts[t.v[0]], &B = verts[t.v[1]], &C = verts[t.v[2]];
					const float minx = (std::min)({ A.x, B.x, C.x }), maxx = (std::max)({ A.x, B.x, C.x });
					const float miny = (std::min)({ A.y, B.y, C.y }), maxy = (std::max)({ A.y, B.y, C.y });
					if (minx < mg.gridBoundsMin.x || miny < mg.gridBoundsMin.y || maxx > mg.gridBoundsMax.x || maxy > mg.gridBoundsMax.y) {
						++outside;
					}
					const int c0 = std::clamp(static_cast<int>(std::floor((minx - 1.0f - mg.gridBoundsMin.x) / mg.columnSectionLen)), 0, gs - 1);
					const int c1 = std::clamp(static_cast<int>(std::floor((maxx + 1.0f - mg.gridBoundsMin.x) / mg.columnSectionLen)), 0, gs - 1);
					const int r0 = std::clamp(static_cast<int>(std::floor((miny - 1.0f - mg.gridBoundsMin.y) / mg.rowSectionLen)), 0, gs - 1);
					const int r1 = std::clamp(static_cast<int>(std::floor((maxy + 1.0f - mg.gridBoundsMin.y) / mg.rowSectionLen)), 0, gs - 1);
					for (int rr = r0; rr <= r1; ++rr) {
						for (int cc = c0; cc <= c1; ++cc) {
							grid[static_cast<std::size_t>(rr) * gs + cc].push_back(static_cast<std::uint16_t>(i));
						}
					}
				}
			}
			o.cutTris = nm->triangles.size();
			o.cutVerts = nm->vertices.size();
			return outside;
		}

		void CutNavmesh(const Shops::Shop& a_s, const std::vector<RE::TESObjectREFR*>& a_pieces)
		{
			g_navFill.clear();
			const auto* f = Shops::Forms(a_s.kind);
			auto*       cell = f ? RE::TESForm::LookupByID<RE::TESObjectCELL>(World::Ours(f->cell)) : nullptr;
			auto*       arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return;
			}
			g_navCell = cell->GetFormID();
			// each piece's footprint on its floor. Not rugs, hangings, lamps, stairs (walked on or under); not what people
			// sit or sleep on or work at, nor the counter (stood at right up close, the hand behind it, customers before
			// it: the floor there kept, or the game won't walk them to it); not a mannequin
			std::vector<sim::NavBox> boxes;
			// (nor a table with a chair or bench by it: the way into a seat is from its front, under the table's edge.
			// Cut round the table, the game couldn't walk anyone into the tavern's chairs: they stood by them, and went)
			std::vector<RE::TESObjectREFR*> seats;
			for (auto* r : a_pieces) {
				if (const auto* e = r && !r->IsDisabled() ? CatalogEntryOf(r) : nullptr; e && e->cat == EspIds::Cat::Seat) {
					seats.push_back(r);
				}
			}
			for (auto* r : a_pieces) {
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (!CutsRound(r) || !Footprint(r, c, hx, hy, yaw)) {
					continue;
				}
				if (const auto* e = CatalogEntryOf(r); e && e->cat == EspIds::Cat::Table &&
					std::any_of(seats.begin(), seats.end(), [&](RE::TESObjectREFR* s) {
						return std::hypot(s->GetPosition().x - c.x, s->GetPosition().y - c.y) < (std::max)(hx, hy) + 110.0f &&
						       std::fabs(s->GetPosition().z - r->GetPosition().z) < 60.0f;
					})) {
					continue;
				}
				const float bottom = r->GetPosition().z + r->GetBaseObject()->boundData.boundMin.z * r->GetScale();
				boxes.push_back({ c.x, c.y, hx, hy, yaw, bottom - 40.0f, bottom + 60.0f });
			}
			// and the room's fires, as on the floor plan (BlockFires): off our grid alone, the game's own pathing still
			// took the straight way over the hearth between one of our spots and the next, through the flames (the
			// Clothier's pit). Its flames and embers have no collision, and the navmesh ran over them
			int fires = 0;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (IsFire(a_ref) && Footprint(a_ref, c, hx, hy, yaw)) {
					const float z = a_ref->GetPosition().z;
					boxes.push_back({ c.x, c.y, (std::max)(hx, 24.0f) + 20.0f, (std::max)(hy, 24.0f) + 20.0f, yaw, z - 120.0f, z + 80.0f });
					++fires;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			if (fires) {
				Log(fmt::format("  navmesh: cut round {} fire(s) as well", fires));
			}
			// (the game's navmesh locks: its navmeshes' list, and their publishing, as anything that swaps them takes)
			REL::Relocation<RE::BSReadWriteLock*> publication{ RELOCATION_ID(515948, 402045) };
			REL::Relocation<RE::BSReadWriteLock*> listing{ RELOCATION_ID(515945, 402042) };
			RE::BSWriteLockGuard                  pg(*publication.get());
			RE::BSReadLockGuard                   lg(*listing.get());
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto id = nm->GetFormID();
				if (nm->obstacles.size() || (nm->triangleToObstacleMap && !nm->triangleToObstacleMap->empty())) {
					// (the game's own cuts, round something it moves about: not cut over them, their triangles named by
					// number. Tried again a few seconds on, they're often gone (put down, settled): left uncut the whole
					// visit, customers were walked into the furniture, a table upstairs, by the game's own way)
					++g_navCutTries;
					g_navCutRetry = g_navCutTries <= 12 ? 10.0f : 0.0f;
					// What the game's cutting round: each obstacle's thing, by its collision body (BSNavmeshObstacleData:
					// its rigid body at 0x18, its box at 0x64 and 0x70; not in this CommonLib's headers). Each is put out of
					// the game a moment (its obstacle goes with it, the game's own way), the navmesh cut a second on, and
					// it's back: settled again, the game cuts round it once more, over ours
					std::string             what;
					std::vector<const void*> seen;
					if (nm->triangleToObstacleMap) {
						for (const auto& e : *nm->triangleToObstacleMap) {
							const auto* raw = reinterpret_cast<const std::byte*>(e.second.get());
							if (!raw || std::find(seen.begin(), seen.end(), raw) != seen.end()) {
								continue;
							}
							seen.push_back(raw);
							auto*       body = *reinterpret_cast<RE::bhkRigidBody* const*>(raw + 0x18);
							const auto& lo = *reinterpret_cast<const RE::NiPoint3*>(raw + 0x64);
							const auto& hi = *reinterpret_cast<const RE::NiPoint3*>(raw + 0x70);
							auto*       hk = body ? static_cast<RE::hkpWorldObject*>(body->referencedObject.get()) : nullptr;
							auto*       who = hk ? RE::TESHavokUtilities::FindCollidableRef(hk->collidable) : nullptr;
							auto*       wb = who ? who->GetBaseObject() : nullptr;
							const bool  outable = who && !who->As<RE::Actor>() && !who->IsDisabled();
							what += who ? fmt::format(" {} ({:08X}, base {:08X}) at {:.0f},{:.0f},{:.0f}{};",
											  wb && wb->GetName() && *wb->GetName() ? std::string(wb->GetName()) : std::string("?"), who->GetFormID(),
											  wb ? wb->GetFormID() : 0, who->GetPosition().x, who->GetPosition().y, who->GetPosition().z,
											  outable ? std::string(": put out of the game a moment") : std::string())
							                : fmt::format(" something not tied to anything, over {:.0f},{:.0f} to {:.0f},{:.0f};", lo.x, lo.y, hi.x, hi.y);
							if (outable) {
								const auto gid = who->GetFormID();
								if (std::find(g_navOut.begin(), g_navOut.end(), gid) == g_navOut.end()) {
									g_navOut.push_back(gid);
								}
								SKSE::GetTaskInterface()->AddTask([gid] {
									if (auto* r = World::ByID(gid)) {
										r->Disable();
									}
								});
								g_navCutRetry = 1.0f;
							}
						}
					}
					if (!g_navOut.empty() && g_navCutTries <= 12) {
						g_navCutRetry = 1.0f;  // (something put out: its obstacle gone in a moment; tried again in a second, not 10)
					}
					Log(fmt::format("  navmesh {:08X}: what the game's cutting round:{}", id, what.empty() ? " (none found)" : what));
					Log(fmt::format("  navmesh {:08X}: the game's own cuts in it ({} obstacle(s), {} triangle(s) under them): left as it is{}", id,
						nm->obstacles.size(), nm->triangleToObstacleMap ? nm->triangleToObstacleMap->size() : 0,
						g_navCutRetry > 0.0f ? fmt::format("; tried again in 10 s ({} of 12)", g_navCutTries) : std::string("; no more tries this visit")));
					continue;
				}
				g_navCutTries = 0;
				g_navCutRetry = 0.0f;
				for (const auto gid : g_navOut) {
					SKSE::GetTaskInterface()->AddTask([gid] {
						if (auto* r = World::ByID(gid)) {
							r->Enable(false);  // (back, after the cut: the game cuts round it again, over ours)
						}
					});
				}
				if (!g_navOut.empty()) {
					Log(fmt::format("  navmesh {:08X}: {} thing(s) put out a moment for the cut: back", id, g_navOut.size()));
				}
				g_navOut.clear();
				auto& o = g_navOrig[id];
				if (!NavPutBack(nm, o)) {
					continue;
				}
				// the original, plainly
				std::vector<sim::NavVert> verts;
				verts.reserve(o.nVerts);
				for (std::uint32_t i = 0; i < o.nVerts; ++i) {
					const auto& p = nm->vertices[i].location;
					verts.push_back({ p.x, p.y, p.z });
				}
				std::vector<sim::NavTri> tris(o.nTris);
				for (std::uint32_t i = 0; i < o.nTris; ++i) {
					const auto& t = o.triangles[i];
					for (int k = 0; k < 3; ++k) {
						tris[i].v[k] = t.vertices[k];
						tris[i].n[k] = t.triangles[k];
					}
					tris[i].flags = RawFlags(t);
				}
				std::vector<std::uint16_t> doorTris;
				for (const auto& d : nm->doorPortals) {
					doorTris.push_back(d.owningTriangleIndex);
				}
				for (const auto& d : nm->closedDoors) {
					doorTris.push_back(d.triangleIndex);
				}
				// the navmesh as the game has it, and the floor to fill, written out (the tests' own format, then the
				// squares): a room's navmesh can be gone over without the game (tests/data)
				const auto origVerts = verts;
				const auto origTris = tris;
				// its own triangles lying over each other, unjoined, mended first
				if (const auto ov = sim::FixOverlaps(verts, tris, doorTris); !ov.ok) {
					Log(fmt::format("  navmesh {:08X}: triangles over each other not mended ({})", id, ov.why));
				} else if (ov.found) {
					Log(fmt::format("  navmesh {:08X}: {} pair(s) of its triangles lying over each other, unjoined (the first at {:.0f},{:.0f}): {} taken out "
									"and the floor filled in again round the rest ({} triangle(s)){}",
						id, ov.found, ov.atX, ov.atY, ov.removed, ov.added, ov.left ? fmt::format("; {} pair(s) left (a door's, or linked)", ov.left) : std::string()));
				}
				// filled out over the open floor
				const auto area = FillArea(a_s, boxes, verts, tris);
				DumpNavmesh(id, origVerts, origTris, doorTris, area);
				int        squares = 0;
				for (const auto q : g_navFill) {
					squares += q;
				}
				if (squares) {
					const auto fr = sim::FillNavmesh(verts, tris, doorTris, area);
					if (fr.ok) {
						Log(fmt::format("  navmesh {:08X}: filled out over {} square(s) of open floor it didn't cover: {:.1f} m2 in {} piece(s), {} triangle(s) "
										"added, {} of its own made again with the new corners{}{}",
							id, squares, fr.area / 4900.0f, fr.pieces, fr.added, fr.remade,
							fr.dropped ? fmt::format(", {} sliver(s) left out", fr.dropped) : std::string(),
							fr.unjoined ? fmt::format(", {} of its own left as they were (slivers)", fr.unjoined) : std::string()));
					} else {
						Log(fmt::format("  navmesh {:08X}: not filled out ({}): {} square(s) of open floor off it", id, fr.why, squares));
						g_navFill.clear();
					}
				} else {
					Log(fmt::format("  navmesh {:08X}: covers all the open floor", id));
				}
				// cut round the furniture
				sim::NavCutResult r;
				if (!boxes.empty()) {
					r = sim::CutNavmesh(verts, tris, doorTris, boxes, Config::Get().furnitureGap);  // (round each piece: how near they walk to it)
					if (!r.ok) {
						Log(fmt::format("  navmesh {:08X}: not cut ({})", id, r.why));
					} else {
						verts.insert(verts.end(), r.newVerts.begin(), r.newVerts.end());
						for (const auto d : r.deleted) {
							tris[d].flags |= sim::kNavDeleted;
							tris[d].n[0] = tris[d].n[1] = tris[d].n[2] = sim::kNavNone;
						}
						for (const auto& [u, nb] : r.relinked) {
							for (int k = 0; k < 3; ++k) {
								tris[u].n[k] = nb[k];
							}
						}
						tris.insert(tris.end(), r.newTris.begin(), r.newTris.end());
						Log(fmt::format("  navmesh {:08X}: cut round {} of {} piece(s){}{}: {} triangle(s) taken out, {} put in, {:.1f} m2 of floor out", id,
							r.boxesCut, boxes.size(),
							r.boxesSkipped ? fmt::format(", {} over a door's triangle left out", r.boxesSkipped) : std::string(),
							r.boxesFailed ? fmt::format(", {} that wouldn't cut clean left out ({})", r.boxesFailed, r.firstWhy) : std::string(), r.deleted.size(),
							r.newTris.size(), r.areaCut / 4900.0f));
					}
				}
				// seams: sides side by side on the floor, unjoined (a wall nobody sees: people stutter at it, sent round)
				auto wr = sim::WeldNavmesh(verts, tris, doorTris);
				// and anything that came to lie over another in all that (a piece's corner put on the far corner of a
				// sliver of the room's own a hair wide): mended as the room's own were, joined again
				if (const auto ov2 = sim::FixOverlaps(verts, tris, doorTris); ov2.ok && ov2.removed) {
					const auto wr2 = sim::WeldNavmesh(verts, tris, doorTris);
					Log(fmt::format("  navmesh {:08X}: {} pair(s) lying over each other after filling and cutting (the first at {:.0f},{:.0f}): {} taken out and "
									"filled in again",
						id, ov2.found, ov2.atX, ov2.atY, ov2.removed));
					wr.joined += wr2.joined, wr.split += wr2.split, wr.wedges += wr2.wedges, wr.open = wr2.open, wr.openAt = wr2.openAt;
				}
				if (wr.joined || wr.open || wr.split || wr.wedges) {
					std::string at;
					for (const auto& q : wr.openAt) {
						at += fmt::format(" {:.0f},{:.0f} ({:.0f} long);", q.x, q.y, q.len);
					}
					Log(fmt::format("  navmesh {:08X}: {} seam(s) joined ({} triangle(s) split where a corner met a side partway or across a crack, {} crack(s) "
									"filled in){}",
						id, wr.joined, wr.split, wr.wedges,
						wr.open ? fmt::format("; {} left that don't meet corner to corner:{}", wr.open, at) : std::string()));
				}
				if (tris.size() == o.nTris && verts.size() == o.nVerts && !wr.joined) {
					Log(fmt::format("  navmesh {:08X}: as the game made it ({} triangles)", id, o.nTris));
					continue;
				}
				if (verts.size() > nm->vertices.capacity() || tris.size() > nm->triangles.capacity() || tris.size() > 0x7FF0) {
					Log(fmt::format("  navmesh {:08X}: left as the game made it (more than the room made for it: {} triangles)", id, tris.size()));
					g_navFill.clear();
					continue;
				}
				const int outside = WriteNavmesh(nm, o, verts, tris);
				Log(fmt::format("  navmesh {:08X}: now {} triangles ({} as the game made it), {} corners{}", id, tris.size(), o.nTris, verts.size(),
					outside ? fmt::format("; {} new triangle(s) beyond its grid's bounds", outside) : std::string()));
			}
		}

		// ---- outside: each shop's building cut out of the town's navmesh. Put down in the street, a building stood on
		// the navmesh the town was made with: the game walked people (townsfolk, the hand going home, followers) into its
		// walls and through them. The floor under it, and a little round it, comes out, the way the room's is cut round
		// its furniture, under the game's same locks, put back as the game loaded it before each cut. Only what lies
		// wholly in the building's own cell's navmesh changes: a triangle with a link to the next cell's is never touched
		// (that part of a building over a cell's edge is left as it was), nor the triangles of a door. Nothing's saved:
		// cut again each time the cell's loaded, and when the building's moved
		std::unordered_map<RE::FormID, NavOriginal> g_navOrigOut;
		struct OutsideCut
		{
			const void*   tris = nullptr;  // (the navmesh's storage, and its size with our cut in: another, and it's to cut)
			std::size_t   size = 0;
			std::uint64_t key = 0;         // (the buildings' places: moved, and it's to cut again)
		};
		std::unordered_map<RE::FormID, OutsideCut> g_outsideCut;

		void CutOutside(float a_dt)
		{
			static float s_in = 0.0f;
			if ((s_in -= a_dt) > 0.0f) {
				return;
			}
			s_in = 2.0f;
			Perf::Timed t("the shops' footprints cut from the navmesh outside (every 2 s)");
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* here = player ? player->GetParentCell() : nullptr;
			auto* ws = player ? player->GetWorldspace() : nullptr;
			if (!here || !here->IsExteriorCell() || !ws || Placement::Active()) {
				return;
			}
			// each loaded cell with a shop's building in it: the buildings' footprints
			std::unordered_map<RE::TESObjectCELL*, std::vector<sim::NavBox>> boxes;
			std::unordered_map<RE::TESObjectCELL*, std::uint64_t>            keys;
			for (const auto& s : Shops::All()) {
				if (!s.building || s.worldspace != ws->GetFormID() || s.packed) {
					continue;
				}
				auto* b = World::ByID(s.building);
				auto* home = b ? b->GetParentCell() : nullptr;
				if (!b || b->IsDisabled() || !home || !home->IsAttached() || !b->Is3DLoaded()) {
					continue;
				}
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (!Footprint(b, c, hx, hy, yaw)) {
					continue;
				}
				const float z = b->GetPosition().z;
				// every cell it stands over (a building on a cell's edge stood half on the next cell's navmesh, which was
				// never cut: people walked into that half), by its corners and its middle
				std::set<RE::TESObjectCELL*> over{ home };
				if (auto* tes = RE::TES::GetSingleton()) {
					const float sn = std::sin(yaw), cs = std::cos(yaw);
					for (const auto& [ux, uy] : { std::pair{ 0.0f, 0.0f }, { 1.0f, 1.0f }, { 1.0f, -1.0f }, { -1.0f, 1.0f }, { -1.0f, -1.0f } }) {
						const float lx = ux * (hx + 40.0f), ly = uy * (hy + 40.0f);
						const RE::NiPoint3 p(c.x + lx * cs + ly * sn, c.y - lx * sn + ly * cs, z);
						if (auto* cell = tes->GetCell(p); cell && cell->IsAttached() && cell->IsExteriorCell()) {
							over.insert(cell);
						}
					}
				}
				for (auto* cell : over) {
					boxes[cell].push_back({ c.x, c.y, hx, hy, yaw, z - 300.0f, z + 400.0f });
					auto& k = keys[cell];
					k = k * 1000003u + static_cast<std::uint64_t>(static_cast<std::int64_t>(c.x)) * 31u + static_cast<std::uint64_t>(static_cast<std::int64_t>(c.y)) * 17u +
					    static_cast<std::uint64_t>(static_cast<std::int64_t>(yaw * 1000.0f));
				}
			}
			if (boxes.empty()) {
				return;
			}
			REL::Relocation<RE::BSReadWriteLock*> publication{ RELOCATION_ID(515948, 402045) };
			REL::Relocation<RE::BSReadWriteLock*> listing{ RELOCATION_ID(515945, 402042) };
			RE::BSWriteLockGuard                  pg(*publication.get());
			RE::BSReadLockGuard                   lg(*listing.get());
			for (auto& [cell, bx] : boxes) {
				auto* arr = cell->GetRuntimeData().navMeshes;
				if (!arr || arr->navMeshes.empty()) {
					static std::set<RE::FormID> s_said;
					if (s_said.insert(cell->GetFormID()).second) {
						spdlog::info("Outside: cell {:08X} has no navmesh loaded: nothing to cut round the shop there", cell->GetFormID());
					}
					continue;
				}
				for (auto& sp : arr->navMeshes) {
					auto* nm = sp.get();
					if (!nm) {
						continue;
					}
					const auto id = nm->GetFormID();
					auto&      done = g_outsideCut[id];
					if (done.tris == nm->triangles.data() && done.size == nm->triangles.size() && done.key == keys[cell]) {
						continue;  // (cut, as it is)
					}
					if (nm->obstacles.size() || (nm->triangleToObstacleMap && !nm->triangleToObstacleMap->empty())) {
						// (the game's own cuts in it, round something it moves about: left as it is, as the room's are)
						done = { nm->triangles.data(), nm->triangles.size(), keys[cell] };
						spdlog::info("Outside: navmesh {:08X} has the game's own cuts in it: not cut round the shop", id);
						continue;
					}
					auto& o = g_navOrigOut[id];
					if (!NavPutBack(nm, o)) {
						done = { nm->triangles.data(), nm->triangles.size(), keys[cell] };
						spdlog::info("Outside: navmesh {:08X} couldn't be put back as the game made it: not cut round the shop", id);
						continue;
					}
					std::vector<sim::NavVert> verts;
					verts.reserve(o.nVerts);
					for (std::uint32_t i = 0; i < o.nVerts; ++i) {
						const auto& p = nm->vertices[i].location;
						verts.push_back({ p.x, p.y, p.z });
					}
					std::vector<sim::NavTri> tris(o.nTris);
					for (std::uint32_t i = 0; i < o.nTris; ++i) {
						const auto& t = o.triangles[i];
						for (int k = 0; k < 3; ++k) {
							tris[i].v[k] = t.vertices[k];
							tris[i].n[k] = t.triangles[k];
						}
						tris[i].flags = RawFlags(t);
					}
					std::vector<std::uint16_t> doorTris;
					for (const auto& d : nm->doorPortals) {
						doorTris.push_back(d.owningTriangleIndex);
					}
					for (const auto& d : nm->closedDoors) {
						doorTris.push_back(d.triangleIndex);
					}
					auto r = sim::CutNavmesh(verts, tris, doorTris, bx, 20.0f);
					bool whole = false;
					if (!r.ok || (r.deleted.empty() && (r.boxesSkipped > 0 || r.boxesFailed > 0))) {
						// (the clean cut couldn't be made: over a cell's edge (its links to the next cell's navmesh), or a
						// door's triangle. The guards walked through the Clothier's wall. The triangles under it taken
						// out whole instead, all but those)
						const auto why = r.ok ? fmt::format("{} box(es) over a door's or the next cell's triangles", r.boxesSkipped + r.boxesFailed) : r.why;
						r = sim::DropUnder(verts, tris, doorTris, bx, 20.0f);
						whole = true;
						spdlog::info("Outside: navmesh {:08X}: no clean cut round the shop ({}): {} triangle(s) under it taken out whole", id, why, r.deleted.size());
					}
					if (!r.ok || r.deleted.empty()) {
						done = { nm->triangles.data(), nm->triangles.size(), keys[cell] };
						spdlog::info("Outside: navmesh {:08X}: nothing of it under the shop's building{}", id, r.ok ? "" : fmt::format(" ({})", r.why));
						continue;
					}
					verts.insert(verts.end(), r.newVerts.begin(), r.newVerts.end());
					for (const auto d : r.deleted) {
						tris[d].flags |= sim::kNavDeleted;
						tris[d].n[0] = tris[d].n[1] = tris[d].n[2] = sim::kNavNone;
					}
					for (const auto& [u, nb] : r.relinked) {
						for (int k = 0; k < 3; ++k) {
							tris[u].n[k] = nb[k];
						}
					}
					tris.insert(tris.end(), r.newTris.begin(), r.newTris.end());
					if (verts.size() > nm->vertices.capacity() || tris.size() > nm->triangles.capacity() || tris.size() > 0x7FF0) {
						done = { nm->triangles.data(), nm->triangles.size(), keys[cell] };
						spdlog::info("Outside: navmesh {:08X} left as the game made it (more than there's room for: {} triangles)", id, tris.size());
						continue;
					}
					WriteNavmesh(nm, o, verts, tris);
					done = { nm->triangles.data(), nm->triangles.size(), keys[cell] };
					spdlog::info("Outside: navmesh {:08X} cut round {} shop building(s){}{}{}: {} triangle(s) out, {} in, {:.1f} m2", id, r.boxesCut, whole ? " (whole triangles)" : "",
						r.boxesSkipped ? fmt::format(", {} over a door's or the next cell's triangles left out", r.boxesSkipped) : std::string(),
						r.boxesFailed ? fmt::format(", {} that wouldn't cut clean left out ({})", r.boxesFailed, r.firstWhy) : std::string(), r.deleted.size(),
						r.newTris.size(), r.areaCut / 4900.0f);
				}
			}
		}

		std::unordered_map<RE::FormID, std::uint32_t> g_navFirst;  // (each navmesh's triangles when first seen this session)

		// The navmesh as the game walks it, against the floor plan. From the door's triangle, every triangle the game can
		// walk anyone to (by its joins, and its links into the room's other navmeshes): a free square of the floor plan on
		// a triangle it can't reach is off the plan (anyone sent there stood at a wall nobody could see, again and again,
		// the game refusing the walk). And the seams left: a side with no join and another triangle right past it, which
		// the game walks nobody across (they stopped at it, stuttered, and went round): off the plan along it, so our
		// way and the game's are the same way. All in the log, with where
		void CheckNavmesh(const Shops::Shop& a_s, RE::TESObjectCELL* a_cell)
		{
			auto* arr = a_cell ? a_cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return;
			}
			using NM = std::remove_pointer_t<decltype(arr->navMeshes[0].get())>;
			std::vector<NM*> ms;
			for (auto& sp : arr->navMeshes) {
				if (auto* nm = sp.get()) {
					ms.push_back(nm);
				}
			}
			if (ms.empty()) {
				return;
			}
			auto live = [&](std::size_t m, std::uint32_t t) {
				const auto& tr = ms[m]->triangles;
				if (t >= tr.size()) {
					return false;
				}
				const auto&       T = tr[t];
				const std::size_t nv = ms[m]->vertices.size();
				return T.vertices[0] < nv && T.vertices[1] < nv && T.vertices[2] < nv && !(RawFlags(T) & sim::kNavDeleted);
			};
			auto V = [&](std::size_t m, std::uint32_t t, int k) -> const RE::NiPoint3& { return ms[m]->vertices[ms[m]->triangles[t].vertices[k % 3]].location; };
			const int   w = g_grid.Width(), h = g_grid.Height();
			const float cs = g_grid.Cell();
			const auto  c0 = g_grid.ToWorld(0, 0);
			const float ox = c0.x - cs * 0.5f, oy = c0.y - cs * 0.5f;
			auto        cellOf = [&](float x, float y, int& cx, int& cy) {
                cx = static_cast<int>(std::floor((x - ox) / cs));
                cy = static_cast<int>(std::floor((y - oy) / cs));
                return cx >= 0 && cy >= 0 && cx < w && cy < h;
			};
			// each square of the floor plan: the triangles over it
			std::vector<std::vector<std::pair<std::uint16_t, std::uint16_t>>> bucket(static_cast<std::size_t>(w) * h);
			std::size_t total = 0;
			for (std::size_t m = 0; m < ms.size(); ++m) {
				for (std::uint32_t t = 0; t < ms[m]->triangles.size(); ++t) {
					if (!live(m, t)) {
						continue;
					}
					++total;
					const auto &A = V(m, t, 0), &B = V(m, t, 1), &C = V(m, t, 2);
					const int   x0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ A.x, B.x, C.x }) - ox) / cs)));
					const int   x1 = (std::min)(w - 1, static_cast<int>(std::floor(((std::max)({ A.x, B.x, C.x }) - ox) / cs)));
					const int   y0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ A.y, B.y, C.y }) - oy) / cs)));
					const int   y1 = (std::min)(h - 1, static_cast<int>(std::floor(((std::max)({ A.y, B.y, C.y }) - oy) / cs)));
					for (int y = y0; y <= y1; ++y) {
						for (int x = x0; x <= x1; ++x) {
							bucket[static_cast<std::size_t>(y) * w + x].push_back({ static_cast<std::uint16_t>(m), static_cast<std::uint16_t>(t) });
						}
					}
				}
			}
			// whether a point is over a triangle, and its floor's height there (on the triangle's plane)
			auto over = [&](std::size_t m, std::uint32_t t, float x, float y, float& z) {
				const auto &A = V(m, t, 0), &B = V(m, t, 1), &C = V(m, t, 2);
				const float d = (B.y - C.y) * (A.x - C.x) + (C.x - B.x) * (A.y - C.y);
				if (std::fabs(d) < 1e-4f) {
					return false;
				}
				const float l1 = ((B.y - C.y) * (x - C.x) + (C.x - B.x) * (y - C.y)) / d;
				const float l2 = ((C.y - A.y) * (x - C.x) + (A.x - C.x) * (y - C.y)) / d;
				const float l3 = 1.0f - l1 - l2;
				if (l1 < -1e-3f || l2 < -1e-3f || l3 < -1e-3f) {
					return false;
				}
				z = l1 * A.z + l2 * B.z + l3 * C.z;
				return true;
			};
			struct Hit
			{
				int           m = -1;
				std::uint32_t t = 0;
			};
			auto find = [&](float x, float y, float z, float tol, int skipM, std::uint32_t skipT) {
				Hit hit;
				int cx, cy;
				if (!cellOf(x, y, cx, cy)) {
					return hit;
				}
				float best = tol;
				for (const auto& [m, t] : bucket[static_cast<std::size_t>(cy) * w + cx]) {
					float tz;
					if ((m == skipM && t == skipT) || !over(m, t, x, y, tz) || std::fabs(tz - z) > best) {
						continue;
					}
					best = std::fabs(tz - z);
					hit = { m, t };
				}
				return hit;
			};
			// from the door's triangle (its spot just inside the door, or the nearest triangle to it)
			const auto door = EntryPoint(a_s);
			Hit        start = find(door.x, door.y, door.z, 100.0f, -1, 0);
			if (start.m < 0) {
				float best = 120.0f * 120.0f;
				for (const auto& b : bucket) {
					for (const auto& [m, t] : b) {
						const auto &A = V(m, t, 0), &B = V(m, t, 1), &C = V(m, t, 2);
						const float mx = (A.x + B.x + C.x) / 3.0f - door.x, my = (A.y + B.y + C.y) / 3.0f - door.y;
						if (mx * mx + my * my < best && std::fabs((A.z + B.z + C.z) / 3.0f - door.z) < 100.0f) {
							best = mx * mx + my * my;
							start = { m, t };
						}
					}
				}
			}
			if (start.m < 0) {
				Log(fmt::format("  navmesh check: no triangle at the door's spot ({:.0f},{:.0f}): not checked", door.x, door.y));
				return;
			}
			std::vector<std::vector<std::uint8_t>> seen(ms.size());
			for (std::size_t m = 0; m < ms.size(); ++m) {
				seen[m].assign(ms[m]->triangles.size(), 0);
			}
			std::vector<Hit> todo{ start };
			seen[start.m][start.t] = 1;
			std::size_t reached = 1;
			while (!todo.empty()) {
				const Hit cur = todo.back();
				todo.pop_back();
				const auto&         T = ms[cur.m]->triangles[cur.t];
				const std::uint16_t fl = RawFlags(T);
				for (int k = 0; k < 3; ++k) {
					Hit nb;
					if (fl & (1 << k)) {
						// a link into another navmesh: its edge's extra info, a portal (type 0) to that mesh's triangle
						const auto& ex = ms[cur.m]->extraEdgeInfo;
						if (T.triangles[k] < ex.size()) {
							const auto&   e = ex[T.triangles[k]];
							std::uint32_t type;
							std::memcpy(&type, &e.type, sizeof(type));
							for (std::size_t m2 = 0; m2 < ms.size() && type == 0; ++m2) {
								if (ms[m2]->GetFormID() == e.portal.otherMeshID) {
									nb = { static_cast<int>(m2), e.portal.triangle };
								}
							}
						}
					} else if (T.triangles[k] != sim::kNavNone) {
						nb = { cur.m, T.triangles[k] };
					}
					if (nb.m < 0 || !live(nb.m, nb.t) || seen[nb.m][nb.t]) {
						continue;
					}
					seen[nb.m][nb.t] = 1;
					++reached;
					todo.push_back(nb);
				}
			}
			for (std::size_t m = 0; m < ms.size(); ++m) {
				g_navReached[ms[m]->GetFormID()] = seen[m];  // (for the log: a triangle someone's on, or going to, reached from the door or not)
			}
			// the floor plan's free squares on triangles the door's can't reach
			std::vector<std::uint8_t> cant(static_cast<std::size_t>(w) * h, 0);
			int                       freeOn = 0, apart = 0;
			std::string               apartAt;
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					for (int k = 0; k < sim::WalkGrid::kLevels; ++k) {
						float z;
						bool  fr;
						if (!g_grid.FloorAt(x, y, k, z, fr) || !fr) {
							continue;
						}
						const auto p = g_grid.ToWorld(x, y);
						const Hit  at = find(p.x, p.y, z, 60.0f, -1, 0);
						if (at.m < 0) {
							continue;
						}
						++freeOn;
						if (!seen[at.m][at.t]) {
							cant[static_cast<std::size_t>(y) * w + x] = 1;
							if (apart++ < 10) {
								apartAt += fmt::format(" {:.0f},{:.0f} (triangle {});", p.x, p.y, at.t);
							}
						}
						break;
					}
				}
			}
			// seams: an unjoined side with another unjoined side close by running the other way along it, the floor
			// between them in no triangle (a crack between the fill and the room's own, a corner partway along a side),
			// both at one height there. Off the plan along it; not by a door's triangle (it can't be given corners: the
			// game walks round by its other sides, and the doorway's floor stays on the plan)
			struct Side
			{
				std::uint16_t m;
				std::uint32_t t;
				int           k;
			};
			std::vector<Side> open;
			for (std::size_t m = 0; m < ms.size(); ++m) {
				for (std::uint32_t t = 0; t < ms[m]->triangles.size(); ++t) {
					if (!live(m, t) || !seen[m][t]) {
						continue;
					}
					const auto&         T = ms[m]->triangles[t];
					const std::uint16_t fl = RawFlags(T);
					for (int k = 0; k < 3; ++k) {
						if (!(fl & (1 << k)) && T.triangles[k] == sim::kNavNone) {
							open.push_back({ static_cast<std::uint16_t>(m), t, k });
						}
					}
				}
			}
			auto isDoor = [&](std::size_t m, std::uint32_t t) {
				for (const auto& d : ms[m]->doorPortals) {
					if (d.owningTriangleIndex == t) {
						return true;
					}
				}
				for (const auto& d : ms[m]->closedDoors) {
					if (d.triangleIndex == t) {
						return true;
					}
				}
				return false;
			};
			int         seams = 0, byDoors = 0;
			std::string seamAt;
			for (std::size_t i = 0; i < open.size(); ++i) {
				const auto &A = V(open[i].m, open[i].t, open[i].k), &B = V(open[i].m, open[i].t, open[i].k + 1);
				const float dx = B.x - A.x, dy = B.y - A.y, L = std::sqrt(dx * dx + dy * dy);
				if (L < 4.0f) {
					continue;
				}
				const float ux = dx / L, uy = dy / L;
				for (std::size_t j = 0; j < open.size(); ++j) {
					if (j == i || (open[j].m == open[i].m && open[j].t == open[i].t)) {
						continue;
					}
					const auto &C = V(open[j].m, open[j].t, open[j].k), &D = V(open[j].m, open[j].t, open[j].k + 1);
					const float ex = D.x - C.x, ey = D.y - C.y, M = std::sqrt(ex * ex + ey * ey);
					if (M < 1.0f || (ux * ex + uy * ey) / M > -0.98f) {
						continue;
					}
					const float oc = (C.x - A.x) * uy - (C.y - A.y) * ux, od = (D.x - A.x) * uy - (D.y - A.y) * ux;
					const float sc = (C.x - A.x) * ux + (C.y - A.y) * uy, sd = (D.x - A.x) * ux + (D.y - A.y) * uy;
					const float lo = (std::max)(0.0f, (std::min)(sc, sd)), hi = (std::min)(L, (std::max)(sc, sd));
					if (hi - lo < 4.0f || std::fabs(sd - sc) < 1e-3f) {
						continue;
					}
					// (close all along where they run together: the other's offset at both ends of that)
					const float olo = oc + (od - oc) * (lo - sc) / (sd - sc), ohi = oc + (od - oc) * (hi - sc) / (sd - sc);
					if (std::fabs(olo) > 5.0f || std::fabs(ohi) > 5.0f) {
						continue;
					}
					const float mid = (lo + hi) / 2.0f, f = (mid - sc) / (sd - sc);
					const float px = A.x + ux * mid, py = A.y + uy * mid, qx = C.x + ex * f, qy = C.y + ey * f;
					const float pz = A.z + (B.z - A.z) * mid / L, qz = C.z + (D.z - C.z) * f;
					if (std::fabs(pz - qz) > 20.0f) {
						continue;  // (a stair's side by the floor at its foot)
					}
					// the floor between them well inside a triangle (half a unit in from its sides): no crack there
					const float gx = (px + qx) / 2.0f, gy = (py + qy) / 2.0f;
					bool        covered = false;
					int         gcx, gcy;
					if (cellOf(gx, gy, gcx, gcy)) {
						for (const auto& [bm, bt] : bucket[static_cast<std::size_t>(gcy) * w + gcx]) {
							float tz;
							if (!over(bm, bt, gx, gy, tz) || std::fabs(tz - pz) > 30.0f) {
								continue;
							}
							bool in = true;
							for (int e = 0; e < 3 && in; ++e) {
								const auto &P0 = V(bm, bt, e), &P1 = V(bm, bt, e + 1);
								const float sx = P1.x - P0.x, sy = P1.y - P0.y, sl = std::sqrt(sx * sx + sy * sy);
								in = sl < 1e-3f || std::fabs((gx - P0.x) * sy - (gy - P0.y) * sx) / sl > 0.5f;
							}
							covered = covered || in;
						}
					}
					if (covered) {
						continue;
					}
					if (isDoor(open[i].m, open[i].t) || isDoor(open[j].m, open[j].t)) {
						++byDoors;
						break;
					}
					if (seams++ < 12) {
						seamAt += fmt::format(" {:.0f},{:.0f} ({:.0f} long);", gx, gy, hi - lo);
					}
					// off the plan along it (the squares it runs through)
					for (float d = lo; d <= hi; d += cs * 0.5f) {
						int cx, cy;
						if (cellOf(A.x + ux * d, A.y + uy * d, cx, cy)) {
							cant[static_cast<std::size_t>(cy) * w + cx] = 2;
						}
					}
					break;
				}
			}
			// (the door's own triangle on a scrap of floor cut off from the rest: everything would come off the plan.
			// Logged, left as it was)
			if (freeOn > 0 && apart > freeOn / 2) {
				Log(fmt::format("  navmesh check: the door's triangle reaches only {} of {} triangles, {} of {} free squares not: left as it was "
								"(the door's spot not where the way in is?)",
					reached, total, apart, freeOn));
				return;
			}
			int off = 0;
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					if (cant[static_cast<std::size_t>(y) * w + x] && !g_grid.Blocked(x, y)) {
						g_grid.SetBlocked(x, y, true, 5);
						++off;
					}
				}
			}
			Log(fmt::format("  navmesh check: {} of {} triangles reached from the door; {} free square(s) on triangles it can't reach{}; {} seam(s) "
							"left (a crack, or a corner partway along a side: walked across by nobody){}{}; {} square(s) off the floor plan for those",
				reached, total, apart, apart ? ":" + apartAt : std::string(), seams, seams ? ":" + seamAt : std::string(),
				byDoors ? fmt::format(" (and {} by a door's triangle, left on the plan)", byDoors) : std::string(), off));
		}

		// Floors kept a body's width off a wall or a piece (Inflate) that the room's navmesh, as it is now (filled out,
		// cut round the furniture its gap off), walks all the same: free again. The navmesh has the game's own room to
		// a wall, and ours to the furniture, to a hair; our squares, a body's width off everything on a 24-unit grid,
		// closed what's narrow but walked every day: the foot of Kin's stairs (a passage a square or two wide) was
		// shut off, and with it the whole floor upstairs (every piece up there "no way there from the door")
		// where in a floor-plan square the navmesh is looked for: its middle, then a third of the way out each way
		constexpr float kNavSamples[5][2] = { { 0.0f, 0.0f }, { 0.33f, 0.0f }, { -0.33f, 0.0f }, { 0.0f, 0.33f }, { 0.0f, -0.33f } };

		void KeepToNavmesh(const Shops::Shop& a_s)
		{
			const auto* f = Shops::Forms(a_s.kind);
			auto*       cell = f ? RE::TESForm::LookupByID<RE::TESObjectCELL>(World::Ours(f->cell)) : nullptr;
			auto*       arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return;
			}
			const int   w = g_grid.Width(), h = g_grid.Height();
			const float cs = g_grid.Cell();
			const auto  o = g_grid.ToWorld(0, 0);
			using TF = RE::BSNavmeshTriangle::TriangleFlag;
			int freed = 0;
			// (under a piece of the shop's own: a bench, a table the cut left: no room there, the navmesh or not)
			struct Box
			{
				float cx, cy, hx, hy, sn, cn;
			};
			std::vector<Box> pieces;
			for (const auto id : a_s.furniture) {
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (auto* r = World::ByID(id); r && Footprint(r, c, hx, hy, yaw)) {
					pieces.push_back({ c.x, c.y, hx + 12.0f, hy + 12.0f, std::sin(yaw), std::cos(yaw) });
				}
			}
			auto underPiece = [&](const RE::NiPoint3& a_p) {
				for (const auto& b : pieces) {
					const float dx = a_p.x - b.cx, dy = a_p.y - b.cy;
					if (std::fabs(dx * b.cn - dy * b.sn) < b.hx && std::fabs(dx * b.sn + dy * b.cn) < b.hy) {
						return true;
					}
				}
				return false;
			};
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto& vs = nm->vertices;
				for (std::size_t ti = 0; ti < nm->triangles.size(); ++ti) {
					const auto& t = nm->triangles[ti];
					if (t.vertices[0] >= vs.size() || t.vertices[1] >= vs.size() || t.vertices[2] >= vs.size() || t.triangleFlags.all(TF::kDeleted)) {
						continue;
					}
					const auto &a = vs[t.vertices[0]].location, &b = vs[t.vertices[1]].location, &c = vs[t.vertices[2]].location;
					const int   x0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ a.x, b.x, c.x }) - o.x) / cs)));
					const int   x1 = (std::min)(w - 1, static_cast<int>(std::ceil(((std::max)({ a.x, b.x, c.x }) - o.x) / cs)));
					const int   y0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ a.y, b.y, c.y }) - o.y) / cs)));
					const int   y1 = (std::min)(h - 1, static_cast<int>(std::ceil(((std::max)({ a.y, b.y, c.y }) - o.y) / cs)));
					const float den = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
					if (std::fabs(den) < 1e-6f) {
						continue;
					}
					for (int y = y0; y <= y1; ++y) {
						for (int x = x0; x <= x1; ++x) {
							// (its middle, or near it: as for which squares are on the navmesh at all)
							RE::NiPoint3 p;
							bool         in = false;
							for (const auto& d : kNavSamples) {
								p = RE::NiPoint3(o.x + x * cs + d[0] * cs, o.y + y * cs + d[1] * cs, 0.0f);
								if (InTri(p, a, b, c)) {
									in = true;
									break;
								}
							}
							// (only where the game's own navmesh lay, not where ours was filled in over the open floor the
							// rays found: that goes right up to a wall, and through a gap by a pillar too narrow to pass
							// (the Jewelry's side room: walked into, stuck, circling). Its own triangles only, by index,
							// had left out the ones the cut made again: the Clothing's stairs, and its whole floor upstairs)
							if (!in || (g_navFill.size() == static_cast<std::size_t>(w) * h && g_navFill[static_cast<std::size_t>(y) * w + x])) {
								continue;
							}
							// (the triangle's height there, against each floor of the column: a stair's slope, a floor above)
							const float l1 = ((b.y - c.y) * (p.x - c.x) + (c.x - b.x) * (p.y - c.y)) / den;
							const float l2 = ((c.y - a.y) * (p.x - c.x) + (a.x - c.x) * (p.y - c.y)) / den;
							const float tz = l1 * a.z + l2 * b.z + (1.0f - l1 - l2) * c.z;
							for (int k = 0; k < sim::WalkGrid::kLevels; ++k) {
								float z;
								bool  free;
								// (kept off a wall, or "no room" over it: the navmesh, made for people's height, says
								// there's room: the head of Kin's stairs, under the upper floor's edge, had shut off the
								// whole floor up there)
								const int why = g_grid.Why(x, y, k);
								if (g_grid.FloorAt(x, y, k, z, free) && !free && (why == 2 || (why == 3 && !underPiece(p))) && std::fabs(z - tz) < 30.0f) {
									g_grid.Free(x, y, k);
									++freed;
								}
							}
						}
					}
				}
			}
			Log(fmt::format("  walk grid: {} floor square(s) kept off a wall or a piece, on the navmesh all the same: free", freed));
		}

		// For the log: where the floor reached from the door and the floor round a piece that can't be reached come
		// side by side (squares next to each other, one in each), each square's floors: height, free or why not. What
		// keeps them apart (a step too high, a square kept off a wall) is there to read
		std::string ExplainGap(sim::Vec2 a_door, sim::Vec2 a_piece)
		{
			const auto door = g_grid.ReachMask(a_door), there = g_grid.ReachMask(a_piece);
			const int  w = g_grid.Width(), h = g_grid.Height(), K = sim::WalkGrid::kLevels;
			auto       any = [&](const std::vector<std::uint8_t>& m, int x, int y) {
                for (int k = 0; k < K; ++k) {
                    if (m[static_cast<std::size_t>((y * w + x) * K + k)]) {
                        return true;
                    }
                }
                return false;
			};
			auto col = [&](int x, int y) {
				std::string o;
				for (int k = 0; k < K; ++k) {
					float z;
					bool  free;
					if (g_grid.FloorAt(x, y, k, z, free)) {
						o += fmt::format(" {:.0f}{}", z, free ? " free" : fmt::format(" {}", sim::WalkGrid::WhyWord(g_grid.Why(x, y, k))));
					}
				}
				const auto p = g_grid.ToWorld(x, y);
				return fmt::format("({:.0f},{:.0f}:{})", p.x, p.y, o.empty() ? " no floor" : o);
			};
			std::string out;
			int         told = 0, nearest = 1 << 30;
			std::string nearPair;
			for (int y = 0; y < h && told < 4; ++y) {
				for (int x = 0; x < w && told < 4; ++x) {
					if (!any(there, x, y)) {
						continue;
					}
					const int nb[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
					for (const auto& d : nb) {
						const int xx = x + d[0], yy = y + d[1];
						if (xx >= 0 && yy >= 0 && xx < w && yy < h && any(door, xx, yy)) {
							out += fmt::format(" {} beside {};", col(x, y), col(xx, yy));
							++told;
							break;
						}
					}
					// (none side by side: the nearest the two come, two squares apart or more)
					for (int yy = 0; yy < h && told == 0; yy += 1) {
						for (int xx = 0; xx < w; ++xx) {
							const int dd = std::abs(xx - x) + std::abs(yy - y);
							if (dd < nearest && any(door, xx, yy)) {
								nearest = dd;
								nearPair = fmt::format(" {} and {}, {} squares apart; between:", col(x, y), col(xx, yy), dd);
								if (dd <= 4) {
									const int sx = xx > x ? 1 : xx < x ? -1 : 0, sy = yy > y ? 1 : yy < y ? -1 : 0;
									for (int cx = x + sx, cy = y + sy; (cx != xx || cy != yy);) {
										nearPair += " " + col(cx, cy);
										if (cx != xx) {
											cx += sx;
										} else {
											cy += sy;
										}
									}
								}
							}
						}
					}
				}
			}
			return told ? "where the door's floor and the shut-off floor meet:" + out : "the door's floor and the shut-off floor nowhere side by side; nearest:" + nearPair;
		}

		void OnlyOnNavmesh(const Shops::Shop& a_s)
		{
			const auto* f = Shops::Forms(a_s.kind);
			auto*       cell = f ? RE::TESForm::LookupByID<RE::TESObjectCELL>(World::Ours(f->cell)) : nullptr;
			auto*       arr = cell ? cell->GetRuntimeData().navMeshes : nullptr;
			if (!arr) {
				return;
			}
			const int                 w = g_grid.Width(), h = g_grid.Height();
			const float               cs = g_grid.Cell();
			std::vector<std::uint8_t> on(static_cast<std::size_t>(w) * h, 0);
			const auto                o = g_grid.ToWorld(0, 0);  // (cell (0,0)'s centre)
			using TF = RE::BSNavmeshTriangle::TriangleFlag;
			for (auto& sp : arr->navMeshes) {
				auto* nm = sp.get();
				if (!nm) {
					continue;
				}
				const auto& vs = nm->vertices;
				// (for the log: whether the game's cut it round the furniture, the obstacles: more triangles than the
				// plugin's, some deleted, its own cut records)
				int deleted = 0;
				for (const auto& t : nm->triangles) {
					deleted += t.triangleFlags.all(TF::kDeleted) ? 1 : 0;
				}
				auto& first = g_navFirst[nm->GetFormID()];
				if (!first) {
					first = nm->triangles.size();
				}
				Log(fmt::format("  navmesh {:08X}: {} triangles ({} first seen; {} of them taken out), {} vertices", nm->GetFormID(), nm->triangles.size(),
					first, deleted, vs.size()));
				// (the navmesh as the game made it, not as cut round the furniture: the floor plan keeps off the
				// furniture by itself, a body's width off. Kept to the cut one as well, it kept twice as far off, and
				// customers looked at a shelf from two feet away, or couldn't get to it at all)
				const auto  orig = g_navOrig.find(nm->GetFormID());
				const bool  cut = orig != g_navOrig.end() && orig->second.tris == nm->triangles.data() && orig->second.nTris <= nm->triangles.size();
				const auto& tris = cut ? orig->second.triangles : std::vector<RE::BSNavmeshTriangle>(nm->triangles.begin(), nm->triangles.end());
				for (const auto& t : tris) {
					if (t.vertices[0] >= vs.size() || t.vertices[1] >= vs.size() || t.vertices[2] >= vs.size() || t.triangleFlags.all(TF::kDeleted)) {
						continue;
					}
					const auto &a = vs[t.vertices[0]].location, &b = vs[t.vertices[1]].location, &c = vs[t.vertices[2]].location;
					const int   x0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ a.x, b.x, c.x }) - o.x) / cs)));
					const int   x1 = (std::min)(w - 1, static_cast<int>(std::ceil(((std::max)({ a.x, b.x, c.x }) - o.x) / cs)));
					const int   y0 = (std::max)(0, static_cast<int>(std::floor(((std::min)({ a.y, b.y, c.y }) - o.y) / cs)));
					const int   y1 = (std::min)(h - 1, static_cast<int>(std::ceil(((std::max)({ a.y, b.y, c.y }) - o.y) / cs)));
					for (int y = y0; y <= y1; ++y) {
						for (int x = x0; x <= x1; ++x) {
							// (its middle or anywhere near it: a square the navmesh only partly covers is on it. By its middle
							// alone, the squares between the room and the foot of Kin's stairs were off it, and the stairs and
							// the whole floor up them were cut off from the door on the floor plan)
							for (const auto& d : kNavSamples) {
								const RE::NiPoint3 p(o.x + x * cs + d[0] * cs, o.y + y * cs + d[1] * cs, 0.0f);
								if (InTri(p, a, b, c)) {
									on[static_cast<std::size_t>(y) * w + x] = 1;
									break;
								}
							}
						}
					}
				}
			}
			// (and the open floor it's been filled out over)
			if (g_navFill.size() == on.size()) {
				for (std::size_t i = 0; i < on.size(); ++i) {
					on[i] = on[i] || g_navFill[i];
				}
			}
			int off = 0;
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					if (!on[static_cast<std::size_t>(y) * w + x] && !g_grid.Blocked(x, y)) {
						g_grid.SetBlocked(x, y, true, 4);
						++off;
					}
				}
			}
			Log(fmt::format("  walk grid: {} free cells off the room's navmesh, blocked", off));
			CheckNavmesh(a_s, cell);
		}

		// ---- the walk grid: one ray down per cell; floor is free, anything standing on it isn't
		// A fire (a hearth's, a fire pit's, a brazier's: its flames, its embers, its burn hazard). The flames have no
		// collision: the rays down went through them to the hearth's floor, and customers stood in the Alchemy's fire
		bool IsFire(const RE::TESObjectREFR* a_ref)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base || a_ref->IsDisabled()) {
				return false;
			}
			if (base->Is(RE::FormType::Hazard)) {
				return true;
			}
			const auto* model = base->As<RE::TESModel>();
			const char* path = model ? model->GetModel() : nullptr;
			if (!path || !*path) {
				return false;
			}
			std::string m(path);
			std::transform(m.begin(), m.end(), m.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return m.find("fire") != std::string::npos || m.find("brazier") != std::string::npos || m.find("ember") != std::string::npos;
		}

		// the room's fires off the floor plan, and a body's width round them
		void BlockFires(const Shops::Shop& a_s)
		{
			const auto* f = Shops::Forms(a_s.kind);
			auto*       cell = f ? RE::TESForm::LookupByID<RE::TESObjectCELL>(World::Ours(f->cell)) : nullptr;
			if (!cell) {
				return;
			}
			int n = 0;
			cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (IsFire(a_ref) && Footprint(a_ref, c, hx, hy, yaw)) {
					g_grid.BlockBox(c, (std::max)(hx, 24.0f) + 30.0f, (std::max)(hy, 24.0f) + 30.0f, yaw);
					++n;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			if (n) {
				Log(fmt::format("  {} fire(s) in the room: off the floor plan, and round them", n));
			}
		}

		void BuildGrid(Shops::Shop& a_s)
		{
			if (g_gridShop != a_s.id) {
				g_learned.clear();
			}
			g_gridShop = a_s.id;
			g_gridDirty = false;
			const float cell = 24.0f;
			float       x0, y0, x1, y1, z;
			if (const auto* f = Shops::Forms(a_s.kind)) {
				x0 = f->minX;
				y0 = f->minY;
				x1 = f->maxX;
				y1 = f->maxY;
				z = f->floorZ;
			} else {
				x0 = a_s.pos.x - 800.0f;
				y0 = a_s.pos.y - 800.0f;
				x1 = a_s.pos.x + 800.0f;
				y1 = a_s.pos.y + 800.0f;
				z = a_s.pos.z;
			}
			g_floorZ = z;
			const int w = (std::max)(1, static_cast<int>((x1 - x0) / cell));
			const int h = (std::max)(1, static_cast<int>((y1 - y0) / cell));
			g_grid.Reset(x0, y0, w, h, cell, false);
			g_lookedThrough = 0;
			int        freeCells = 0;
			std::vector<RE::TESObjectREFR*> pieces;  // (the shop's furniture: its tops aren't floors)
			for (const auto id : a_s.furniture) {
				if (auto* r = World::ByID(id)) {
					pieces.push_back(r);
				}
			}
			for (int gy = 0; gy < h; ++gy) {
				for (int gx = 0; gx < w; ++gx) {
					const auto p = g_grid.ToWorld(gx, gy);
					World::Hit hit;
					// Every floor in the column, from the top down: the ground floor, a stair, an upper floor. A floor is
					// a surface facing up that isn't one of your pieces' tops, with room to stand under what's above it
					// (a table top, the floor above's underside). Lights, rugs and wall hangings are looked through (one
					// hung over the way in had cut the room off from its door)
					RE::NiPoint3       from(p.x, p.y, z + 700.0f);
					const RE::NiPoint3 to(p.x, p.y, z - 40.0f);
					float              over = from.z;  // the nearest thing above (open air to start)
					for (int k = 0; k < 12; ++k) {
						if (!World::Ray(from, to, hit)) {
							break;
						}
						const float hz = hit.point.z;
						from = hit.point - RE::NiPoint3(0, 0, 1.0f);
						// (looked through too: anyone standing there, not a mannequin put down, and the piece in hand
						// being placed. A customer coming in the door as a table went down had the way in taken for a
						// wall: nobody else could get in)
						const bool passing = hit.ref && ((hit.ref->As<RE::Actor>() && std::find(pieces.begin(), pieces.end(), hit.ref) == pieces.end()) ||
															hit.ref->GetFormID() == Placement::HeldRef());
						g_lookedThrough += passing ? 1 : 0;
						if (hit.ref && (WalkedUnder(hit.ref) || passing)) {
							if (from.z <= to.z) {
								break;
							}
							continue;
						}
						const bool piece = hit.ref && std::find(pieces.begin(), pieces.end(), hit.ref) != pieces.end() && !WalkedOn(hit.ref);
						// (the first thing from above is the roof or a ceiling's top, unless it's low enough to be a floor
						// with nothing over it)
						if (!piece && hit.normal.z > 0.6f && (over < z + 699.0f || hz < z + 500.0f)) {
							const bool room = over - hz >= 120.0f;  // (a body's height: under a stair's high end, at 100, people were walked in and stuck)
							g_grid.AddFloor(gx, gy, hz, !room, room ? 0 : 3);
							freeCells += room ? 1 : 0;
						}
						over = hz;
						if (from.z <= to.z) {
							break;
						}
					}
				}
			}
			CutNavmesh(a_s, pieces);  // (the floor known: the navmesh filled out over it, then cut round the furniture)
			OnlyOnNavmesh(a_s);
			g_grid.Inflate(1);
			KeepToNavmesh(a_s);
			for (const auto& p : g_learned) {
				g_grid.BlockAround(p, 1);
			}
			BlockFires(a_s);  // (last: nothing frees them again)
			// The Blacksmith's, the Alchemy's: the stairs and the floor above are none of the customers'. Every floor a
			// step or more over the ground floor is off their plan: their ways go round the foot of the stairs, never
			// over its first steps (they'd walked up the Alchemy's on their way across)
			if (GroundFloorOnly(a_s.kind)) {
				int n = 0;
				for (int y = 0; y < g_grid.Height(); ++y) {
					for (int x = 0; x < g_grid.Width(); ++x) {
						for (int k = 0; k < sim::WalkGrid::kLevels; ++k) {
							float fz = 0.0f;
							bool  free = false;
							if (g_grid.FloorAt(x, y, k, fz, free) && free && fz - g_floorZ > 12.0f) {
								g_grid.Block(x, y, k, 6);
								++n;
							}
						}
					}
				}
				Log(fmt::format("  the stairs and the floor above: off the customers' floor plan ({} square(s))", n));
			}

			const auto from = V2(EntryPoint(a_s));
			// Staff Doors: off the floor plan for customers (the doorway and a little either side: a body won't fit by it).
			// What could be reached from the shop's door before, and can't now, is past one: the hands' own (their
			// room, its furniture, goods put out in it as decoration), never shopped
			{
				const sim::WalkGrid open = g_grid;
				int                 doors = 0;
				for (const auto id : a_s.furniture) {
					sim::Vec2 c;
					float     hx, hy, yaw;
					if (auto* r = World::ByID(id); r && Shops::StaffDoor(r) && Footprint(r, c, hx, hy, yaw)) {
						g_grid.BlockBox(c, hx + 12.0f, hy + 36.0f, yaw);
						++doors;
					}
				}
				a_s.closedOff.clear();
				if (doors > 0) {
					const auto was = open.ReachMask(from), now = g_grid.ReachMask(from);
					auto past = [&](sim::Vec2 a_p) {
						return open.InMask(was, a_p, 4) && !g_grid.InMask(now, a_p, 4);
					};
					for (const auto id : a_s.furniture) {
						sim::Vec2 c;
						float     hx, hy, yaw;
						if (auto* r = World::ByID(id); r && !Shops::StaffDoor(r) && Footprint(r, c, hx, hy, yaw)) {
							// (the floor in front of it: the nearest free spot on each side, past the door if any is)
							bool ok = false;
							const auto spot = open.BrowseSpot(c, hx, hy, yaw, 30.0f, from, ok);
							if (ok && past(spot)) {
								a_s.closedOff.push_back(id);
							}
						}
					}
					for (const auto& g : a_s.goods) {
						auto* r = World::ByID(g.ref);
						if (r && (std::find(a_s.closedOff.begin(), a_s.closedOff.end(), g.on) != a_s.closedOff.end() || (!g.on && past(V2(r->GetPosition()))))) {
							a_s.closedOff.push_back(g.ref);
						}
					}
					Log(fmt::format("{} Staff Door(s) in {}: {} things past them, the hands' own", doors, a_s.name, a_s.closedOff.size()));
				}
			}
			// can people get round? From the door to the counter, and to at least one shelf
			const bool wasBlocked = g_blocked;
			g_blocked = false;
			int shelves = 0, reachable = 0;
			bool gapTold = false;  // (where the door's floor and a shut-off piece's meet: told once a sampling)
			for (const auto id : a_s.furniture) {
				auto* r = World::ByID(id);
				auto* base = r ? r->GetBaseObject() : nullptr;
				if (!base || !(base->Is(RE::FormType::Container) || base->Is(RE::FormType::Activator)) || Shops::Private(a_s, id)) {
					continue;  // (a glass case is an activator; the hands' own aren't for customers to reach)
				}
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (!Footprint(r, c, hx, hy, yaw)) {
					continue;
				}
				bool ok = false;
				g_grid.BrowseSpot(c, hx, hy, yaw, 30.0f, from, ok);
				if (!ok) {
					bool       floorNear = false;
					const auto nf = g_grid.NearestFree(c, floorNear, 6);
					Log(fmt::format("  can't reach {:08X} ({}{}) at {:.0f},{:.0f},{:.0f}, {:.0f} x {:.0f}, turned {:.0f} deg: {}. Its sides:{}", r->GetFormID(),
						r->GetBaseObject()->GetName(), IsCounter(r) ? ", the counter" : "", c.x, c.y, c.z, hx * 2, hy * 2, yaw * 57.29578f,
						floorNear ? fmt::format("nearest free floor {:.0f},{:.0f},{:.0f}, no way there from the door", nf.x, nf.y, nf.z) :
							   std::string("no free floor near it"),
						g_grid.ExplainBrowse(c, hx, hy, yaw, 30.0f, from)));
					if (floorNear && !gapTold) {
						gapTold = true;
						Log("  " + ExplainGap(from, nf));
					}
				}
				if (IsCounter(r) && !ok) {
					g_blocked = true;
				}
				++shelves;
				reachable += ok ? 1 : 0;
			}
			if (shelves > 0 && reachable == 0) {
				g_blocked = true;
			}
			if (reachable < shelves) {
				// For the log: the floor plan as a map (north up), to see what shuts a piece off. '.' free and reached from
				// the door, ',' free, not reached; '~' kept a body's width off something; 'o' off the room's navmesh; '!'
				// the game can't walk anyone there from the door (a seam in its navmesh, a scrap cut off); '^' no room to
				// stand; 'x' something there; ' ' no floor; 'D' the door; 'A'... each piece not reached
				const int  w = g_grid.Width(), h = g_grid.Height();
				const auto mask = g_grid.ReachMask(from);
				std::vector<std::string> rows(static_cast<std::size_t>(h), std::string(static_cast<std::size_t>(w), ' '));
				for (int y = 0; y < h; ++y) {
					for (int x = 0; x < w; ++x) {
						int   best = -1;
						float bz = 1e9f, z = 0.0f;
						bool  fr = false;
						for (int k = 0; k < sim::WalkGrid::kLevels; ++k) {
							if (g_grid.FloorAt(x, y, k, z, fr) && std::fabs(z - g_floorZ) < bz) {
								bz = std::fabs(z - g_floorZ);
								best = k;
							}
						}
						if (best < 0 || bz > 40.0f) {
							continue;
						}
						g_grid.FloorAt(x, y, best, z, fr);
						char ch = 'x';
						if (fr) {
							const std::size_t mi = (static_cast<std::size_t>(y) * w + x) * sim::WalkGrid::kLevels + best;
							ch = mi < mask.size() && mask[mi] ? '.' : ',';
						} else {
							switch (g_grid.Why(x, y, best)) {
							case 2: ch = '~'; break;
							case 3: ch = '^'; break;
							case 4: ch = 'o'; break;
							case 5: ch = '!'; break;
							default: ch = 'x'; break;
							}
						}
						rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = ch;
					}
				}
				auto mark = [&](sim::Vec2 a_p, char a_c) {
					int x, y;
					if (g_grid.ToCell(a_p, x, y)) {
						rows[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)] = a_c;
					}
				};
				mark(from, 'D');
				char        tag = 'A';
				std::string key;
				for (const auto id : a_s.furniture) {
					auto*     r = World::ByID(id);
					auto*     base = r ? r->GetBaseObject() : nullptr;
					sim::Vec2 c;
					float     hx, hy, yaw;
					bool      ok = false;
					if (!base || !(base->Is(RE::FormType::Container) || base->Is(RE::FormType::Activator)) || Shops::Private(a_s, id) ||
						!Footprint(r, c, hx, hy, yaw) || tag > 'Z') {
						continue;
					}
					g_grid.BrowseSpot(c, hx, hy, yaw, 30.0f, from, ok);
					if (!ok) {
						mark(c, tag);
						key += fmt::format(" {} {:08X};", tag, id);
						++tag;
					}
				}
				const auto o = g_grid.ToWorld(0, 0);
				std::string map = fmt::format("  the floor plan ({} units a square, the bottom-left square at {:.0f},{:.0f}; north up):{}\n", g_grid.Cell(),
					o.x, o.y, key);
				for (int y = h - 1; y >= 0; --y) {
					map += "      |" + rows[static_cast<std::size_t>(y)] + "|\n";
				}
				Log(map);
			}
			g_blockedWhy = !g_blocked ? std::string() :
			               std::any_of(a_s.furniture.begin(), a_s.furniture.end(), [&](RE::FormID id) {
							   auto* r = World::ByID(id);
							   sim::Vec2 c;
							   float     hx, hy, yaw;
							   bool      ok = false;
							   if (!r || !IsCounter(r) || !Footprint(r, c, hx, hy, yaw)) {
								   return false;
							   }
							   g_grid.BrowseSpot(c, hx, hy, yaw, 30.0f, from, ok);
							   return !ok;
						   }) ?
			                   "the counter can't be got to from the door" :
			                   "no shelf can be got to from the door";
			if (g_blocked && !wasBlocked) {
				Log(fmt::format("  customers may not get round ({}): they'll look from where they can (no note in the corner)", g_blockedWhy));
			}
			// (where people come in: its own spot, in case that's what's shut in)
			Log(fmt::format("  the door's spot: {}; the rays looked through {} person(s) or the piece in hand", g_grid.Explain(from, from), g_lookedThrough));
			Log(fmt::format("walk grid {}x{} for {}: {} free floor cells ({} after keeping off walls, {} reached from the door), {}/{} shelves reachable{}",
				w, h, a_s.name, freeCells, g_grid.Floors(), g_grid.Reachable(from), reachable, shelves,
				g_blocked ? " (BLOCKED)" : ""));
			LogMap(a_s, z, from);
		}

		// ---- who can come in
		bool OnQuest(RE::Actor* a_actor)
		{
			const auto* aliases = a_actor->extraList.GetByType<RE::ExtraAliasInstanceArray>();
			if (!aliases) {
				return false;
			}
			RE::BSReadLockGuard lock(aliases->lock);
			for (const auto* a : aliases->aliases) {
				const auto* q = a ? a->quest : nullptr;
				// a real quest (one with a type in the journal) that's under way; the towns' dialogue quests have none
				if (q && q->IsRunning() && q->GetType() != RE::QUEST_DATA::Type::kNone) {
					return true;
				}
			}
			return false;
		}

		// Someone's bodyguard, hireling or follower: they stay with whoever they guard (yours or anyone's), never come
		// in to shop. Following or escorting someone now, a follower of yours (its faction: some followers aren't counted
		// teammates), or a sellsword by name ("Hired Bodyguard", "Mercenary"...)
		bool Guarding(RE::Actor* a_a)
		{
			if (auto* proc = a_a->GetActorRuntimeData().currentProcess; proc && proc->currentPackage.package) {
				using T = RE::PACKAGE_TYPE;
				const auto type = proc->currentPackage.package->packData.packType.get();
				if (type == T::kFollow || type == T::kEscort || type == T::kAccompany) {
					return true;
				}
			}
			static auto* s_follower = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // Skyrim.esm: CurrentFollowerFaction
			if (s_follower && a_a->IsInFaction(s_follower)) {
				return true;
			}
			std::string n = a_a->GetDisplayFullName() ? a_a->GetDisplayFullName() : "";
			std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			for (const char* w : { "bodyguard", "sellsword", "mercenary", "hireling", "housecarl" }) {
				if (n.find(w) != std::string::npos) {
					return true;
				}
			}
			return false;
		}

		// Women only or men only (Settings): anyone else in the shop's room who isn't a customer, your hand or yours (a
		// bodyguard who followed his wench in through the door: never picked, so never checked) is put back outside,
		// and held there (the game's do-nothing package: his follow package brought him straight back in) till nobody's
		// left in the shop for him to follow, or you leave
		std::vector<RE::FormID> g_keptOut;

		void LetBackIn()
		{
			for (const auto id : g_keptOut) {
				auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
				auto* proc = a ? a->GetActorRuntimeData().currentProcess : nullptr;
				if (proc && proc->currentPackage.package && proc->currentPackage.package->GetFormID() == 0x000654E2) {
					a->EvaluatePackage(false, false);  // (back to their own plans: following whoever they guard)
				}
			}
			if (!g_keptOut.empty()) {
				Log(fmt::format("{} kept outside let go", g_keptOut.size()));
			}
			g_keptOut.clear();
		}

		bool WrongSex(RE::Actor* a_a, int a_who)
		{
			auto* npc = a_a ? a_a->GetActorBase() : nullptr;
			auto* race = a_a ? a_a->GetRace() : nullptr;
			return a_who != 0 && npc && race && race->HasKeywordString("ActorTypeNPC") && (a_who == 1) != (npc->GetSex() == RE::SEX::kFemale);
		}

		// One of the Immersive Wenches' (or another wench mod's): by the plugin they or their base, the leveled list's
		// base, the face they wear, or one of their factions come from ("Immersive Wenches.esp"), or by name. They keep to
		// taverns by their own plans: never customers, and never let in (they'd come, and stay)
		bool Wench(RE::Actor* a_a)
		{
			if (!a_a) {
				return false;
			}
			static std::unordered_map<RE::FormID, bool> s_seen;
			if (const auto it = s_seen.find(a_a->GetFormID()); it != s_seen.end()) {
				return it->second;
			}
			auto lower = [](std::string_view a_s) {
				std::string s(a_s);
				std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return s;
			};
			auto fromWenches = [&](const RE::TESForm* a_f) {
				if (!a_f) {
					return false;
				}
				// (each plugin it's in, by the list itself: GetFile(i) past the end gives the last again, never none: walked
				// with it till none, the game froze for good)
				const auto* files = a_f->sourceFiles.array;
				if (!files) {
					return false;
				}
				for (auto* file : *files) {
					if (file && lower(file->GetFilename()).find("wench") != std::string::npos) {
						return true;
					}
				}
				return false;
			};
			bool        is = fromWenches(a_a);
			auto*       npc = a_a->GetActorBase();
			const char* nm = a_a->GetDisplayFullName();
			is = is || (nm && lower(nm).find("wench") != std::string::npos);
			if (!is && npc) {
				is = fromWenches(npc) || fromWenches(npc->faceNPC);
				if (auto* lvl = a_a->extraList.GetByType<RE::ExtraLeveledCreature>(); !is && lvl) {
					is = fromWenches(lvl->originalBase) || fromWenches(lvl->templateBase);
				}
				for (const auto& fr : static_cast<RE::TESActorBaseData*>(npc)->factions) {
					if (is) {
						break;
					}
					is = fromWenches(fr.faction);
				}
			}
			s_seen[a_a->GetFormID()] = is;
			if (is) {
				Log(fmt::format("{} ({:08X}) is a wench (a wench mod's): never a customer, never let in", nm ? nm : "?", a_a->GetFormID()));
			}
			return is;
		}

		// an animal (a customer's dog): no people's race (yours are let in: your teammates aren't checked)
		bool Animal(RE::Actor* a_a)
		{
			auto* race = a_a ? a_a->GetRace() : nullptr;
			return race && !race->HasKeywordString("ActorTypeNPC");
		}

		// One of yours: following you now (a teammate, CurrentFollowerFaction, your summons), or a follower of yours
		// told to wait (the game's WaitingForPlayer: some follower mods take them out of the teammates while they wait).
		// Never put out of the shop
		bool Yours(RE::Actor* a_a)
		{
			static auto* s_current = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);  // Skyrim.esm: CurrentFollowerFaction
			if (!a_a) {
				return false;
			}
			return a_a->IsPlayerTeammate() || a_a->IsCommandedActor() || (s_current && a_a->IsInFaction(s_current)) ||
			       a_a->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWaitingForPlayer) > 0.0f;
		}

		void KeepOutWrongSex(Shops::Shop& a_s, float a_dt)
		{
			static float s_check = 0.0f;
			if ((s_check += a_dt) < 1.0f) {
				return;
			}
			s_check = 0.0f;
			const int who = Config::Get().customerSex;
			auto*     player = RE::PlayerCharacter::GetSingleton();
			auto*     pl = RE::ProcessLists::GetSingleton();
			auto*     room = player ? player->GetParentCell() : nullptr;
			if (!pl || !room || !room->IsInteriorCell()) {
				LetBackIn();  // (you've left the shop)
				return;
			}
			std::vector<RE::Actor*> out;
			for (auto& h : pl->highActorHandles) {
				auto  ptr = h.get();
				auto* a = ptr.get();
				// (and anyone else: nobody but customers, your hands and your own is in the shop's room. Someone come in on
				// their own, or back in after their visit by their own plans (the Immersive Wenches' wenches, who keep to
				// any tavern they're in, stayed in yours for good), is put back outside)
				if (!a || a->IsPlayerRef() || a->GetParentCell() != room || a->IsDead() || IsCustomer(a) || Staff::IsHired(a) ||
					Workshop::IsMannequin(a) || Bard::Is(a) || Cook::Is(a)) {
					continue;
				}
				if (Yours(a)) {
					continue;  // (a follower of yours, waiting or not)
				}
				out.push_back(a);
			}
			for (auto* a : out) {
				const bool again = std::find(g_keptOut.begin(), g_keptOut.end(), a->GetFormID()) != g_keptOut.end();
				spdlog::info(fmt::format("{} ({:08X}) came in{}, but {}: put back outside and held there",
					a->GetDisplayFullName() ? a->GetDisplayFullName() : "?", a->GetFormID(), again ? " again" : "",
					Animal(a) ? "no animals in the shop" : Wench(a) ? "no wenches" : WrongSex(a, who) ? (who == 1 ? "it's women only" : "it's men only") : "only customers come in"));
				Shops::GoOutside(a_s, a);
				if (!again) {
					g_keptOut.push_back(a->GetFormID());
				}
			}
			// held where they are outside, every check (their own package put back: they'd follow her in again)
			for (const auto id : g_keptOut) {
				if (auto* a = RE::TESForm::LookupByID<RE::Actor>(id); a && !a->IsDead()) {
					HoldStill(a);
				}
			}
		}

		bool Eligible(RE::Actor* a_a)
		{
			if (!a_a || a_a->IsPlayerRef() || a_a->IsDead() || a_a->IsChild() || a_a->IsPlayerTeammate() || a_a->IsCommandedActor() ||
				a_a->IsInCombat() || a_a->IsGuard() || a_a->IsOnMount() || a_a->IsDisabled()) {
				return false;
			}
			if (!Config::Get().allowEssential && a_a->IsEssential()) {
				return false;
			}
			if (Workshop::IsMannequin(a_a)) {
				return false;
			}
			if (Wench(a_a)) {
				return false;  // (the Immersive Wenches': they keep to taverns, and stayed in yours)
			}
			if (Bard::Is(a_a) || Cook::Is(a_a)) {
				return false;  // (the tavern's bard, playing; its cook, in the kitchen)
			}
			if (Guarding(a_a)) {
				return false;  // (someone's bodyguard: they stay with them)
			}
			auto* race = a_a->GetRace();
			if (!race || !race->HasKeywordString("ActorTypeNPC")) {
				return false;
			}
			if (const int who = Config::Get().customerSex; who != 0) {
				auto* npc = a_a->GetActorBase();
				const bool female = npc && npc->GetSex() == RE::SEX::kFemale;
				if ((who == 1) != female) {
					return false;  // (Settings: women only, or men only)
				}
			}
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player && a_a->IsHostileToActor(player)) {
				return false;
			}
			// friendly folk only: no bandits, Forsworn, necromancers... (their factions are your enemies, and they
			// attack on sight: aggressive, where townsfolk aren't; not yet fighting, they weren't counted hostile)
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player && a_a->GetFactionReaction(player) == RE::FIGHT_REACTION::kEnemy) {
				return false;
			}
			if (auto* av = a_a->AsActorValueOwner(); av && av->GetActorValue(RE::ActorValue::kAggression) >= 1.0f) {
				return false;
			}
			// bandits a mod sets walking the roads peaceably (named "Bandit (Traveler)", not your enemies yet, and taken
			// away again by it after): in the bandits' faction, or named so, they're no customers
			// (and the Forsworn the same: a mod's, walking the roads and come in to shop)
			static auto* s_bandits = RE::TESForm::LookupByID<RE::TESFaction>(0x0001BCC0);   // Skyrim.esm: BanditFaction
			static auto* s_forsworn = RE::TESForm::LookupByID<RE::TESFaction>(0x00043599);  // Skyrim.esm: ForswornFaction
			if ((s_bandits && a_a->IsInFaction(s_bandits)) || (s_forsworn && a_a->IsInFaction(s_forsworn))) {
				return false;
			}
			if (const char* n = a_a->GetDisplayFullName();
				n && (std::string_view(n).find("Bandit") != std::string_view::npos || std::string_view(n).find("Forsworn") != std::string_view::npos)) {
				return false;
			}
			if (g_recent.count(a_a->GetFormID()) || IsCustomer(a_a) || OnQuest(a_a) || Staff::IsHired(a_a)) {
				return false;
			}
			return true;
		}

		// someone the word of the shop has reached: handed a flyer, or in a town or place they were handed out in
		bool HeardOf(const Shops::Shop& a_s, RE::Actor* a_a)
		{
			if (!Config::Get().flyers || !a_a || (a_s.known.empty() && a_s.reach.empty())) {
				return false;
			}
			if (std::find(a_s.known.begin(), a_s.known.end(), a_a->GetFormID()) != a_s.known.end()) {
				return true;
			}
			auto* town = Flyers::TownOf(a_a->GetCurrentLocation());
			return town && std::any_of(a_s.reach.begin(), a_s.reach.end(), [&](const Shops::Shop::Reach& r) { return r.loc == town->GetFormID() && Shops::Reached(r); });
		}

		// an unknown shop's walk-in (sim::Unknown): the game day the last one came, each shop's
		std::map<int, int> g_walkInDay;

		// What kind of customer someone is, from who they are: their trade (the game's job factions), their guild,
		// their people, what they wear. Nothing to tell by: none (by chance, as they come in)
		std::optional<sim::CustomerKind> KindOf(RE::Actor* a_a)
		{
			using K = sim::CustomerKind;
			if (!a_a) {
				return std::nullopt;
			}
			auto in = [&](std::initializer_list<RE::FormID> a_ids) {
				for (const auto id : a_ids) {
					if (auto* f = RE::TESForm::LookupByID<RE::TESFaction>(id); f && a_a->IsInFaction(f)) {
						return true;
					}
				}
				return false;
			};
			auto* race = a_a->GetRace();
			const RE::FormID rid = race ? race->GetFormID() : 0;
			if (rid == 0x00013745 || rid == 0x00088845 || in({ 0x000EB091 })) {  // Khajiit (and vampire), KhajiitCaravanFaction
				return K::Khajiit;
			}
			if (in({ 0x00050920, 0x00050922 })) {  // JobJarlFaction, JobStewardFaction
				return K::Noble;
			}
			// JobBlacksmithFaction, JobMinerFaction, JobFletcherFaction, JobTrainerSmithingFaction
			if (in({ 0x0005091D, 0x00051597, 0x00051592, 0x000E3A50 })) {
				return K::Smith;
			}
			// JobApothecaryFaction, JobCourtWizardFaction, JobSpellFaction, JobPriestFaction, JobBardFaction,
			// BardSingerFaction, JobTrainerAlchemyFaction, JobTrainerEnchantingFaction, JobOrcWiseWomanFaction
			if (in({ 0x0005091C, 0x0005091E, 0x00050921, 0x0005159A, 0x00053514, 0x000CF8F9, 0x000E3A56, 0x000E3A5B, 0x0005159C })) {
				return K::Scholar;
			}
			// CompanionsFaction, CollegeofWinterholdFaction, ThievesGuildFaction, DarkBrotherhoodFaction,
			// PotentialHireling, CaravanGuard
			if (in({ 0x00048362, 0x0001F259, 0x00029DA9, 0x0001BDB3, 0x000BCC9A, 0x00072FE9 })) {
				return K::Adventurer;
			}
			// what they wear: fine clothes (ClothingRich), or armor (a light or heavy cuirass: guards never shop)
			if (auto* body = a_a->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody)) {
				auto has = [&](RE::FormID a_kw) {
					auto* kw = RE::TESForm::LookupByID<RE::BGSKeyword>(a_kw);
					return kw && body->HasKeyword(kw);
				};
				if (has(0x000A865D)) {  // ClothingRich
					return K::Noble;
				}
				if (has(0x0006BBD3) || has(0x0006BBD2)) {  // ArmorLight, ArmorHeavy
					return K::Adventurer;
				}
			}
			// JobFarmerFaction, JobLumberjackFaction, JobHostlerFaction, JobMiscFaction, JobStreetVendorFaction,
			// JobInnServer, JobCarriageFaction, JobAnimalTrainerFaction; or in poor clothes (ClothingPoor)
			if (in({ 0x00051591, 0x00051595, 0x00051593, 0x00051599, 0x0007F6BE, 0x000DEE93, 0x000DDDA8, 0x0009A7A7 })) {
				return K::Local;
			}
			if (auto* body = a_a->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody)) {
				if (auto* kw = RE::TESForm::LookupByID<RE::BGSKeyword>(0x000A865C); kw && body->HasKeyword(kw)) {
					return K::Local;
				}
			}
			return std::nullopt;
		}

		RE::Actor* PickSomeone(Shops::Shop& a_s)
		{
			auto* pl = RE::ProcessLists::GetSingleton();
			if (!pl) {
				return nullptr;
			}
			// unknown yet (under "Known in town"): those the word reached, and one other a day; no flyers out, and
			// that one's all
			a_s.state.flyers = Config::Get().flyers;
			const int today = static_cast<int>(std::floor(World::Hours() / 24.0));
			const bool unknown = sim::Unknown(a_s.state);
			const bool walkIn = !unknown || g_walkInDay[a_s.id] != today;
			const float r = walkIn ? Config::Get().searchRadius : 0.0f;
			std::vector<RE::Actor*> pool;
			auto consider = [&](RE::BSTArray<RE::ActorHandle>& a_list, bool a_mustBeNear) {
				for (auto& h : a_list) {
					auto  ptr = h.get();
					auto* a = ptr.get();
					if (!a) {
						continue;
					}
					auto* ws = a->GetWorldspace();
					const bool isNear = ws && ws->GetFormID() == a_s.worldspace && World::Dist2D(a->GetPosition(), a_s.pos) < r;
					// (from further off: the word reached them, flyers in hand)
					if (!isNear && !HeardOf(a_s, a)) {
						continue;
					}
					(void)a_mustBeNear;
					if (Eligible(a)) {
						pool.push_back(a);
					}
				}
			};
			// in the shop's room, the town outside isn't loaded: anyone whose last known place is near the door counts
			consider(pl->highActorHandles, true);
			consider(pl->middleHighActorHandles, true);
			consider(pl->middleLowActorHandles, true);
			consider(pl->lowActorHandles, true);
			// and the town's persistent people, who are kept in the worldspace's persistent cell wherever they are
			{
				auto* ws = RE::TESForm::LookupByID<RE::TESWorldSpace>(a_s.worldspace);
				if (auto* pc = ws ? ws->persistentCell : nullptr) {
					pc->ForEachReference([&](RE::TESObjectREFR* a_ref) {
						auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr;
						if (a && (World::Dist2D(a->GetPosition(), a_s.pos) < r || HeardOf(a_s, a)) && std::find(pool.begin(), pool.end(), a) == pool.end() && Eligible(a)) {
							pool.push_back(a);
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
			}
			// and the word of it, gone round: those handed a flyer, and the people of the places they went (in those
			// places' worldspaces, kept there wherever they are)
			if (Config::Get().flyers) {
				auto add = [&](RE::Actor* a) {
					if (a && std::find(pool.begin(), pool.end(), a) == pool.end() && Eligible(a)) {
						pool.push_back(a);
					}
				};
				for (const auto id : a_s.known) {
					add(RE::TESForm::LookupByID<RE::Actor>(id));
				}
				std::set<RE::FormID> worlds;
				for (const auto& r : a_s.reach) {
					if (r.world && r.world != a_s.worldspace && Shops::Reached(r)) {
						worlds.insert(r.world);
					}
				}
				for (const auto w : worlds) {
					auto* ws = RE::TESForm::LookupByID<RE::TESWorldSpace>(w);
					if (auto* pc = ws ? ws->persistentCell : nullptr) {
						pc->ForEachReference([&](RE::TESObjectREFR* a_ref) {
							if (auto* a = a_ref ? a_ref->As<RE::Actor>() : nullptr; a && HeardOf(a_s, a)) {
								add(a);
							}
							return RE::BSContainer::ForEachResult::kContinue;
						});
					}
				}
			}
			if (pool.empty()) {
				return nullptr;
			}
			if (unknown) {
				// one the word reached first; else today's walk-in
				std::vector<RE::Actor*> heard;
				for (auto* a : pool) {
					if (HeardOf(a_s, a)) {
						heard.push_back(a);
					}
				}
				if (!heard.empty()) {
					return heard[g_rng() % heard.size()];
				}
				g_walkInDay[a_s.id] = today;
				spdlog::info("Customers at {}: unknown yet (reputation {:.1f}): today's walk-in", a_s.name, a_s.state.reputation);
			}
			// weighed by how drawn their kind is to this shop (nobles to a jeweller's, smiths to a smithy); someone
			// whose kind can't be told, as any
			std::vector<float> w;
			w.reserve(pool.size());
			for (auto* a : pool) {
				const auto k = KindOf(a);
				w.push_back(k ? sim::KindAppeal(a_s.state, *k) : 1.0f);
			}
			std::discrete_distribution<std::size_t> d(w.begin(), w.end());
			return pool[d(g_rng)];
		}

		// sent home: looked at again a moment later (a move between cells can leave someone with no 3D: there, but
		// invisible, by the door). Still none with you near: off and on again, which loads it fresh
		struct Recheck
		{
			RE::FormID actor = 0;
			float      in = 0.0f;
			int        step = 0;  // 0: look; 1: turned off, on again next
		};
		std::vector<Recheck> g_recheck;

		void RecheckTick(float a_dt)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			for (auto it = g_recheck.begin(); it != g_recheck.end();) {
				if ((it->in -= a_dt) > 0.0f) {
					++it;
					continue;
				}
				auto* a = RE::TESForm::LookupByID<RE::Actor>(it->actor);
				auto* cell = a ? a->GetParentCell() : nullptr;
				if (!a || a->IsDead() || !player) {
					it = g_recheck.erase(it);
					continue;
				}
				if (it->step == 1) {
					a->Enable(false);
					Log(fmt::format("{}: on again (loaded fresh)", a->GetDisplayFullName() ? a->GetDisplayFullName() : "?"));
					it = g_recheck.erase(it);
					continue;
				}
				const bool nearYou = cell && cell->IsAttached() && a->GetPosition().GetDistance(player->GetPosition()) < 4000.0f;
				if (nearYou && !a->IsDisabled() && (!a->Is3DLoaded() || !a->Get3D())) {
					Log(fmt::format("{}: sent home with no 3D (invisible): off and on again", a->GetDisplayFullName() ? a->GetDisplayFullName() : "?"));
					a->Disable();
					it->step = 1;
					it->in = 0.2f;
					++it;
					continue;
				}
				it = g_recheck.erase(it);
			}
		}

		void Forget(Visitor& a_v)
		{
			World::Remove(World::ByID(a_v.marker));
			a_v.marker = 0;
		}

		void PayUp(Visitor& a_v, Shops::Shop& a_s);
		bool HandIn(const Shops::Shop& a_s);
		bool YouServe(const Shops::Shop& a_s);
		bool TavernOrder(Visitor& a_v, Shops::Shop& a_s);
		bool WillOrder(Visitor& a_v, Shops::Shop& a_s);

		void TakeTorches(RE::Actor* a_a, Visitor& a_v)
		{
			if (!a_a) {
				return;
			}
			for (const bool left : { true, false }) {
				if (auto* held = a_a->GetEquippedObject(left); held && held->Is(RE::FormType::Light)) {
					if (auto* eq = RE::ActorEquipManager::GetSingleton()) {
						eq->UnequipObject(a_a, held->As<RE::TESBoundObject>(), nullptr, 1, nullptr, false, true, false, true);
					}
				}
			}
			for (const auto& [obj, data] : a_a->GetInventory([](RE::TESBoundObject& a_o) { return a_o.Is(RE::FormType::Light); })) {
				if (data.first > 0) {
					a_v.torches.push_back({ obj->GetFormID(), data.first });
					a_a->RemoveItem(obj, data.first, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
				}
			}
		}

		void GiveTorches(RE::Actor* a_a, Visitor& a_v)
		{
			if (a_a) {
				for (const auto& [id, n] : a_v.torches) {
					if (auto* obj = RE::TESForm::LookupByID<RE::TESBoundObject>(id); obj && n > 0) {
						a_a->AddObjectToContainer(obj, nullptr, n, nullptr);
					}
				}
			}
			a_v.torches.clear();
		}

		void SendHome(Visitor& a_v)
		{
			const Who who(ActorOf(a_v));
			GiveTorches(ActorOf(a_v), a_v);
			if (!a_v.owed.empty()) {
				if (auto* s = Shops::ById(a_v.shop)) {
					PayUp(a_v, *s);  // (sent home with things not yet paid for: paid all the same)
				}
			}
			auto* actor = ActorOf(a_v);
			auto* home = World::ByID(a_v.home);
			Hold(actor, false);
			if (actor && a_v.interior && home) {
				actor->MoveTo(home);
				g_recheck.push_back({ actor->GetFormID(), 1.5f, 0 });  // (their 3D: looked at again in a moment)
			}
			if (actor) {
				actor->EvaluatePackage(true, false);
			}
			Forget(a_v);
			World::Remove(home);
			a_v.home = 0;
		}

		RE::TESObjectREFR* ExitDoor(const Shops::Shop& a_s)
		{
			const auto* f = Shops::Forms(a_s.kind);
			return f ? World::ByID(World::Ours(f->exitDoor)) : nullptr;
		}

		void Arrive(Shops::Shop& a_s, RE::Actor* a_a)
		{
			const Who who(a_a);
			Visitor v;
			v.actor = a_a->GetFormID();
			v.shop = a_s.id;
			v.interior = true;
			// what they're after, by who they are (their trade, guild, people, clothes); can't be told: by chance
			const auto kind = KindOf(a_a);
			v.wants = sim::MakeCustomer(a_s.state, kind ? *kind : sim::RollKind(a_s.state, g_rng), g_rng);
			if (Config::Get().logCustomers) {
				spdlog::info("[customers] {} is a {}{}", g_who, sim::CustomerName(v.wants.kind), kind ? "" : " (by chance: nothing to tell by)");
			}
			auto* xm = World::XMarker();
			if (v.interior) {
				// where they were, to go back to; then in through the door, out of sight of the street
				auto* home = World::Place(a_a, xm, true);
				const auto* f = Shops::Forms(a_s.kind);
				auto*       entry = f ? World::ByID(World::Ours(f->entry)) : nullptr;
				if (!home || !entry) {
					World::Remove(home);
					return;
				}
				v.home = home->GetFormID();
				a_a->MoveTo(entry);
				Hold(a_a, true);  // (in, and staying: not straight back out to what they were doing)
				if (auto* door = ExitDoor(a_s)) {
					RE::BGSOpenCloseForm::SetOpenState(door, true, false);
					v.closeDoorIn = 2.5f;
				}
				auto* marker = World::Place(entry, xm, false);
				v.marker = marker ? marker->GetFormID() : 0;
			} else {
				auto* marker = World::Place(a_a, xm, false);
				v.marker = marker ? marker->GetFormID() : 0;
			}
			if (!v.marker) {
				SendHome(v);
				return;
			}
			// which shelves they'll look at: a few that have something on them, in a random order
			std::vector<RE::FormID> shelves;
			// where goods are put out (the furniture each stands on, or the thing itself)
			for (const auto& g : a_s.goods) {
				// (a good on a chest or barrel: they come to the good, never the chest. A glass display case is a
				// container too, but it's what they look into)
				auto*            on = g.on ? World::ByID(g.on) : nullptr;
				auto*            onBase = on ? on->GetBaseObject() : nullptr;
				const bool       chest = onBase && onBase->Is(RE::FormType::Container) && onBase->GetName() && *onBase->GetName() &&
				                   !Display::HasLid(on);
				const RE::FormID at = g.on && !chest ? g.on : g.ref;
				if (Shops::Private(a_s, g.ref) || Shops::Private(a_s, g.on)) {
					continue;  // (the hands' own, past a Staff Door or on their furniture)
				}
				// (decor, a light, a seat: for show, never somewhere to shop. A good on a hung wall piece downstairs had
				// customers walking to it to shop, up the stairs)
				if (const auto* e = on ? CatalogEntryOf(on) : nullptr;
					e && (e->cat == EspIds::Cat::Decor || e->cat == EspIds::Cat::Outdoor || e->cat == EspIds::Cat::Light || e->cat == EspIds::Cat::Seat)) {
					continue;
				}
				if (World::ByID(at) && std::find(shelves.begin(), shelves.end(), at) == shelves.end()) {
					shelves.push_back(at);
				}
			}
			// the shop's barrels, chests and sacks with something in them (its Shop Chest not among them, nor a crate):
			// looked in too
			{
				std::vector<Shops::Stack> stacks;
				Shops::Stock(a_s, stacks);
				for (const auto& st : stacks) {
					if (!st.good && st.shelf && World::ByID(st.shelf) && LookedAt(st) && std::find(shelves.begin(), shelves.end(), st.shelf) == shelves.end()) {
						shelves.push_back(st.shelf);
					}
				}
			}
			if (Display::kLayout) {
				for (const auto id : a_s.furniture) {
					auto* r = World::ByID(id);
					auto* base = r ? r->GetBaseObject() : nullptr;
					if (base && base->Is(RE::FormType::Container) && !IsCrate(r) && !Goods::IsShopChest(r) && !IsCounter(r) && Shops::ForSale(r) && !Shops::Private(a_s, id) &&
						!r->GetInventory().empty() &&
						std::find(shelves.begin(), shelves.end(), id) == shelves.end()) {
						shelves.push_back(id);
					}
				}
			}
			// (the Blacksmith, the Alchemy: customers keep to the ground floor, the shelves upstairs none of theirs; the hand goes up)
			if (GroundFloorOnly(a_s.kind)) {
				std::erase_if(shelves, [](RE::FormID a_id) {
					auto* r = World::ByID(a_id);
					return r && PieceFloorZ(r) - g_floorZ > 120.0f;
				});
			}
			std::shuffle(shelves.begin(), shelves.end(), g_rng);
			// a browse, not an errand: two to five shelves (as many as there are), each once
			shelves.resize((std::min)(shelves.size(), static_cast<std::size_t>(2 + g_rng() % 4)));
			v.plan = shelves;
			// The tavern, a hand at its counter (or you, serving): no shelves. Up to the counter to ask for what they'll
			// have, brought from the Shop Chest; paid for there, then sat at a table with it
			if (v.interior && a_s.kind == sim::ShopKind::Tavern && (HandIn(a_s) || YouServe(a_s)) && TavernOrder(v, a_s)) {
				v.plan.clear();
				// (not always straight up to ask: a third do; the rest about the room a while first, stood here and
				// there, or sat at a table, 20 s to a minute, then up to the counter)
				if (const auto roll = g_rng() % 100; roll >= 35) {
					v.lingerFor = std::uniform_real_distribution<float>(20.0f, 60.0f)(g_rng);
					v.sitFirst = roll >= 70;
				}
			}
			// straight to the first shelf (a few seconds' looking round first had them stand at the door, turned back to it)
			v.phase = Phase::Walking;
			v.wander = 0.0f;
			v.after = Phase::Browsing;
			v.path.clear();  // (an empty path: the next stop's planned on the next tick)
			g_recent.insert(v.actor);
			g_recentAt.push_back({ World::Hours(), v.actor });
			const char* n = a_a->GetDisplayFullName();
			Log(fmt::format("{} ({}) comes in, {} gold, {} shelves to look at", n ? n : "?", sim::CustomerName(v.wants.kind), v.wants.purse, v.plan.size()));
			const bool inside = v.interior;
			TakeTorches(a_a, v);
			g_visitors.push_back(std::move(v));
			// the hand at the counter, a word to them as they come in ("Let me know if you see anything you like."; the
			// tavern's: "Come on in. Just stoked the fire...")
			if (inside && HandIn(a_s) && g_chatClock - g_handSaid > 20.0f) {
				if (auto* hand = Staff::HandAtCounter(a_s.id);
					hand && ChatLine(hand, a_s.kind == sim::ShopKind::Tavern ? EspIds::ChatPool::WelcomeTavern : EspIds::ChatPool::Welcome, 0.45f)) {
					g_handSaid = g_chatClock;
				}
			}
		}

		// Next stop: a shelf, the counter, or the way out
		// what they'd take of these, if made to choose: what they want most, the cheapest of those
		[[maybe_unused]] const sim::StockItem* Favourite(const Visitor& a_v, const std::vector<sim::StockItem>& a_items, float a_markup)
		{
			const sim::StockItem* best = nullptr;
			for (const auto& it : a_items) {
				if (it.count <= 0) {
					continue;
				}
				if (!best) {
					best = &it;
					continue;
				}
				const float wi = a_v.wants.want[static_cast<int>(it.cat)], wb = a_v.wants.want[static_cast<int>(best->cat)];
				if (wi > wb + 0.001f || (std::fabs(wi - wb) <= 0.001f && sim::PriceOf(it.value, a_markup) < sim::PriceOf(best->value, a_markup))) {
					best = &it;
				}
			}
			return best;
		}

		// Where one pays: across the Hired Counter from the hand (her spot mirrored over it)
		bool PayRef(const Shops::Shop& a_s, sim::Vec2& a_ref)
		{
			RE::NiPoint3 hand;
			sim::Vec2    cc{};
			float        hx, hy, yaw;
			if (auto* pc = Staff::PayCounter(a_s.id, hand); pc && Footprint(pc, cc, hx, hy, yaw)) {
				const float dx = hand.x - cc.x, dy = hand.y - cc.y;
				if (std::hypot(dx, dy) > 10.0f) {
					a_ref = { cc.x - dx, cc.y - dy, cc.z };
					return true;
				}
			}
			return false;
		}

		// Who pays next, for the whole shop at once. Nobody's turn while someone has it (called, and paying or on their way,
		// or paid and not yet a step off the counter's front, up to 15 s), nor for two seconds after someone's paid (they
		// turn and walk off first). Then, of those waiting in the counter's area, the one nearest the counter (up or down
		// the stairs counted) is called up. One called who doesn't get there (stuck, 40 s) waits again, and the next is called
		void CallToPay(Shops::Shop& a_s)
		{
			sim::Vec2  ref{};
			const bool haveRef = PayRef(a_s, ref);
			auto       toCounter = [&](const Visitor& o) {
				auto* oa = ActorOf(o);
				if (!oa) {
					return 1e9f;
				}
				if (!haveRef) {
					return 0.0f;
				}
				const auto p = oa->GetPosition();
				return std::hypot(std::hypot(p.x - ref.x, p.y - ref.y), p.z - ref.z);
			};
			const auto paidAt = g_paidAt.find(a_s.id);
			const bool justPaid = paidAt != g_paidAt.end() && g_chatClock - paidAt->second < 2.0f;
			bool       busy = false;
			for (auto& o : g_visitors) {
				if (o.shop != a_s.id || !o.called) {
					continue;
				}
				auto*       oa = ActorOf(o);
				const char* nm = oa ? oa->GetDisplayFullName() : nullptr;
				if (o.paid) {
					o.called = false;  // (paid: the next one's turn, 2 s on)
					continue;
				}
				if (!oa || o.phase == Phase::Leaving || o.after == Phase::Leaving) {
					o.called = false;
					continue;
				}
				if (o.phase != Phase::Paying && g_chatClock - o.calledAt > 40.0f) {
					Log(fmt::format("{}: called up to pay, and not at the counter in 40 s: waits again, and the next is called", nm && *nm ? nm : "?"));
					o.called = false;
					o.queueing = true;
					o.lineSince = -1.0f;
					o.payFrom = g_chatClock;  // (to the back: their wait counted afresh, the others called first)
					o.inLine = false;
					if (o.phase == Phase::Walking && !o.aside) {
						o.phase = Phase::Wandering;
						o.wander = 0.0f;
						o.path.clear();
					}
					continue;
				}
				// Like traffic at a crossing: one called from across the room, while another who wants to pay stands at
				// the counter already, waits; the one there goes first. (Called, they'd walked the length of the shop
				// past the one stood waiting by the hand)
				if (o.phase != Phase::Paying && !o.aside) {
					const float mine = toCounter(o);
					bool        nearer = false;
					for (const auto& q : g_visitors) {
						if (&q != &o && q.shop == a_s.id && !q.called && !q.paid && q.bought > 0 && q.queueing && q.phase != Phase::Leaving &&
							q.after != Phase::Leaving) {
							const float d = toCounter(q);
							if (d < 250.0f && d < mine - 200.0f) {
								nearer = true;
								break;
							}
						}
					}
					if (nearer) {
						Log(fmt::format("{}: called up to pay, {:.0f} off, and another waits at the counter: they go first", nm && *nm ? nm : "?", mine));
						o.called = false;
						o.queueing = true;
						if (o.phase == Phase::Walking) {
							o.phase = Phase::Wandering;
							o.wander = 0.0f;
							o.path.clear();
						}
						continue;
					}
				}
				busy = true;
			}
			if (busy || justPaid) {
				return;
			}
			// The one before done with the counter: paid, and stepped away from it (2.5 m off), before the next is called
			// up (else the next came up while they still stood there, the two of them at the counter at once). Up to 15 s
			// after paying: one who stays put there doesn't hold the counter for good
			if (haveRef && paidAt != g_paidAt.end() && g_chatClock - paidAt->second < 15.0f) {
				for (const auto& o : g_visitors) {
					if (o.shop != a_s.id || !o.paid || o.phase == Phase::Seated) {
						continue;
					}
					if (toCounter(o) < 250.0f) {
						return;
					}
				}
			}
			Visitor* next = nullptr;
			float    best = 0.0f;
			for (auto& o : g_visitors) {
				if (o.shop != a_s.id || o.called || o.paid || o.bought <= 0 || !o.queueing || o.phase == Phase::Leaving || o.after == Phase::Leaving) {
					continue;
				}
				// (the nearest the counter first, as traffic goes: the one at it before one across the room. Only one who's
				// waited a minute and a half goes ahead of those nearer: nobody waits on for ever)
				const bool  long_ = o.payFrom >= 0.0f && g_chatClock - o.payFrom > 90.0f;
				const float d = toCounter(o) - (long_ ? 100000.0f : 0.0f);
				// (as near as each other, the one in line longer)
				if (!next || d < best - 1.0f || (std::fabs(d - best) <= 1.0f && o.lineSince >= 0.0f && (next->lineSince < 0.0f || o.lineSince < next->lineSince))) {
					next = &o;
					best = d;
				}
			}
			if (!next) {
				return;
			}
			next->called = true;
			next->calledAt = g_chatClock;
			next->payTries = 0;
			auto*       na = ActorOf(*next);
			const char* nm = na ? na->GetDisplayFullName() : nullptr;
			Log(fmt::format("{}: {} ({:.0f} off): called up to pay", nm && *nm ? nm : "?", best < -50000.0f ? "waited longest" : "nearest the counter of those waiting", toCounter(*next)));
			// (looking round, or looking on at a shelf meanwhile, or on their way to one: up now; stepping aside for
			// someone: when they're back)
			if (!next->aside && (next->phase == Phase::Wandering || next->phase == Phase::Browsing ||
									(next->phase == Phase::Walking && (next->after == Phase::Wandering || next->after == Phase::Browsing)))) {
				next->looking = 0;
				next->browseFor = 0.0f;
				next->phase = Phase::Wandering;
				next->wander = 0.0f;
				next->path.clear();
			}
		}

		bool HandIn(const Shops::Shop& a_s);
		bool YouServe(const Shops::Shop& a_s);

		// a catalog piece's kind, by its base (none: not one of the catalog's)
		// A seat no one can be sat in: no way in to it (the game's Upperclass benches: their records have no entry points,
		// and nobody walked into them)
		bool Unsittable(const RE::TESObjectREFR* a_ref)
		{
			const auto* b = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!b || !b->Is(RE::FormType::Furniture)) {
				return true;  // (not furniture at all: nothing to sit in)
			}
			const auto id = b->GetFormID();
			return id == 0x00021374 || id == 0x00077078;  // Skyrim.esm UpperBench01, UpperBench02
		}

		bool CatalogCat(const RE::TESObjectREFR* a_ref, EspIds::Cat& a_cat)
		{
			auto* base = a_ref ? a_ref->GetBaseObject() : nullptr;
			if (!base) {
				return false;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && base->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					a_cat = e.cat;
					return true;
				}
			}
			return false;
		}

		// The tavern: a seat to eat at. Of the shop's chairs and benches with a table beside them (a metre and a half),
		// on their floor, free (nobody making for it or in it), the nearest they can walk to the front of: there,
		// to sit. False: none
		bool TakeSeat(Visitor& a_v, Shops::Shop& a_s, const sim::Vec2& a_from)
		{
			struct Cand
			{
				RE::FormID id;
				float      d;
			};
			std::vector<Cand>               seats;
			std::vector<RE::TESObjectREFR*> tables;
			for (const auto id : a_s.furniture) {
				auto*       r = World::ByID(id);
				EspIds::Cat c{};
				if (r && !r->IsDisabled() && CatalogCat(r, c) && c == EspIds::Cat::Table) {
					tables.push_back(r);
				}
			}
			for (const auto id : a_s.furniture) {
				auto*       r = World::ByID(id);
				EspIds::Cat c{};
				if (!r || r->IsDisabled() || !CatalogCat(r, c) || c != EspIds::Cat::Seat || std::fabs(r->GetPosition().z - a_from.z) > 100.0f || Unsittable(r)) {
					continue;
				}
				const bool byTable = std::any_of(tables.begin(), tables.end(), [&](RE::TESObjectREFR* t) {
					return World::Dist2D(t->GetPosition(), r->GetPosition()) < 150.0f && std::fabs(t->GetPosition().z - r->GetPosition().z) < 60.0f;
				});
				const bool taken = std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& o) { return &o != &a_v && o.seat == id; });
				if (byTable && !taken) {
					seats.push_back({ id, std::hypot(r->GetPosition().x - a_from.x, r->GetPosition().y - a_from.y) });
				}
			}
			std::sort(seats.begin(), seats.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
			auto* actor = ActorOf(a_v);
			{
				// (for the log: every seat, and why it's one or not)
				std::string all;
				int         nSeats = 0;
				for (const auto id : a_s.furniture) {
					auto*       r = World::ByID(id);
					EspIds::Cat c{};
					if (!r || !CatalogCat(r, c) || c != EspIds::Cat::Seat) {
						continue;
					}
					++nSeats;
					const auto rp = r->GetPosition();
					float      nearT = 1e9f;
					for (auto* t : tables) {
						nearT = (std::min)(nearT, World::Dist2D(t->GetPosition(), rp));
					}
					const bool listed = std::any_of(seats.begin(), seats.end(), [&](const Cand& k) { return k.id == id; });
					all += fmt::format(" {:08X} ({}) at {:.0f},{:.0f},{:.0f} facing {:.0f} deg, a table {:.0f} off{};", id,
						r->GetBaseObject() && r->GetBaseObject()->GetName() ? r->GetBaseObject()->GetName() : "?", rp.x, rp.y, rp.z, r->GetAngleZ() * 57.2958f,
						nearT, listed ? "" : r->IsDisabled() ? ": disabled" : Unsittable(r) ? ": no way in to sit (not one to sit in)" : std::fabs(rp.z - a_from.z) > 100.0f ? ": another floor" : nearT >= 150.0f ? ": no table by it" : ": taken");
				}
				Log(fmt::format("  seats: {} chair(s) and bench(es), {} table(s), {} free by a table:{}", nSeats, tables.size(), seats.size(), all));
			}
			for (const auto& c : seats) {
				auto*      r = World::ByID(c.id);
				const auto rp = r->GetPosition();
				const float yaw = r->GetAngleZ();
				// (by it: its front first, the way one sat in it faces; else its sides, its back. Near enough, the sit
				// package takes them the rest of the way. Its front only, a chair drawn up to a table had no way to it)
				for (const float turn : { 0.0f, 1.5708f, -1.5708f, 0.7854f, -0.7854f, 3.1416f }) {
					const float a = yaw + turn, out = turn == 0.0f ? 60.0f : 75.0f;
					bool        ok = false;
					const auto  spot = g_grid.NearestFree({ rp.x + std::sin(a) * out, rp.y + std::cos(a) * out, rp.z }, ok, 2);
					if (!ok || std::hypot(spot.x - rp.x, spot.y - rp.y) > 130.0f) {
						continue;
					}
					auto way = FindWay(a_v, a_from, spot);
					if (way.empty()) {
						Log(fmt::format("    {:08X}: from {:.0f} deg round it ({:.0f},{:.0f}): no way there", c.id, turn * 57.2958f, spot.x, spot.y));
						continue;
					}
					Log(fmt::format("    {:08X}: to it from {:.0f} deg round it, {:.0f},{:.0f} ({:.0f} off it), {} leg(s)", c.id, turn * 57.2958f, spot.x, spot.y,
						std::hypot(spot.x - rp.x, spot.y - rp.y), way.size()));
					a_v.seat = c.id;
					a_v.seatedFor = 0.0f;
					a_v.seatNudged = false;
					a_v.sat = 0.0f;
					a_v.mouthful = 0;
					a_v.standing = -1.0f;
					// (a drink a while, a meal longer, both longer still)
					const float lo = a_v.food > 0 && a_v.drinks > 0 ? 90.0f : a_v.food > 0 ? 60.0f : 30.0f;
					const float hi = a_v.food > 0 && a_v.drinks > 0 ? 120.0f : a_v.food > 0 ? 90.0f : 45.0f;
					a_v.sitFor = std::uniform_real_distribution<float>(lo, hi)(g_rng);
					a_v.path = std::move(way);
					NewWalk(a_v);
					a_v.looking = 0;
					a_v.phase = Phase::Walking;
					a_v.after = Phase::Seated;
					Log(fmt::format("{}: {} to eat and {} to drink: to a seat at a table ({:08X}), {:.0f} s there",
						actor && actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", a_v.food, a_v.drinks, c.id, a_v.sitFor));
					return true;
				}
			}
			return false;
		}

		// The tavern, in no hurry: a while about the room before asking at the counter. Sat at a table, if they'd sit
		// and one's free (up after, to ask); else somewhere on their floor to stand a while, away from the counter (not in
		// the way of whoever's asking), the door, and anyone else. False: nowhere (up to the counter now)
		bool Linger(Visitor& a_v, Shops::Shop& a_s, const sim::Vec2& a_from)
		{
			auto*       actor = ActorOf(a_v);
			const char* nm = actor && actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?";
			if (a_v.sitFirst) {
				a_v.sitFirst = false;  // (once: up from it, they ask)
				if (TakeSeat(a_v, a_s, a_from)) {
					a_v.idleSit = true;
					a_v.sitFor = (std::max)(a_v.lingerFor, 15.0f);
					Log(fmt::format("{}: in no hurry: sits a while first ({:.0f} s), then up to ask at the counter", nm, a_v.sitFor));
					return true;
				}
			}
			RE::NiPoint3                          handAt;
			auto*                                 counter = Staff::PayCounter(a_s.id, handAt);
			auto*                                 door = ExitDoor(a_s);
			const auto                            entry = EntryPoint(a_s);
			std::uniform_real_distribution<float> ang(0.0f, 6.2832f), dist(250.0f, 700.0f);
			for (int t = 0; t < 30; ++t) {
				const float a = ang(g_rng), d = dist(g_rng);
				bool        ok = false;
				const auto  spot = g_grid.NearestFree({ a_from.x + std::cos(a) * d, a_from.y + std::sin(a) * d, a_from.z }, ok, 2);
				if (!ok || std::fabs(spot.z - a_from.z) > 60.0f) {
					continue;
				}
				const RE::NiPoint3 sp(spot.x, spot.y, spot.z);
				if ((counter && World::Dist2D(counter->GetPosition(), sp) < 300.0f) || (door && World::Dist2D(door->GetPosition(), sp) < 350.0f) ||
					World::Dist2D(entry, sp) < 300.0f) {
					continue;
				}
				const bool crowded = std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& o) {
					auto* oa = &o != &a_v && o.shop == a_v.shop ? ActorOf(o) : nullptr;
					if (!oa) {
						return false;
					}
					const auto op = oa->GetPosition();
					return std::hypot(op.x - sp.x, op.y - sp.y) < 130.0f || (!o.path.empty() && std::hypot(o.path.back().x - sp.x, o.path.back().y - sp.y) < 130.0f);
				});
				if (crowded) {
					continue;
				}
				auto way = FindWay(a_v, a_from, spot);
				if (way.empty()) {
					continue;
				}
				a_v.path = std::move(way);
				NewWalk(a_v);
				a_v.looking = 0;
				a_v.facing.reset();
				a_v.phase = Phase::Walking;
				a_v.after = Phase::Wandering;
				a_v.wander = 0.0f;
				a_v.idleAt = (std::min)(std::uniform_real_distribution<float>(8.0f, 18.0f)(g_rng), a_v.lingerFor + 4.0f);
				Log(fmt::format("{}: in no hurry: about the room a while ({:.0f} s more), stood at {:.0f},{:.0f} for {:.0f} s", nm, a_v.lingerFor,
					spot.x, spot.y, a_v.idleAt));
				return true;
			}
			Log(fmt::format("{}: in no hurry, but nowhere free to stand about: up to the counter", nm));
			return false;
		}

		// up out of their seat (the sit package off, their linked ref cleared, held where they are again)
		void Unseat(Visitor& a_v, RE::Actor* a_a)
		{
			if (a_a) {
				if (a_v.mouthful) {
					a_a->NotifyAnimationGraph("IdleStop");
				}
				if (a_a->extraList.GetLinkedRef(nullptr)) {
					a_a->extraList.SetLinkedRef(nullptr, nullptr);
				}
				HoldStill(a_a);
				a_a->EvaluatePackage(true, false);
			}
			a_v.mouthful = 0;
		}

		// Something of the shop's in sight from where one would stand: a line from their eyes (or from their chest, for
		// something low down) to it meets it, or what's on it, or another of the shop's pieces, before any wall, floor or
		// ceiling. A wall between: not from there (one took things off a shelf through the wall, from the room beyond;
		// another off a shelf upstairs, from below)
		bool InSightOf(const RE::TESObjectREFR* a_r, const RE::NiPoint3& a_target, const sim::Vec2& a_spot, const RE::Actor* a_ignore)
		{
			auto clear = [&](float a_up) {
				const RE::NiPoint3 eye{ a_spot.x, a_spot.y, a_spot.z + a_up };
				World::Hit         hit;
				if (!World::Ray(eye, a_target, hit, a_ignore) || hit.fraction >= 0.98f) {
					return true;
				}
				if (hit.ref == a_r || (hit.ref && hit.ref->As<RE::Actor>())) {
					return true;
				}
				if (hit.ref) {
					auto* hb = hit.ref->GetBaseObject();
					if (hb && !hb->Is(RE::FormType::Static) && !hb->Is(RE::FormType::MovableStatic)) {
						return true;  // (goods on it, a piece of the shop's: not a wall)
					}
					if (CatalogEntryOf(hit.ref)) {
						return true;  // (another of the shop's pieces, beside it)
					}
				}
				return false;
			};
			return clear(110.0f) || clear(70.0f);
		}

		void PlanNext(Visitor& a_v, Shops::Shop& a_s)
		{
			a_v.aside = false;  // (planned afresh: no stepping aside to come back from)
			// (planned afresh on the way to a seat: it's given up, free for others. Kept, a seat by the door they'd been
			// turned back from was theirs for good, and sat at to eat later, the sitting-a-while-first still on them,
			// they'd have eaten nothing)
			if (a_v.seat && a_v.phase != Phase::Seated) {
				a_v.seat = 0;
				a_v.idleSit = false;
			}
			auto* actor = ActorOf(a_v);
			if (!actor) {
				a_v.phase = Phase::Leaving;
				return;
			}
			const auto from = V2(actor->GetPosition());
			auto       goToOnce = [&](RE::FormID a_ref, Phase a_after, int a_back = -2, int a_only = -1) -> bool {
                auto*     r = World::ByID(a_ref);
                sim::Vec2 c;
                float     hx, hy, yaw;
                if (!r || !Footprint(r, c, hx, hy, yaw)) {
                    return false;
                }
                c.z = PieceFloorZ(r);  // (the floor it's on, for which floor to stand on by it)
                // where the way there is worked out from: where they stand; on another floor from it (upstairs, our floor
                // plan's floors aren't joined by the stairs, and every side of everything downstairs had seemed out of
                // reach from up there: a counter's front given up, paid at its end), from the door if it's the ground
                // floor, else from the floor beside it; and then the game's own way there, up or down its stairs
                sim::Vec2  at = from;
                const bool otherFloor = (std::fabs(from.z - c.z) > 120.0f && std::fabs(from.z - g_floorZ) > 60.0f) || std::fabs(from.z - c.z) > 200.0f;
                // (the floor plan joining their floor and its, up or down its stairs: the way there from where they stand,
                // leg by leg. Handed to the game in one walk, it walked them down the stairs into the same spot and
                // stopped there, again and again: four of them stuck on the stairs)
                bool joined = false;
                if (otherFloor) {
                    bool       ok2 = false;
                    const auto beside = g_grid.NearestFree(c, ok2, 6);
                    if (ok2 && !FindWay(a_v, from, beside).empty()) {
                        joined = true;
                    } else {
                        at = std::fabs(c.z - g_floorZ) < 60.0f ? V2(EntryPoint(a_s)) : beside;
                    }
                }
                bool ok = false;
                if (a_v.stuckFor != a_ref) {
                    // (somewhere new: where they got stuck on the way to the last place is nothing to this one)
                    a_v.stuckAt.clear();
                    a_v.stuckWalks = 0;
                    a_v.stuckFor = 0;
                }
                // stuck twice already on our way there: the next time, the game's own way, straight there on its navmesh;
                // stuck that way too, ours again round every spot they've stuck at, and so on by turns
                auto ownWay = [&](const sim::Vec2& a_spot) {
                    // (never in a shop whose floor above isn't theirs: the game's own way took them up its stairs)
                    if (GroundFloorOnly(a_s.kind)) {
                        return;
                    }
                    if (a_v.stuckWalks >= 2 && a_v.stuckWalks % 2 == 0 && a_v.stuckFor == a_ref && !a_v.path.empty()) {
                        Log(fmt::format("  {:08X}: stuck {} times on the way there: the game's own way there this time", a_ref, a_v.stuckWalks));
                        a_v.path = { a_spot };
                    }
                };
                if (a_back == -2) {
                    a_back = BackOf(r);
                    // a counter: its back is where one stands behind it (away from the door), the hand's side
                    RE::NiPoint3 behind;
                    if (a_back < 0 && IsCounter(r) && Staff::CounterBehind(a_s, r, behind)) {
                        a_back = SideOf(r, behind);
                    }
                }
                a_v.facing.reset();
                sim::Vec2 spot{};
                if (a_only >= 0) {
                    // that side and no other (paying: across the counter from the hand, never round beside her). The one spot,
                    // not shifted off round someone standing there: shifted, it was straight behind the one paying, and the
                    // next stood there boxing them in (their turn's only when the spot's free: the line sees to that)
                    {
                        AvoidStuck stuck(a_v, at);
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, a_only);
                    }
                    if (!ok) {
                        AvoidStuck stuck(a_v, at);
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, a_only);
                    }
                    if (!ok) {
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, a_only);
                    }
                    a_v.path = ok ? FindWay(a_v, at, spot) : std::vector<sim::Vec2>{};
                    if (!ok || a_v.path.empty()) {
                        return false;
                    }
                    if (otherFloor) {
                        if (!OntoNavmesh(spot, 90.0f)) {
                            Log(fmt::format("  {:08X}: its front isn't on the navmesh (from another floor): not by the game's own way", a_ref));
                            return false;
                        }
                        if (joined) {
                            a_v.path.back() = spot;  // (down the floor plan's way, its end on the navmesh)
                        } else {
                            a_v.path = { spot };  // (from another floor: the game's own way there, down its stairs)
                        }
                    }
                    Log(fmt::format("  to {:08X}'s side {} (across from the hand): {:.0f},{:.0f}{}", a_ref, a_only, spot.x, spot.y,
                        !otherFloor ? "" : joined ? ", from another floor by the floor plan's way" : ", from another floor by the game's own way"));
                    ownWay(spot);
                    NewWalk(a_v);
                    a_v.facing = FacingFrom(yaw, a_only);
                    a_v.looking = a_ref;
                    a_v.phase = Phase::Walking;
                    a_v.after = a_after;
                    if (a_after == Phase::Paying) { a_v.payWalkFrom = g_chatClock; }
                    return true;
                }
                // Directly in front of it, at the middle of the face, out past it (never round an end, nor behind it).
                // Its front: the side opposite its back where that's known (a shelf's, a case's: against the wall; a
                // counter's: across from where one stands behind it). Else (a table) its long sides, the one opening
                // onto more floor first: a table against a wall, the side away from the wall; a square one, any side
                std::vector<int> sides;
                // A shelf, a cupboard, a case, a chest...: its front as its model has it (as the ledger's pictures
                // turn it to you: Placement::PicturePose), and that side only. Not round its ends: from an end in an
                // alcove they stood squeezed against the wall, and stuck
                bool frontOnly = false;
                if (auto* rb = r->GetBaseObject(); rb && !IsCounter(r) && !rb->Is(RE::FormType::Furniture)) {
                    float tl = 0.0f, rl = 0.0f, turn = 0.0f;
                    if (Placement::PicturePose(rb, tl, rl, turn) && std::fabs(tl) < 0.01f && std::fabs(rl) < 0.01f) {
                        const float a = 1.57079633f - turn;  // (its front's direction in its own axes)
                        const float fx = std::cos(a), fy = std::sin(a);
                        int         front = std::fabs(fy) >= std::fabs(fx) ? (fy > 0.0f ? 0 : 3) : (fx > 0.0f ? 1 : 2);
                        // The side that opens onto the room, whatever the model says: a shelf whose model's front is
                        // the side its open shelves aren't (or set down back to front) stood with that "front" to the
                        // wall, a gap behind it, and customers squeezed into the gap and took things off its back. Its
                        // front faces the floor: the side against a wall (or near it) never is, the side across from
                        // it opening onto the room is
                        const float here = g_grid.SideOpen(c, hx, hy, yaw, 30.0f, front);
                        const float there = g_grid.SideOpen(c, hx, hy, yaw, 30.0f, Opposite(front));
                        if (there >= 0.0f && (here < 0.0f || (here < 72.0f && there >= here + 48.0f))) {
                            Log(fmt::format("  {:08X}: its model's front (side {}, {:.0f} open) is to the wall; the side onto the room (side {}, {:.0f} open) taken",
                                a_ref, front, here, Opposite(front), there));
                            front = Opposite(front);
                        }
                        // (a table, square, or open all round: any long side, as before)
                        const bool  table = Placement::IsTablePiece(rb);
                        if (!table) {
                            sides.push_back(front);
                            frontOnly = true;
                        }
                    }
                }
                if (frontOnly) {
                } else if (a_back >= 0 && a_back <= 3) {
                    sides.push_back(Opposite(a_back));
                } else {
                    std::vector<std::pair<float, int>> open;
                    const bool                         square = std::fabs(hx - hy) < 6.0f;
                    for (int k = 0; k < 4; ++k) {
                        const bool longSide = (k == 0 || k == 3) ? hx >= hy : hy > hx;
                        if (!longSide && !square) {
                            continue;
                        }
                        if (const float o = g_grid.SideOpen(c, hx, hy, yaw, 30.0f, k); o >= 0.0f) {
                            open.push_back({ o, k });
                        }
                    }
                    std::stable_sort(open.begin(), open.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
                    for (const auto& o : open) {
                        sides.push_back(o.second);
                    }
                }
                // The piece in sight from where they'd stand: a line from their eyes to its middle meets it (or what's
                // on it, or another of the shop's pieces) before anything else. A wall between, and that side's no
                // side of it: one took things off a shelf through the wall behind it, from the room beyond
                auto inSight = [&](const sim::Vec2& a_spot) {
                    const auto& bd = r->GetBaseObject()->boundData;
                    const float midZ = r->GetPosition().z + 0.5f * static_cast<float>(bd.boundMin.z + bd.boundMax.z) * r->GetScale();
                    // (and on its floor: stood a floor below or above it, no side of it)
                    if (std::fabs(a_spot.z - r->GetPosition().z) > 70.0f && std::fabs(a_spot.z - c.z) > 70.0f) {
                        return false;
                    }
                    return InSightOf(r, RE::NiPoint3{ c.x, c.y, (std::max)(midZ, a_spot.z + 40.0f) }, a_spot, actor);
                };
                // At the middle of its face only, never slid along it to one end (one customer a piece: nobody else
                // there to make room for, and off to one side they looked at the end of it, or at the wall beside it)
                for (const int sd : sides) {
                    {
                        AvoidOthers avoid(&a_v, a_v.shop, at);  // (not where someone else stands or is making for)
                        AvoidStuck  stuck(a_v, at);             // (nor by way of where they got stuck coming here)
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, sd, true);
                    }
                    if (!ok) {
                        AvoidStuck stuck(a_v, at);
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, sd, true);
                    }
                    if (!ok) {
                        spot = g_grid.SideSpot(c, hx, hy, yaw, 30.0f, at, ok, sd, true);
                    }
                    if (ok && !inSight(spot)) {
                        Log(fmt::format("  {:08X}: side {} is behind a wall from it (at {:.0f},{:.0f}): not that side", a_ref, sd, spot.x, spot.y));
                        ok = false;
                    }
                    a_v.path = ok ? FindWay(a_v, at, spot) : std::vector<sim::Vec2>{};
                    if (ok && !a_v.path.empty()) {
                        a_v.facing = FacingFrom(yaw, sd);
                        break;
                    }
                }
                if ((!ok || a_v.path.empty()) && frontOnly) {
                    // its front out of reach: passed over (never round an end or behind it)
                    Log(fmt::format("  {:08X}: no way to stand in front of it (side {}): passed over", a_ref, sides.front()));
                    a_v.facing.reset();
                    a_v.path.clear();
                    return false;
                }
                if (!ok || a_v.path.empty()) {
                    // its front out of reach: the old way, the best side that can be reached (not its back)
                    a_v.facing.reset();
                    if (!sides.empty()) {
                        Log(fmt::format("  {:08X}: no way to stand in front of it (side {}): the best side that can be reached", a_ref, sides.front()));
                    }
                    {
                        AvoidOthers avoid(&a_v, a_v.shop, at);
                        spot = g_grid.BrowseSpot(c, hx, hy, yaw, 30.0f, at, ok, a_back);
                        ok = ok && inSight(spot);
                        if (ok) {
                            a_v.path = FindWay(a_v, at, spot);
                        }
                    }
                    if (!ok || a_v.path.empty()) {
                        spot = g_grid.BrowseSpot(c, hx, hy, yaw, 30.0f, at, ok, a_back);
                        ok = ok && inSight(spot);
                        if (ok) {
                            a_v.path = FindWay(a_v, at, spot);
                        }
                    }
                }
                if (!ok || a_v.path.empty()) {
                    // no way to its front: the nearest open floor beside it, whichever side. Beside it: a few squares
                    // off at most, on its floor (24 squares had let it be across the room: upstairs, people stood
                    // looking at a bare wall for what was on a shelf on the far side)
                    spot = g_grid.NearestFree(c, ok, 5);
                    if (!ok || std::hypot(spot.x - c.x, spot.y - c.y) > (std::max)(hx, hy) + 110.0f || spot.z - c.z > 30.0f || c.z - spot.z > 160.0f ||
                        !inSight(spot)) {
                        Log(fmt::format("  {:08X}: no floor to stand at beside it (at {:.0f},{:.0f},{:.0f}): passed over", a_ref, c.x, c.y, c.z));
                        return false;
                    }
                    a_v.path = FindWay(a_v, at, spot);
                }
                if (otherFloor && !a_v.path.empty()) {
                    // On another floor, and a way there on the floor plan (up its stairs): that way, leg by leg, its
                    // end on the navmesh. Handed to the game as one walk instead, it was walked straight at the spot
                    // and ended under it, by the pillar, given up
                    auto end = spot;
                    if (!OntoNavmesh(end, 90.0f)) {
                        Log(fmt::format("  {:08X}: no navmesh to stand on beside it (on another floor): passed over", a_ref));
                        return false;
                    }
                    a_v.path.back() = end;
                    spot = end;
                    Log(fmt::format("  {:08X} is on another floor from them: up or down by the floor plan's way ({:.0f} up, {} legs)", a_ref,
                        spot.z - from.z, a_v.path.size() - 1));
                }
                if (a_v.path.empty() && std::fabs(spot.z - at.z) > 60.0f && OntoNavmesh(spot, 90.0f)) {
                    // on another floor, and no way there on the grid (its stairs not read as walkable): the game's own
                    // way, up or down its stairs, to the floor beside it (on its navmesh)
                    a_v.path = { spot };
                    Log(fmt::format("  {:08X} is on another floor: the game's own way there ({:.0f} up)", a_ref, spot.z - at.z));
                }
                if (a_v.path.empty()) {
                    return false;
                }
                // where they'll stand: on navmesh the game can walk them to (else the nearest that is, close by; none,
                // passed over)
                if (a_v.interior) {
                    auto end = a_v.path.back();
                    if (!OntoWalkable(end, 70.0f)) {
                        Log(fmt::format("  {:08X}: where they'd stand by it ({:.0f},{:.0f}) the game can't walk them to: passed over", a_ref, end.x, end.y));
                        a_v.path.clear();
                        return false;
                    }
                    if (std::hypot(end.x - a_v.path.back().x, end.y - a_v.path.back().y) > 1.0f) {
                        a_v.path.back() = end;
                        spot = end;
                    }
                }
                Log(fmt::format("  {} to {:08X} ({}): {:.0f},{:.0f}, {} leg(s)", actor && actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", a_ref,
                    r->GetDisplayFullName() ? r->GetDisplayFullName() : "?", spot.x, spot.y, a_v.path.size()));
                ownWay(spot);
                NewWalk(a_v);
                a_v.looking = a_ref;
                a_v.phase = Phase::Walking;
                a_v.after = a_after;
                    if (a_after == Phase::Paying) { a_v.payWalkFrom = g_chatClock; }
                return true;
			};
			// (a shelf once a visit: back to one already looked at, they went round and round the same few)
			auto goTo = [&](RE::FormID a_ref, Phase a_after, int a_back = -2, int a_only = -1) -> bool {
				const bool shelf = a_after == Phase::Browsing;
				if (shelf && std::find(a_v.visited.begin(), a_v.visited.end(), a_ref) != a_v.visited.end()) {
					return false;
				}
				return goToOnce(a_ref, a_after, a_back, a_only);
			};
			// One customer at a shelf at a time: a shelf someone else is at (or on their way to) goes after the free ones;
			// if every one left is taken, they look round a few seconds and try again (after a few goes, it's passed over)
			// A floor above the door's: so many up there at once (the ini's MaxUpstairs), on it or on their way up. More,
			// and they met on its stairs, coming and going, and stuck there. A shelf up there while it's full is as one
			// taken: they shop downstairs meanwhile
			auto upstairsZ = [&](float a_z) { return a_z - g_floorZ > 120.0f; };
			auto upstairsRef = [&](RE::FormID a_ref) {
				auto* r = a_ref ? World::ByID(a_ref) : nullptr;
				return r && upstairsZ(PieceFloorZ(r));
			};
			auto upstairsFull = [&](RE::FormID a_ref) {
				// (the Blacksmith's and the Alchemy's floor above is never theirs: none of its shelves are on their way,
				// nobody goes up its stairs. They tried, and searched about on them)
				if (GroundFloorOnly(a_s.kind)) {
					return !upstairsZ(from.z) && upstairsRef(a_ref);
				}
				const int cap = Config::Get().maxUpstairs;
				if (cap <= 0 || upstairsZ(from.z) || !upstairsRef(a_ref)) {
					return false;
				}
				int up = 0;
				for (const auto& o : g_visitors) {
					auto* oa = &o != &a_v && o.shop == a_v.shop ? ActorOf(o) : nullptr;
					if (oa && (upstairsZ(oa->GetPosition().z) || (o.phase == Phase::Walking && upstairsRef(o.looking)))) {
						++up;
					}
				}
				return up >= cap;
			};
			auto taken = [&](RE::FormID a_ref) {
				if (upstairsFull(a_ref)) {
					return true;
				}
				// One at a shelf, table or chest at a time (two, one each side, crowded it), whoever they are: one only
				// looking on while they wait to be called to pay holds it as much as one shopping (let off, a second
				// came and stood at the shelf with them)
				if (std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& o) {
						return &o != &a_v && o.shop == a_v.shop && o.looking == a_ref &&
						       (o.phase == Phase::Browsing || o.phase == Phase::Taking || (o.phase == Phase::Walking && o.after == Phase::Browsing));
					})) {
					return true;
				}
				// and anyone stood at it, whatever they're about (looking round, waiting to be called): till they're done
				// and gone, it's theirs. (Sent to a shelf someone stood at, Katla came and bumped Vigdis off it)
				auto*     r = World::ByID(a_ref);
				sim::Vec2 c;
				float     hx, hy, yaw;
				if (!r || !Footprint(r, c, hx, hy, yaw)) {
					return false;
				}
				const float reach = (std::max)(hx, hy) + 80.0f;
				return std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& o) {
					auto* oa = &o != &a_v && o.shop == a_v.shop && o.phase != Phase::Walking && o.phase != Phase::Leaving ? ActorOf(o) : nullptr;
					if (!oa) {
						return false;
					}
					const auto op = oa->GetPosition();
					return std::hypot(op.x - c.x, op.y - c.y) < reach && std::fabs(op.z - PieceFloorZ(r)) < 120.0f;
				});
			};
			if (a_v.planAt < a_v.plan.size()) {
				std::stable_partition(a_v.plan.begin() + a_v.planAt, a_v.plan.end(), [&](RE::FormID id) { return !taken(id); });
				// (only upstairs ones left, and upstairs full: passed over at once, no waiting about for room up there)
				const bool upOnly = std::all_of(a_v.plan.begin() + static_cast<std::ptrdiff_t>(a_v.planAt), a_v.plan.end(),
					[&](RE::FormID id) { return upstairsFull(id) || !taken(id); });
				if (taken(a_v.plan[a_v.planAt]) && upOnly) {
					while (a_v.planAt < a_v.plan.size() && upstairsFull(a_v.plan[a_v.planAt])) {
						++a_v.planAt;
					}
				}
				if (a_v.planAt < a_v.plan.size() && taken(a_v.plan[a_v.planAt])) {
					if (a_v.waitedFor++ < 4) {
						a_v.wander = std::uniform_real_distribution<float>(2.0f, 4.0f)(g_rng);
						a_v.phase = Phase::Wandering;
						a_v.path.clear();
						a_v.looking = 0;
						a_v.timer = 0.0f;
						return;
					}
					// (waited long enough: on without it)
					while (a_v.planAt < a_v.plan.size() && taken(a_v.plan[a_v.planAt])) {
						++a_v.planAt;
					}
				}
			}
			a_v.waitedFor = 0;
			// what's left out where (sold out since they came in: nothing there, nobody goes)
			std::vector<RE::FormID> stocked, places;
			{
				std::vector<Shops::Stack> stacks;
				Shops::Stock(a_s, stacks);
				for (const auto& st : stacks) {
					stocked.push_back(st.shelf);
					stocked.insert(stocked.end(), st.goods.begin(), st.goods.end());
					if (st.shelf && LookedAt(st) && std::find(places.begin(), places.end(), st.shelf) == places.end()) {
						places.push_back(st.shelf);
					}
				}
			}
			while (a_v.planAt < a_v.plan.size()) {
				if (taken(a_v.plan[a_v.planAt])) {
					++a_v.planAt;  // (taken since: passed over)
					continue;
				}
				if (std::find(stocked.begin(), stocked.end(), a_v.plan[a_v.planAt]) == stocked.end()) {
					Log(fmt::format("  {:08X}: nothing left on it: passed over", a_v.plan[a_v.planAt]));
					++a_v.planAt;
					continue;
				}
				if (goTo(a_v.plan[a_v.planAt++], Phase::Browsing)) {
					return;
				}
				Log(fmt::format("{}: no way to walk to {:08X}", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
					a_v.plan[a_v.planAt - 1]));
			}
			// Nothing bought yet, and their shelves done or taken: a look round the whole shop for somewhere with goods
			// and nobody at it (every shelf, table, barrel and chest with something on or in it they've not been to),
			// nearest first; all of them taken, a few seconds' wait for one, a few times, before they give up and go.
			// (With two shelves planned, both taken, one came in, stood three seconds and left)
			if (a_v.interior && a_v.bought == 0 && !a_v.paid && a_v.sweeps < 6) {
				const auto here = actor->GetPosition();
				std::vector<std::pair<float, RE::FormID>> freeAt, busyAt;
				for (const auto id : places) {
					auto* r = World::ByID(id);
					if (!r || std::find(a_v.visited.begin(), a_v.visited.end(), id) != a_v.visited.end() || Shops::Private(a_s, id)) {
						continue;
					}
					if (const auto* e = CatalogEntryOf(r); e && (e->cat == EspIds::Cat::Decor || e->cat == EspIds::Cat::Outdoor || e->cat == EspIds::Cat::Light || e->cat == EspIds::Cat::Seat)) {
						continue;
					}
					if ((GroundFloorOnly(a_s.kind) && PieceFloorZ(r) - g_floorZ > 120.0f) || upstairsFull(id)) {
						continue;
					}
					(taken(id) ? busyAt : freeAt).push_back({ World::Dist2D(here, r->GetPosition()), id });
				}
				if (!freeAt.empty()) {
					std::sort(freeAt.begin(), freeAt.end());
					a_v.plan.clear();
					for (const auto& fa : freeAt) {
						a_v.plan.push_back(fa.second);
					}
					a_v.planAt = 0;
					++a_v.sweeps;
					Log(fmt::format("{}: a look round the shop: {} place(s) with goods and nobody at them", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
						freeAt.size()));
					for (const auto id : a_v.plan) {
						if (goTo(id, Phase::Browsing)) {
							++a_v.planAt;
							return;
						}
						++a_v.planAt;
					}
				} else if (!busyAt.empty()) {
					++a_v.sweeps;
					a_v.wander = std::uniform_real_distribution<float>(3.0f, 5.0f)(g_rng);
					a_v.phase = Phase::Wandering;
					a_v.path.clear();
					a_v.looking = 0;
					a_v.timer = 0.0f;
					Log(fmt::format("{}: every place with goods has someone at it ({}): waits for one", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
						busyAt.size()));
					return;
				}
			}
			// (nowhere left they could walk to: they go. No looking the goods over from wherever they'd got to: they
			// stood about the room, metres off any shelf, looking at nothing)
			// (looked round and bought nothing: they go. Nobody's sent back to a shelf to take something after all:
			// what they didn't buy while they were at it, they don't)
			// (nobody at the counter to pay, no hand and you not serving: paid as they took each thing, at the shelf.
			// Nothing owed, they don't go to the counter on their way out)
			if (a_v.bought > 0 && !a_v.paid && a_v.owed.empty() && !(a_v.interior && (HandIn(a_s) || YouServe(a_s)))) {
				a_v.paid = true;
			}
			// Something to ask for (only of a hand at work): up to her at the counter to ask, bought something or not
			if (!a_v.paid && WillOrder(a_v, a_s)) {
				a_v.toOrder = true;
				Log("  to the counter, to ask the hand for something");
			}
			// The tavern, in no hurry: about the room a while before asking at the counter (Lingered: a seat at a table
			// to sit at meanwhile, or somewhere on the floor to stand, away from the counter and the door)
			if (a_v.interior && a_s.kind == sim::ShopKind::Tavern && a_v.lingerFor > 0.0f && !a_v.paid && !a_v.called && !a_v.owed.empty() &&
				Linger(a_v, a_s, from)) {
				return;
			}
			a_v.lingerFor = 0.0f;
			if ((a_v.bought > 0 || a_v.toOrder) && !a_v.paid) {
				// The counter's area: where one pays, across the Hired Counter from the hand (her spot mirrored over it)
				RE::NiPoint3 handRef;
				sim::Vec2    cc{}, payRef{};
				float        chx, chy, cyaw, fx = 0.0f, fy = 0.0f;
				bool         haveRef = false;
				if (auto* pc = Staff::PayCounter(a_s.id, handRef); pc && Footprint(pc, cc, chx, chy, cyaw)) {
					const float dx = handRef.x - cc.x, dy = handRef.y - cc.y, dh = std::hypot(dx, dy);
					if (dh > 10.0f) {
						fx = -dx / dh, fy = -dy / dh;  // (out from the counter's front)
						payRef = { cc.x + fx * dh, cc.y + fy * dh, cc.z };
						haveRef = true;
					}
				}
				// Their turn's when they're called up (CallToPay, each moment, for the whole shop: of those waiting in the
				// counter's area, the nearest the counter). Till then, to the counter's area to wait. (Each had worked out
				// their own turn from where they stood: one upstairs had taken it, and come all the way down the stairs
				// while one stood by the counter waiting; and some took it at once, together, and piled up at its front)
				// No line. One at a time: the one called goes up; the rest, wanting to pay, shop on meanwhile (a look only,
				// nothing more taken) at a shelf near the counter, on its floor, not one they've been to; or, none left, a
				// look round where they are. Called up when it's their turn, wherever they are (2 s after the last paid)
				if (!a_v.called) {
					a_v.payTries = 0;
					if (a_v.payFrom < 0.0f) {
						a_v.payFrom = g_chatClock;
					}
					a_v.queueing = true;  // (wanting to pay: CallToPay's to call)
					a_v.wants.maxItems = (std::min)(a_v.wants.maxItems, a_v.bought);  // (nothing more: a look only)
					std::vector<Shops::Stack> stacks;
					Shops::Stock(a_s, stacks);
					std::vector<RE::FormID> shelves;
					for (const auto& st : stacks) {
						auto* sr = st.shelf ? World::ByID(st.shelf) : nullptr;
						// (near the counter, on its floor: sent to the far end of the shop, or upstairs, they were a long walk
						// back when it was their turn; and not the one they're stood at)
						const bool nearCounter = sr && (!haveRef || (World::Dist2D(sr->GetPosition(), RE::NiPoint3(payRef.x, payRef.y, payRef.z)) < 450.0f &&
																		std::fabs(sr->GetPosition().z - payRef.z) < 120.0f));
						if (nearCounter && LookedAt(st) && World::Dist2D(sr->GetPosition(), actor->GetPosition()) > 150.0f && !taken(st.shelf) &&
							std::fabs(sr->GetPosition().z - actor->GetPosition().z) < 120.0f &&
							std::find(shelves.begin(), shelves.end(), st.shelf) == shelves.end()) {
							shelves.push_back(st.shelf);
						}
					}
					// (on another floor from the counter, upstairs: down first, to wait near it. Waiting up there, ever
					// further from it than everyone downstairs, Atahbah was never the nearest, and never called. No hand
					// at a counter (you serving): the shop's first counter, or by the door, on the door's floor: Shahvee
					// waited upstairs three and a half minutes)
					sim::Vec2 waitAt = haveRef ? sim::Vec2{ payRef.x + fx * 160.0f, payRef.y + fy * 160.0f, payRef.z } : V2(EntryPoint(a_s));
					if (!haveRef) {
						for (const auto id : a_s.furniture) {
							auto*     cr = World::ByID(id);
							sim::Vec2 c2{};
							float     h1, h2, y1;
							if (cr && IsCounter(cr) && Footprint(cr, c2, h1, h2, y1) && std::fabs(c2.z - g_floorZ) < 60.0f) {
								waitAt = { c2.x, c2.y, g_floorZ };
								break;
							}
						}
					}
					if (std::fabs(from.z - waitAt.z) > 120.0f) {
						bool       okd = false;
						const auto near_c = g_grid.NearestFree(waitAt, okd, 8);
						if (okd && std::fabs(near_c.z - waitAt.z) < 60.0f) {
							auto way = FindWay(a_v, from, near_c);
							auto spot = near_c;
							if (way.empty() && OntoNavmesh(spot, 90.0f)) {
								way = { spot };  // (no way down on the floor plan: the game's own, down its stairs)
							}
							if (!way.empty()) {
								a_v.path = std::move(way);
								NewWalk(a_v);
								a_v.looking = 0;
								a_v.phase = Phase::Walking;
								a_v.after = Phase::Wandering;
								a_v.wander = 0.0f;
								Log(fmt::format("{}: wants to pay, on another floor from the counter: down to wait near it",
									actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
								return;
							}
						}
					}
					// no shelf to look on at (the tavern's, asking at its counter): into the room, by the counter, to wait
					// there, not stood in the doorway
					// (somewhere apart: 4 to 8 m off where one pays, two bodies and more from anyone else. At 2 to 4 m from
					// a point a step in front of the counter, the ring came round its ends: they'd stood all about it,
					// shoulder to shoulder, in the way of the one paying and the hand)
					auto clearOfOthers = [&](const sim::Vec2& a_p) {
						return std::none_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& o) {
							auto* oa = &o != &a_v && o.shop == a_v.shop ? ActorOf(o) : nullptr;
							const auto op = oa ? oa->GetPosition() : RE::NiPoint3();
							const bool goingThere = &o != &a_v && !o.path.empty() && std::hypot(o.path.back().x - a_p.x, o.path.back().y - a_p.y) < 160.0f;
							return (oa && std::hypot(op.x - a_p.x, op.y - a_p.y) < 160.0f) || goingThere;
						});
					};
					const sim::Vec2 payAt = haveRef ? sim::Vec2{ payRef.x, payRef.y, payRef.z } : waitAt;
					auto            offCounter = [&](const sim::Vec2& a_p) {
                        const float d = std::hypot(a_p.x - payAt.x, a_p.y - payAt.y);
                        return d >= 280.0f && d <= 600.0f && std::hypot(a_p.x - waitAt.x, a_p.y - waitAt.y) >= 250.0f;
					};
					if (shelves.empty() && (!offCounter(from) || !clearOfOthers(V2(actor->GetPosition())))) {
						std::uniform_real_distribution<float> ang(0.0f, 6.2832f), dist(300.0f, 550.0f);
						sim::Vec2                             nf{};
						bool                                  okd = false;
						for (int t = 0; t < 40 && !okd; ++t) {
							const float a = ang(g_rng), d = dist(g_rng);
							nf = g_grid.NearestFree({ waitAt.x + std::cos(a) * d, waitAt.y + std::sin(a) * d, waitAt.z }, okd, 2);
							okd = okd && std::fabs(nf.z - from.z) < 60.0f && offCounter(nf) && clearOfOthers(nf) && OntoWalkable(nf, 40.0f);
						}
						if (okd) {
							if (auto way = FindWay(a_v, from, nf); !way.empty()) {
								a_v.path = std::move(way);
								NewWalk(a_v);
								a_v.looking = 0;
								a_v.phase = Phase::Walking;
								a_v.after = Phase::Wandering;
								a_v.wander = 0.0f;
								Log(fmt::format("{}: wants to pay, not their turn yet: to wait somewhere apart, off the counter",
									actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
								return;
							}
						}
					}
					std::shuffle(shelves.begin(), shelves.end(), g_rng);
					for (const auto id : shelves) {
						if (goTo(id, Phase::Browsing)) {
							Log(fmt::format("{}: wants to pay, not their turn yet: looks on ({:08X}) till they're called",
								actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", id));
							return;
						}
					}
					if (!a_v.inLine) {
						Log(fmt::format("{}: wants to pay, not their turn yet: a look round where they are till they're called",
							actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
					}
					a_v.inLine = true;
					a_v.wander = std::uniform_real_distribution<float>(3.0f, 5.0f)(g_rng);
					a_v.phase = Phase::Wandering;
					a_v.path.clear();
					a_v.looking = 0;
					a_v.timer = 0.0f;
					Hold(actor, true);
					return;
				}
				a_v.inLine = false;
				a_v.queueing = false;
				a_v.lineSince = -1.0f;
				// a hand at work: to the Hired Counter they stand behind, on its other side (never round behind it with
				// them, nor to some other counter, paying with nobody there)
				// (the side of a counter where one stands behind it, in its own axes, as BrowseSpot turns them: never theirs)
				auto sideOf = [&](RE::TESObjectREFR* a_counter, const RE::NiPoint3& a_behind) { return SideOf(a_counter, a_behind); };
				RE::NiPoint3 handAt;
				if (auto* hc = Staff::PayCounter(a_s.id, handAt)) {
					sim::Vec2 c;
					float     hx, hy, yaw;
					if (Footprint(hc, c, hx, hy, yaw)) {
						// across the counter from her: the side opposite hers, and only that side (a customer had paid
						// standing beside her, round the counter's end: any side but hers had been allowed, and the
						// nearest free floor to the front could be round it)
						const int handSide = sideOf(hc, handAt);
						const int front = Opposite(handSide);
						if (a_v.payTries == 0) {
							const float s2 = std::sin(yaw), c2 = std::cos(yaw);
							const float dx = handAt.x - c.x, dy = handAt.y - c.y;
							Log(fmt::format("  paying at {:08X} ({}): at {:.0f},{:.0f}, {:.0f} x {:.0f}, turned {:.0f} deg; the hand's spot {:.0f},{:.0f} ({:.0f},{:.0f} in its own axes): her side {}, theirs {}",
								hc->GetFormID(), hc->GetDisplayFullName() ? hc->GetDisplayFullName() : "?", c.x, c.y, hx * 2.0f, hy * 2.0f, yaw * 57.2958f, handAt.x, handAt.y,
								dx * c2 - dy * s2, dx * s2 + dy * c2, handSide, front));
						}
						if (front >= 0 && goTo(hc->GetFormID(), Phase::Paying, handSide, front)) {
							a_v.payTries = 0;
							if (!a_v.owed.empty()) {
								Staff::ToCounter(a_s.id);  // (the hand, if off about the shop: back to take the money)
							}
							return;
						}
						// no way to the front just now (someone in the way): a moment, and tried again; a few times,
						// then the old way (any side but hers)
						// (a try every two seconds: planned again in the same moment, four tries had gone in a fiftieth of a
						// second. Four, then round its other side)
						if (front >= 0 && a_v.payTries < 4) {
							if (a_v.age - a_v.payTryAt >= 2.0f) {
								++a_v.payTries;
								a_v.payTryAt = a_v.age;
								Log(fmt::format("  no way to the front of the Hired Counter (side {}) just now: trying again ({})", front, a_v.payTries));
							}
							a_v.wander = 2.0f;
							a_v.phase = Phase::Wandering;
							a_v.path.clear();
							a_v.looking = 0;
							a_v.timer = 0.0f;
							Hold(actor, true);
							return;
						}
						if (goTo(hc->GetFormID(), Phase::Paying, handSide)) {
							Log("  to the Hired Counter, not by its front (none could be reached)");
							if (!a_v.owed.empty()) {
								Staff::ToCounter(a_s.id);
							}
							return;
						}
					}
				}
				for (const auto id : a_s.furniture) {
					auto*        counter = World::ByID(id);
					RE::NiPoint3 behind;
					const int    back = counter && IsCounter(counter) && Staff::CounterBehind(a_s, counter, behind) ? sideOf(counter, behind) : -2;
					if (IsCounter(counter) && goTo(id, Phase::Paying, back)) {
						if (!a_v.owed.empty()) {
							Staff::ToCounter(a_s.id);  // (the hand, if off round the shop: back to take the money)
						}
						return;
					}
				}
			}
			// The tavern: what they bought to eat and drink, at a table. A chair or bench with a table beside it, free,
			// on their floor, the nearest they can walk to; none free, they wait a little (20 s) for one, then go
			if (a_v.interior && a_s.kind == sim::ShopKind::Tavern && (a_v.food + a_v.drinks) > 0 && !a_v.ate && (a_v.paid || a_v.bought == 0)) {
				if (TakeSeat(a_v, a_s, from)) {
					return;
				}
				if (a_v.seatWait < 0.0f) {
					a_v.seatWait = 0.0f;
					Log(fmt::format("{}: nowhere free to sit and eat: waits a little for a seat", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
				}
				if (a_v.seatWait < 20.0f) {
					a_v.seatWait += 2.0f;
					a_v.wander = 2.0f;
					a_v.phase = Phase::Wandering;
					a_v.path.clear();
					a_v.looking = 0;
					a_v.timer = 0.0f;
					Hold(actor, true);
					return;
				}
				a_v.ate = true;
				Log(fmt::format("{}: still nowhere to sit: takes it with them", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
			}
			// out: back to the door
			sim::Vec2 out = V2(EntryPoint(a_s));
			if (!a_v.interior) {
				a_v.phase = Phase::Leaving;
				a_v.path.clear();
				return;
			}
			// (straight to the door by the game's own way: the room's navmesh, filled out and cut round the furniture,
			// knows the gaps between things to a hair. Our floor plan's squares, a body's width kept off everything,
			// closed the gap between the counter and a pillar, and everyone went the long way round it. Stopped on the
			// way, they're found a way round from where they stand, as on any walk)
			a_v.path = { from, out };
			{
				const auto grid = PathAround(a_v, from, out);
				float      len = 0.0f;
				for (std::size_t i = 1; i < grid.size(); ++i) {
					len += std::hypot(grid[i].x - grid[i - 1].x, grid[i].y - grid[i - 1].y);
				}
				Log(fmt::format("  heads out: from {:.0f},{:.0f} to the door at {:.0f},{:.0f} by the game's own way ({:.0f} straight; our floor "
								"plan's way {})",
					from.x, from.y, out.x, out.y, std::hypot(out.x - from.x, out.y - from.y),
					grid.empty() ? std::string("none") : fmt::format("{:.0f} in {} legs", len, grid.size() - 1)));
			}
			NewWalk(a_v);
			a_v.looking = 0;
			a_v.phase = Phase::Walking;
			a_v.after = Phase::Leaving;
		}

		// within their reach where they stand: on their own floor (not the one above or below), a few metres off at most
		RE::TESObjectREFR* PickedThing(const Shops::Stack& a_st);

		bool InReach(RE::Actor* a_a, const Shops::Stack& a_st)
		{
			RE::TESObjectREFR* at = World::ByID(a_st.good);
			at = at ? at : World::ByID(a_st.shelf);
			if (!a_a || !at) {
				return false;
			}
			const auto  p = a_a->GetPosition(), q = at->GetPosition();
			const float dz = q.z - p.z;
			if (!(dz > -60.0f && dz < 200.0f && World::Dist2D(p, q) < 250.0f)) {  // (an arm and a step or two: not across the room)
				return false;
			}
			// and on their floor: what it stands on stands where they do. A tall shelf on the floor below reaches up
			// near the floor above, its top shelf within reach of someone upstairs by height alone: they bought
			// from it through the floor
			if (auto* shelf = World::ByID(a_st.shelf); shelf && shelf->GetBaseObject()) {
				const float bottom = shelf->GetPosition().z + shelf->GetBaseObject()->boundData.boundMin.z * shelf->GetScale();
				if (!(bottom - p.z > -70.0f && bottom - p.z < 200.0f)) {  // (a shelf hung on the wall: its bottom up off their floor)
					return false;
				}
			}
			// and in sight: no wall between (chosen through the wall, from the room beyond)
			return InSightOf(at, at->GetPosition() + RE::NiPoint3(0.0f, 0.0f, 10.0f), V2(p), a_a);
		}

		// Right beside it, to take it: an arm's length off, on their floor, nothing between. Anything else is left on
		// the shelf (taken from metres off, through a wall, from the floor below or above, it had been)
		bool Beside(RE::Actor* a_a, const Shops::Stack& a_st)
		{
			RE::TESObjectREFR* at = PickedThing(a_st);
			if (!a_a || !at) {
				return false;
			}
			const auto  p = a_a->GetPosition(), q = at->GetPosition();
			const float dz = q.z - p.z;
			if (dz < -45.0f || dz > 190.0f || World::Dist2D(p, q) > 120.0f) {
				return false;
			}
			return InReach(a_a, a_st);
		}

		void Browse(Visitor& a_v, Shops::Shop& a_s)
		{
			auto* actor = ActorOf(a_v);
			std::vector<Shops::Stack> stacks;
			auto                      all = Shops::Stock(a_s, stacks);
			std::vector<sim::StockItem> here;
			for (const auto& s : all) {
				// (0: what's in reach of where they stand: never the floor above them)
				// (looking at the furniture it's on, or at the thing itself: a good on a chest, which they come to. And
				// within reach of where they stand all the same: stopped short on the stair, or on the floor below, they
				// had bought what was on a shelf upstairs)
				const auto& st = stacks[s.key];
				if (a_v.looking == 0 ? InReach(actor, st) :
				                       ((st.shelf == a_v.looking || st.good == a_v.looking ||
											std::find(st.goods.begin(), st.goods.end(), a_v.looking) != st.goods.end()) &&
										   InReach(actor, st))) {
					here.push_back(s);
				}
			}
			if (here.empty() && a_v.looking && actor) {
				const auto p = actor->GetPosition();
				Log(fmt::format("  {}: what they came to look at ({:08X}) is out of reach from where they stand ({:.0f},{:.0f},{:.0f}): nothing from it",
					actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", a_v.looking, p.x, p.y, p.z));
			}
			float d = 0.0f;
			auto  c = a_v.wants;
			c.maxItems = (std::max)(0, a_v.wants.maxItems - a_v.bought);
			if (c.maxItems <= 0 || here.empty()) {
				return;
			}
			const auto sales = sim::Visit(a_s.state, c, here, g_rng, d);
			a_s.state.reputation = sim::ClampRep(a_s.state.reputation + d * 0.5f);
			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			(void)name;
			a_v.picks.clear();
			for (const auto& sale : sales) {
				if (sale.key < stacks.size()) {
					a_v.picks.push_back({ stacks[sale.key], sale });
				}
			}
		}

		// the thing a pick is: the one on top of its pile
		RE::TESObjectREFR* PickedThing(const Shops::Stack& a_st)
		{
			if (!a_st.goods.empty()) {
				RE::TESObjectREFR* top = nullptr;
				for (const auto id : a_st.goods) {
					if (auto* r = World::ByID(id); r && (!top || r->GetPosition().z > top->GetPosition().z)) {
						top = r;
					}
				}
				if (top) {
					return top;
				}
			}
			return World::ByID(a_st.good);
		}

		// what they chose, paid for into the till (taken from where it stood)
		// a hand at work in the shop: someone at the counter to pay
		bool HandIn(const Shops::Shop& a_s) { return !a_s.hires.empty(); }
		// you're in the shop's room to serve them yourself (the setting on): they take what they chose to the counter
		bool YouServe(const Shops::Shop& a_s) { return a_s.serveYourself && Shops::Current() == &a_s; }

		// ---- orders: now and then someone asks for something they came for that isn't out. Something the shop deals
		// in, that merchants sell (a VendorItem keyword), within their means; a few of the small things
		std::vector<const RE::TESBoundObject*> g_pool[sim::kItemCats];
		bool                                   g_pooled = false;
		void Pool()
		{
			if (g_pooled) {
				return;
			}
			g_pooled = true;
			auto* dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			auto add = [&](RE::TESBoundObject* a_o) {
				const char* n = a_o ? a_o->GetName() : nullptr;
				const auto* kw = a_o ? a_o->As<RE::BGSKeywordForm>() : nullptr;
				if (!n || !*n || !a_o->GetPlayable() || a_o->GetGoldValue() <= 0 || !kw) {
					return;
				}
				bool vendor = false;
				for (std::uint32_t i = 0; kw->keywords && i < kw->numKeywords && !vendor; ++i) {
					const char* e = kw->keywords[i] ? kw->keywords[i]->GetFormEditorID() : nullptr;
					vendor = e && std::string_view(e).starts_with("VendorItem") && std::string_view(e) != "VendorNoSale";
				}
				if (!vendor) {
					return;
				}
				if (const auto* en = a_o->As<RE::TESEnchantableForm>(); en && en->formEnchanting) {
					return;  // (an enchanted one: not to be ordered like a loaf)
				}
				g_pool[static_cast<int>(Shops::CatOf(a_o))].push_back(a_o);
			};
			for (auto* f : dh->GetFormArray<RE::AlchemyItem>()) add(f);
			for (auto* f : dh->GetFormArray<RE::IngredientItem>()) add(f);
			for (auto* f : dh->GetFormArray<RE::TESObjectWEAP>()) add(f);
			for (auto* f : dh->GetFormArray<RE::TESObjectARMO>()) add(f);
			for (auto* f : dh->GetFormArray<RE::TESObjectBOOK>()) add(f);
			for (auto* f : dh->GetFormArray<RE::TESSoulGem>()) add(f);
			for (auto* f : dh->GetFormArray<RE::TESObjectMISC>()) add(f);
			std::size_t n = 0;
			for (const auto& p : g_pool) {
				n += p.size();
			}
			Log(fmt::format("orders: {} things people may ask for", n));
		}

		// Whether they'll ask for something, done shopping: only of a hand at work there (up to the counter to ask her;
		// nobody asks you, nor an empty counter), now and then (more if they found nothing). Asked once a visit
		bool WillOrder(Visitor& a_v, Shops::Shop& a_s)
		{
			// (not at a tavern: what's had there is had there)
			if (a_v.asked || !a_v.interior || a_s.kind == sim::ShopKind::Tavern || !a_s.takeOrders || Shops::Current() != &a_s || !HandIn(a_s) ||
				static_cast<int>(a_s.orders.size()) >= Shops::kMaxOrders) {
				return false;
			}
			a_v.asked = true;
			return std::uniform_real_distribution<float>(0.0f, 1.0f)(g_rng) <= (a_v.bought == 0 ? 0.4f : 0.2f);
		}

		// what they ask the hand for, at the counter
		void PlaceOrder(Visitor& a_v, Shops::Shop& a_s)
		{
			if (!a_s.takeOrders || static_cast<int>(a_s.orders.size()) >= Shops::kMaxOrders) {
				return;
			}
			Pool();
			// what of theirs the shop deals in, as much as they want it
			float w[sim::kItemCats]{}, sum = 0.0f;
			for (int c = 0; c < sim::kItemCats; ++c) {
				if (sim::Sells(a_s.kind, static_cast<sim::ItemCat>(c)) && !g_pool[c].empty()) {
					w[c] = (std::max)(a_v.wants.want[c], 0.0f) * (std::max)(sim::Profile(a_s.kind).affinity[c], 0.0f);
					sum += w[c];
				}
			}
			if (sum <= 0.0f) {
				return;
			}
			float r = std::uniform_real_distribution<float>(0.0f, sum)(g_rng);
			int   cat = 0;
			for (; cat < sim::kItemCats - 1 && r > w[cat]; ++cat) {
				r -= w[cat];
			}
			// within their means (a little over: they'd save for it), and not out on the shelves now
			std::vector<Shops::Stack> stacks;
			Shops::Stock(a_s, stacks);
			const int                              cap = (std::max)(25, a_v.wants.purse * 3 / 2);
			std::vector<const RE::TESBoundObject*> fits;
			for (const auto* o : g_pool[cat]) {
				const int v = o->GetGoldValue();
				if (v >= 2 && v <= cap && std::none_of(stacks.begin(), stacks.end(), [&](const Shops::Stack& st) { return st.item == o; })) {
					fits.push_back(o);
				}
			}
			if (fits.empty()) {
				return;
			}
			const auto* item = fits[std::uniform_int_distribution<std::size_t>(0, fits.size() - 1)(g_rng)];
			using C = sim::ItemCat;
			const auto c = static_cast<C>(cat);
			const bool fewOf = c == C::Food || c == C::Drink || c == C::Ingredient || c == C::Potion || c == C::Poison || c == C::OreIngot || c == C::Hide;
			const int  v = item->GetGoldValue();
			const int  count = fewOf ? (std::min)(std::uniform_int_distribution<int>(1, 4)(g_rng), (std::max)(1, cap / (std::max)(v, 1))) : 1;
			const float price = (std::max)(a_s.state.markup, sim::Profile(a_s.kind).suggestedMarkup);
			const int  pay = (std::max)(count, static_cast<int>(std::round(v * count * price * 1.35f)));
			auto*       actor = ActorOf(a_v);
			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			if (!Shops::AddOrder(a_s, item, count, pay, name, a_v.actor)) {
				return;
			}
			const char*       in = item->GetName();
			const std::string what = count > 1 ? fmt::format("{} {}", count, in) : std::string(in);
			World::Notify(Lang::F("{who} asks if you could get {what}: {gold} gold, within a week (the ledger's counting table)", fmt::arg("who", name && *name ? name : Lang::T("Someone")),
							  fmt::arg("what", what), fmt::arg("gold", pay)),
				"UIQuestNew");
			Log(fmt::format("  orders {} ({} gold)", what, pay));
		}

		// served by you at the counter: a tip (the sooner, the more), and your Speech for the haggling
		void ServedByYou(Visitor& a_v, Shops::Shop& a_s)
		{
			int total = 0;
			for (const auto& o : a_v.owed) {
				total += o.gold;
			}
			auto*       actor = ActorOf(a_v);
			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			const int   tip = total > 0 && a_v.tipShare > 0.0f ? (std::max)(1, static_cast<int>(std::round(total * a_v.tipShare))) : 0;
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				player->AddSkillExperience(RE::ActorValue::kSpeech, 1.0f + total * 0.05f);
			}
			if (tip > 0) {
				Shops::Tip(a_s, tip, name);
				World::Notify(Lang::F("{who} left you a {gold} gold tip", fmt::arg("who", name && *name ? name : Lang::T("Someone")), fmt::arg("gold", tip)), "ITMCoinPouchUp");
			}
		}

		// what they took, paid for (at the counter; or as they go, if they never got there: no gold lost)
		void PayUp(Visitor& a_v, Shops::Shop& a_s)
		{
			auto*       actor = ActorOf(a_v);
			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			for (const auto& o : a_v.owed) {
				int n = o.count, gold = o.gold;
				if (o.chest) {
					// (asked for at the tavern's counter: brought from its chest now, as many as are left)
					auto* ch = World::ByID(o.chest);
					int   have = 0;
					if (ch) {
						auto inv = ch->GetInventory([&](RE::TESBoundObject& a_o) { return &a_o == o.item; });
						for (const auto& [item, data] : inv) {
							have += data.first;
						}
					}
					n = (std::min)(n, have);
					if (n <= 0) {
						Log(fmt::format("  {}: none of {} left in the chest: not sold", name ? name : "?", o.item && o.item->GetName() ? o.item->GetName() : "?"));
						continue;
					}
					ch->RemoveItem(const_cast<RE::TESBoundObject*>(o.item), n, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
					gold = o.gold * n / (std::max)(1, o.count);
				}
				Shops::Paid(a_s, o.item, n, gold, o.who, name, true);
			}
			a_v.owed.clear();
		}

		// the tavern: food or drink, had here, sat at a table after
		// What it is at a table: 0 neither (not food), 1 something to eat, 2 something to drink
		int FareKind(const RE::TESBoundObject* a_item)
		{
			if (!a_item || !a_item->Is(RE::FormType::AlchemyItem)) {
				return 0;
			}
			const auto* al = static_cast<const RE::AlchemyItem*>(a_item);
			if (!al->IsFood()) {
				return 0;
			}
			const std::string nm = al->GetName() ? al->GetName() : "";
			static const char* kDrinks[] = { "Mead", "Wine", "Ale", "Beer", "Milk", "Juice", "Water", "Brandy", "Cider", "Rum", "Sujamma", "Flin", "Shein", "Matze", "Tea", "Mazte" };
			const bool drink = std::any_of(std::begin(kDrinks), std::end(kDrinks), [&](const char* d) { return nm.find(d) != std::string::npos; });
			return drink ? 2 : 1;
		}

		void Fare(Visitor& a_v, const RE::TESBoundObject* a_item)
		{
			if (const int k = FareKind(a_item); k) {
				(k == 2 ? a_v.drinks : a_v.food) += 1;
			}
		}

		// At the tavern's counter: what they'll have, of what's in its chests (less what others have asked for and not
		// had yet), as at a shelf; owed, brought from the chest when they pay. False: nothing they'd have
		bool TavernOrder(Visitor& a_v, Shops::Shop& a_s)
		{
			std::vector<Shops::Stack> stacks;
			auto                      all = Shops::StorageStock(a_s, stacks);
			for (auto& it : all) {
				const auto& st = stacks[it.key];
				for (const auto& o : g_visitors) {
					if (o.shop != a_s.id) {
						continue;
					}
					for (const auto& ow : o.owed) {
						if (ow.chest == st.shelf && ow.item == st.item) {
							it.count -= ow.count;
						}
					}
				}
			}
			// (only what's had at a table: food and drink)
			std::erase_if(all, [&](const sim::StockItem& a_i) { return a_i.count <= 0 || a_i.key >= stacks.size() || !FareKind(stacks[a_i.key].item); });
			if (all.empty()) {
				return false;
			}
			float d = 0.0f;
			auto  sales = sim::Visit(a_s.state, a_v.wants, all, g_rng, d);
			// One thing to eat and one to drink, at most: one of each (what they paid for the rest, back in their purse)
			{
				bool hadFood = false, hadDrink = false;
				for (auto& sale : sales) {
					const int k = sale.key < stacks.size() && sale.count > 0 ? FareKind(stacks[sale.key].item) : 0;
					bool&     had = k == 2 ? hadDrink : hadFood;
					if (!k || had) {
						sale.count = 0;
						continue;
					}
					had = true;
					if (sale.count > 1) {
						sale.gold = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(sale.gold) / sale.count)));
						sale.count = 1;
					}
				}
			}
			a_s.state.reputation = sim::ClampRep(a_s.state.reputation + d * 0.5f);
			std::string what;
			for (const auto& sale : sales) {
				if (sale.key >= stacks.size() || sale.count <= 0) {
					continue;
				}
				const auto& st = stacks[sale.key];
				a_v.owed.push_back({ st.item, sale.count, sale.gold, sale.who, st.shelf });
				Fare(a_v, st.item);
				a_v.wants.purse -= sale.gold;
				a_v.bought += 1;
				what += fmt::format("{}{} x{}", what.empty() ? "" : ", ", st.item->GetName() ? st.item->GetName() : "?", sale.count);
			}
			if (a_v.owed.empty()) {
				return false;
			}
			Log(fmt::format("  at the tavern: up to the counter for {} (from the Shop Chest)", what));
			return true;
		}

		void TakePicks(Visitor& a_v, Shops::Shop& a_s)
		{
			auto*       actor = ActorOf(a_v);
			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			const bool  atCounter = a_v.interior && (HandIn(a_s) || YouServe(a_s));
			// (the tavern: one thing to eat and one to drink, at most, of one each; nothing else)
			if (a_s.kind == sim::ShopKind::Tavern) {
				bool hadFood = a_v.food > 0, hadDrink = a_v.drinks > 0;
				for (auto& p : a_v.picks) {
					const int k = FareKind(p.stack.item);
					bool&     had = k == 2 ? hadDrink : hadFood;
					if (!k || had) {
						p.sale.count = 0;
						continue;
					}
					had = true;
					if (p.sale.count > 1) {
						p.sale.gold = (std::max)(1, static_cast<int>(std::lround(static_cast<double>(p.sale.gold) / p.sale.count)));
						p.sale.count = 1;
					}
				}
				std::erase_if(a_v.picks, [](const Visitor::Pick& a_p) { return a_p.sale.count <= 0; });
			}
			for (const auto& p : a_v.picks) {
				// (the tavern: something to eat or drink here, sat at a table after)
				if (a_s.kind == sim::ShopKind::Tavern) {
					Fare(a_v, p.stack.item);
				}
				if (atCounter) {
					// off the shelf now, paid for at the counter
					if (const int n = Shops::TakeOff(a_s, p.stack, p.sale.count); n > 0) {
						a_v.owed.push_back({ p.stack.item, n, p.sale.gold, p.sale.who });
					}
				} else {
					Shops::Sold(a_s, p.stack, p.sale.count, p.sale.gold, p.sale.who, name, true);
				}
				a_v.wants.purse -= p.sale.gold;
				a_v.bought += 1;
			}
			a_v.picks.clear();
		}

		// chosen at a shelf: over to stand beside the thing itself, to pick it up (none, or no way: taken from here)
		bool GoToPick(Visitor& a_v, Shops::Shop& a_s)
		{
			auto* actor = ActorOf(a_v);
			auto* thing = a_v.picks.empty() ? nullptr : PickedThing(a_v.picks.front().stack);
			if (!actor || !thing) {
				return false;
			}
			const auto pos = actor->GetPosition();
			if (World::Dist2D(pos, thing->GetPosition()) < 75.0f) {
				a_v.looking = thing->GetFormID();
				actor->SetHeading(World::Yaw(pos, thing->GetPosition()));
				a_v.phase = Phase::Taking;
				a_v.timer = 0.0f;
				return true;
			}
			// beside the thing, on this side of the shelf and this floor, in sight of it (the nearest open floor to it had
			// been the far side of the wall behind the shelf, or the floor below: taken from there, through it)
			bool ok = false;
			const auto spot = g_grid.NearestFree(V2(thing->GetPosition()), ok, 8);
			if (!ok || std::fabs(spot.z - pos.z) > 40.0f || std::hypot(spot.x - thing->GetPosition().x, spot.y - thing->GetPosition().y) > 100.0f ||
				!InSightOf(thing, thing->GetPosition() + RE::NiPoint3(0.0f, 0.0f, 10.0f), spot, actor)) {
				return false;  // (no floor right by it, on this side and this floor: left on the shelf)
			}
			auto path = PathAround(a_v, V2(pos), spot);
			if (path.empty()) {
				return false;
			}
			(void)a_s;
			Hold(actor, false);
			a_v.path = std::move(path);
			NewWalk(a_v);
			a_v.looking = thing->GetFormID();
			a_v.phase = Phase::Walking;
			a_v.after = Phase::Taking;
			return true;
		}

		void Update(Visitor& a_v, Shops::Shop& a_s, float a_dt, bool& a_done)
		{
			auto* actor = ActorOf(a_v);
			if (!actor || actor->IsDead() || actor->IsInCombat()) {
				a_done = true;
				return;
			}
			// taken out of the world (disabled from the console, by another mod): the visit's over. Horgeir, disabled, had
			// stayed a customer, walked and called up to pay where he couldn't, and everyone after waited on him
			if (actor->IsDisabled()) {
				const char* n = actor->GetDisplayFullName();
				Log(fmt::format("{} was disabled: the visit's over", n ? n : "?"));
				a_done = true;
				return;
			}
			a_v.age += a_dt;
			if (a_v.interior && a_v.age > 2.0f && a_v.phase != Phase::Leaving) {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (player && actor->GetParentCell() != player->GetParentCell()) {
					const char* n = actor->GetDisplayFullName();
					Log(fmt::format("{} went off out of the shop: the visit's over", n ? n : "?"));
					a_done = true;  // (nothing bought by someone who isn't here)
					return;
				}
			}
			if (a_v.closeDoorIn > 0.0f && (a_v.closeDoorIn -= a_dt) <= 0.0f) {
				if (auto* door = ExitDoor(a_s)) {
					RE::BGSOpenCloseForm::SetOpenState(door, false, false);
				}
			}
			// A shop whose floor above isn't theirs (the Blacksmith's, the Alchemy's): going up its stairs on the way
			// somewhere downstairs, they're stopped at once, and on to somewhere else. The game walks each leg its own way,
			// and where the ground floor's navmesh is in pieces it went round by the floor above: up the Alchemy's stairs
			if (GroundFloorOnly(a_s.kind) && a_v.interior && a_v.phase == Phase::Walking && !a_v.path.empty() &&
				a_v.path.back().z - g_floorZ < 60.0f) {
				auto* me = ActorOf(a_v);
				if (me && me->GetPosition().z - g_floorZ > 70.0f && !a_v.climbStopped) {
					a_v.climbStopped = true;
					Log(fmt::format("{}: going up the stairs on the way to somewhere downstairs: stopped, somewhere else",
						me->GetDisplayFullName() ? me->GetDisplayFullName() : "?"));
					Hold(me, true);
					a_v.flag.reset();
					a_v.path.clear();
					if (a_v.after == Phase::Leaving) {
						a_v.phase = Phase::Leaving;
					} else {
						a_v.looking = 0;
						PlanNext(a_v, a_s);
					}
				} else if (me && me->GetPosition().z - g_floorZ < 30.0f) {
					a_v.climbStopped = false;
				}
			}
			// on their last steps out, up to the door: it opens as they come up to it
			if (a_v.toDoor && !a_v.doorOpened && a_v.phase == Phase::Walking) {
				auto* door = ExitDoor(a_s);
				auto* me = ActorOf(a_v);
				if (door && me && World::Dist2D(me->GetPosition(), door->GetPosition()) < 170.0f) {
					RE::BGSOpenCloseForm::SetOpenState(door, true, false);
					a_v.doorOpened = true;
				}
			}
			// no torches in the shop (their AI lights one in a dim room): put away whenever one's in hand
			{
				a_v.torchCheck -= a_dt;
				if (a_v.torchCheck <= 0.0f) {
					a_v.torchCheck = 0.5f;
					for (const bool left : { true, false }) {
						auto* held = actor->GetEquippedObject(left);
						if (held && held->Is(RE::FormType::Light)) {
							if (auto* eq = RE::ActorEquipManager::GetSingleton()) {
								eq->UnequipObject(actor, held->As<RE::TESBoundObject>(), nullptr, 1, nullptr, false, true, false, true);
							}
						}
					}
				}
			}
			// Stood still (looking at a shelf, paying, waiting, stepped aside): what they walked to last, the marker at the
			// floor at their feet, is what their eyes stay on; they stood looking down at it (or up at one left on the
			// stairs). It's put where they face, a couple of metres on at eye height, so they look straight ahead
			if ((a_v.eyeCheck -= a_dt) <= 0.0f) {
				a_v.eyeCheck = 0.5f;
				// (never while a walk's on: the marker is where the walk goes)
				// (giving way mid-walk, stood: the walk's asked for afresh after, the marker put back then. Jaspar stood
				// letting others by, looking up at the floor above, where his walk was going)
				const bool still = a_v.phase == Phase::Wandering || a_v.phase == Phase::Browsing || a_v.phase == Phase::Taking ||
				                   a_v.phase == Phase::Paying || (a_v.phase == Phase::Walking && a_v.aside && a_v.path.empty()) ||
				                   (a_v.phase == Phase::Walking && a_v.yieldFor > 0.0f);
				if (auto* marker = still ? World::ByID(a_v.marker) : nullptr) {
					const auto  at = actor->GetPosition();
					const float yaw = actor->GetAngleZ();
					const RE::NiPoint3 eye(at.x + std::sin(yaw) * 200.0f, at.y + std::cos(yaw) * 200.0f, at.z + 115.0f * actor->GetScale());
					if (World::Dist2D(marker->GetPosition(), eye) > 15.0f || std::fabs(marker->GetPosition().z - eye.z) > 15.0f) {
						World::MoveRef(marker, eye, 0.0f);
					}
				}
			}
			const auto pos = actor->GetPosition();
			// Fallen through the floor (pressed hard into a table or a shelf, the game's physics can drop someone through
			// it, and they fall for ever): back where they last stood on it, and on with their visit from there
			if (a_v.interior) {
				if (pos.z > g_floorZ - 60.0f && (pos.x != 0.0f || pos.y != 0.0f) && actor->Is3DLoaded()) {
					a_v.lastGood = pos;
					a_v.hasGood = true;
				} else if (a_v.hasGood && pos.z < g_floorZ - 300.0f) {
					Log(fmt::format("{}: fell through the floor (at {:.0f},{:.0f},{:.0f}): back on it at {:.0f},{:.0f}",
						actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", pos.x, pos.y, pos.z, a_v.lastGood.x, a_v.lastGood.y));
					actor->SetPosition(a_v.lastGood + RE::NiPoint3(0.0f, 0.0f, 8.0f), true);
					a_v.flag.reset();
					a_v.path.clear();
					a_v.still = 0.0f;
					a_v.retries = 0;
					a_v.slides = 0;
					a_v.lastPos = a_v.lastGood;
					Hold(actor, true);
					if (a_v.phase == Phase::Walking) {
						a_v.phase = a_v.after == Phase::Leaving ? Phase::Leaving : Phase::Wandering;
						a_v.timer = 0.0f;
					}
					return;
				}
			}
			// (no word as they come in or pass you: the game's hellos are mostly "Hmm?" and "What?", which sounded like
			// a greeting. A hum only over what's on a table or shelf, wondering whether to buy it: Browsing)
			// standing still a long time while meant to be walking: stuck on something. Measured from where they last
			// were 30 units off (frame to frame, someone walking moves under 4 units, and was counted as standing still:
			// a long walk, up a stair, ended in a nudge). Only while walking.
			if (a_v.phase == Phase::Walking && !a_v.path.empty() && a_v.yieldFor <= 0.0f) {  // (not while giving way: stood still on purpose)
				if (pos.GetDistance(a_v.lastPos) > 30.0f) {
					a_v.still = 0.0f;
					a_v.lastPos = pos;
				} else {
					a_v.still += a_dt;
				}
			} else {
				a_v.still = 0.0f;
				a_v.lastPos = pos;
			}
			// Heading out of the door mid-visit: their own plans taking over between one walk and the next (come the
			// evening, home: they came in, stood by the door and went). Turned back to what they were doing; the third
			// time, they go: paid up on the way out, as anyone leaving
			// (not paying, or on the way to: a counter by the door had them taken for heading out, and they went with the
			// gold paid but never at the counter)
			if (a_v.interior && a_v.age > 3.0f && a_v.phase != Phase::Leaving && a_v.phase != Phase::Seated && a_v.phase != Phase::Paying &&
				!(a_v.phase == Phase::Walking && (a_v.after == Phase::Leaving || a_v.after == Phase::Paying || a_v.after == Phase::Seated)) && !a_v.called &&
				(a_v.doorCheck += a_dt) > 0.25f) {
				a_v.doorCheck = 0.0f;
				auto*       door = ExitDoor(a_s);
				const float d = door ? pos.GetDistance(door->GetPosition()) : 1e9f;
				const bool  closing = d < a_v.doorD - 4.0f;
				a_v.doorD = d;
				if (door && d < 150.0f && closing) {
					const char* n = actor->GetDisplayFullName();
					if (++a_v.turnedBack >= 3) {
						Log(fmt::format("{} kept heading out of the door: lets them go", n ? n : "?"));
						a_v.planAt = a_v.plan.size();
						a_v.flag.reset();
						a_v.path.clear();
						a_v.phase = Phase::Leaving;
					} else {
						Log(fmt::format("{} was heading out of the door mid-visit: turned back", n ? n : "?"));
						a_v.flag.reset();
						a_v.path.clear();
						Hold(actor, true);
						if (a_v.after == Phase::Browsing && a_v.planAt > 0 && a_v.looking) {
							--a_v.planAt;  // (back to where they were going)
						}
						a_v.looking = 0;
						a_v.phase = Phase::Walking;
						a_v.after = Phase::Browsing;  // (no path: the next stop is planned)
					}
				}
			}
			// just in: looking round for a few seconds, then off to the first thing they want to see (at once if
			// someone's on their way out close by: not stood in the doorway in their way)
			if (a_v.wander > 0.0f && a_v.phase == Phase::Wandering) {
				for (const auto& o : g_visitors) {
					auto* oa = &o != &a_v && o.after == Phase::Leaving && o.phase == Phase::Walking ? ActorOf(o) : nullptr;
					if (oa && World::Dist2D(oa->GetPosition(), pos) < 250.0f) {
						a_v.wander = (std::min)(a_v.wander, 0.01f);
						break;
					}
				}
			}
			// Passing you: a word to you (the game's own hellos, in their voice: "Need something?", "Good evening."), once a
			// visit, now and then
			if (!a_v.greetedYou && a_v.interior && a_v.age > 4.0f &&
				(a_v.phase == Phase::Walking || a_v.phase == Phase::Browsing || a_v.phase == Phase::Wandering)) {
				if (auto* player = RE::PlayerCharacter::GetSingleton();
					player && World::Dist2D(player->GetPosition(), pos) < 220.0f && std::fabs(player->GetPosition().z - pos.z) < 100.0f) {
					a_v.greetedYou = true;
					// ("Good morning." / "Good afternoon." / "Good evening.", by the hour: the game's hellos were mostly
					// "What do you need?", a shopkeeper's line, not a customer's)
					const float hour = RE::Calendar::GetSingleton() ? RE::Calendar::GetSingleton()->GetHour() : 12.0f;
					ChatLine(actor, hour < 12.0f ? EspIds::ChatPool::GreetMorning : hour < 18.0f ? EspIds::ChatPool::GreetAfternoon : EspIds::ChatPool::GreetEvening,
						0.35f, &a_v);
				}
			}
			// The bard playing: those stood about within earshot clap now and then, and some dance (the game's own idles:
			// IdleApplaud2-5; Cicero's jig, IdleCiceroDance1-3), turned to the bard
			if (a_v.dancing > 0.0f && (a_v.dancing -= a_dt) <= 0.0f) {
				actor->NotifyAnimationGraph("IdleStop");
			}
			if (a_v.interior && a_v.phase == Phase::Wandering && a_v.path.empty() && !a_v.called && a_v.dancing <= 0.0f) {
				if (RE::NiPoint3 bard; Bard::Playing(a_s.id, bard) && World::Dist2D(bard, pos) < 900.0f && (a_v.cheerIn -= a_dt) <= 0.0f) {
					a_v.cheerIn = std::uniform_real_distribution<float>(15.0f, 35.0f)(g_rng);
					const int roll = static_cast<int>(g_rng() % 100);
					static const RE::FormID kClap[] = { 0x000D8730, 0x000D8731, 0x000D8732, 0x000D8733 };
					static const RE::FormID kDance[] = { 0x000F7C8A, 0x000F7C8B, 0x00103653 };
					const bool dance = roll < 20;
					if (dance || roll < 75) {
						const RE::FormID id = dance ? kDance[g_rng() % std::size(kDance)] : kClap[g_rng() % std::size(kClap)];
						auto*            idle = RE::TESForm::LookupByID<RE::TESIdleForm>(id);
						auto*            proc = actor->GetActorRuntimeData().currentProcess;
						actor->SetHeading(World::Yaw(pos, bard));
						if (idle && proc && proc->PlayIdle(actor, idle, nullptr)) {
							if (dance) {
								a_v.dancing = std::uniform_real_distribution<float>(6.0f, 10.0f)(g_rng);
							}
							const char* who = actor->GetDisplayFullName();
							Log(fmt::format("{}: {} to the bard", who && *who ? who : "?", dance ? "dances" : "claps"));
						}
					}
				}
			}
			// kept waiting in the line to pay: a word about it ("Make it quick.", "I haven't got all day..."), once a visit
			if (a_v.interior && a_v.queueing && !a_v.called && !a_v.grumbled && a_v.payFrom >= 0.0f && g_chatClock - a_v.payFrom > 30.0f) {
				a_v.grumbled = true;
				ChatLine(actor, EspIds::ChatPool::Impatient, 0.5f, &a_v);
			}
			// (the tavern: lingering before asking. Stood a while where they went: then somewhere else, or up to ask)
			if (a_v.lingerFor > 0.0f) {
				a_v.lingerFor -= a_dt;
			}
			if (a_v.idleAt > 0.0f && a_v.phase == Phase::Wandering && !a_v.queueing && a_v.path.empty() && (a_v.idleAt -= a_dt) <= 0.0f) {
				a_v.idleAt = 0.0f;
				a_v.flag.reset();
				a_v.looking = 0;
				a_v.after = Phase::Browsing;
				a_v.phase = Phase::Walking;  // (no path: the next stop is planned)
			}
			if (a_v.wander > 0.0f && (a_v.wander -= a_dt) <= 0.0f) {
				a_v.flag.reset();
				a_v.path.clear();
				a_v.looking = 0;
				a_v.after = Phase::Browsing;
				a_v.phase = Phase::Walking;  // (no path: the next stop is planned)
			}
			// standing (looking round, at a shelf, at the counter): on the do-nothing package, put back if it's lost
			if (a_v.phase == Phase::Browsing || a_v.phase == Phase::Paying || (a_v.phase == Phase::Wandering && a_v.path.empty())) {
				static float s_check = 0.0f;
				if ((s_check += a_dt) > 0.5f) {
					s_check = 0.0f;
					HoldStill(actor);
				}
			}
			switch (a_v.phase) {
			case Phase::Wandering:
				if (a_v.queueing) {
					a_v.timer += a_dt;  // (waiting their turn at the counter: stood in line)
					if (a_v.wander <= 0.0f) {
						a_v.wander = 2.0f;  // (just got to their place in line: a couple of seconds, and looked at again)
					}
					break;
				}
				{
					// Stood where they are, looking round: no random steps about. A few steps to somewhere free nearby, each
					// time they waited (for a shelf someone was at, for room upstairs), had them walk in circles round the
					// shop, and by the door into its walls (Estel)
					a_v.timer += a_dt;
					break;
				}
			case Phase::Walking:
				{
					// stepped aside: there till the one they made way for is by, then on where they were going
					if (a_v.aside && a_v.path.empty()) {
						a_v.asideWait += a_dt;
						const Visitor* goer = nullptr;
						for (const auto& o : g_visitors) {
							if (o.actor == a_v.asideFor) {
								goer = &o;
							}
						}
						auto*      ga = goer ? ActorOf(*goer) : nullptr;
						const bool by = !ga || goer->phase != Phase::Walking || goer->path.empty() || a_v.asideWait > 8.0f ||
						                (a_v.asideWait > 0.5f && NearWay(*goer, V2(ga->GetPosition()), a_v.asideFrom) > 70.0f &&
											World::Dist2D(ga->GetPosition(), pos) > 90.0f);
						if (!by) {
							break;
						}
						a_v.aside = false;
						const auto back = a_v.resumeTo;
						Log(fmt::format("{}: {} is by: on again", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
							ga && ga->GetDisplayFullName() ? ga->GetDisplayFullName() : "the other"));
						// (looking round, or waiting in line: on from where they stepped to. Waiting in line, they're looked
						// at again at once, and walk back to their place)
						if (a_v.resumeAfter == Phase::Wandering) {
							a_v.wander = (std::max)(a_v.resumeWander, a_v.queueing ? 0.1f : 1.0f);
							a_v.phase = Phase::Wandering;
							a_v.inLine = false;
							a_v.timer = 0.0f;
							break;
						}
						if (std::hypot(back.x - pos.x, back.y - pos.y) < 40.0f) {
							a_v.phase = a_v.resumeAfter;
							a_v.timer = 0.0f;
							break;
						}
						auto way = PathAround(a_v, V2(pos), back);
						a_v.path = way.size() >= 2 ? std::move(way) : std::vector<sim::Vec2>{ V2(pos), back };
						NewWalk(a_v);
						a_v.after = a_v.resumeAfter;
						break;
					}
					if (a_v.path.empty()) {
						PlanNext(a_v, a_s);
						if (a_v.path.empty() && a_v.phase == Phase::Walking) {
							a_v.phase = Phase::Leaving;
						}
						break;
					}
					// Someone just ahead: give way a moment (of two walking at each other, one gives way: never both), then
					// on; someone stood in the way twice running: a way round them
					if (a_v.yieldFor > 0.0f) {
						if ((a_v.yieldFor -= a_dt) <= 0.0f) {
							a_v.flag.reset();  // (on again: the leg asked for afresh)
						}
						break;
					}
					// Looking ahead (every 0.3 s, up to about 2.5 m along their way): someone there is seen to before they meet, never
					// walked into and stopped at. Coming the other way: each keeps to their right, a step over, and on (both do, so they
					// pass, neither stopping). Stood there (looking at a shelf, paying, waiting): a way round them now, or they step aside
					// if only looking round. Crossing in front: the one without the way slows a moment and lets them by. Going the same
					// way, ahead: followed. (They had walked on till they bumped, then stood two seconds, again and again)
					if ((a_v.aheadCheck += a_dt) > 0.3f && a_v.leg < a_v.path.size() && !a_v.aside) {
						a_v.aheadCheck = 0.0f;
						const auto& to = a_v.path[a_v.leg];
						float       hx = to.x - pos.x, hy = to.y - pos.y;
						const float hl = std::sqrt(hx * hx + hy * hy);
						if (hl > 1.0f) {
							hx /= hl, hy /= hl;
							Visitor*   ahead = nullptr;
							RE::Actor* aheadA = nullptr;
							float      aheadAlong = 1e9f;
							for (auto& o : g_visitors) {
								auto* oa = &o != &a_v && o.shop == a_v.shop ? ActorOf(o) : nullptr;
								if (!oa) {
									continue;
								}
								const auto  op = oa->GetPosition();
								const float ox = op.x - pos.x, oy = op.y - pos.y;
								const float along = ox * hx + oy * hy, side = std::fabs(ox * hy - oy * hx);
								if (along < 10.0f || along > 170.0f || side > 55.0f || std::fabs(op.z - pos.z) > 60.0f) {
									continue;
								}
								if (along < aheadAlong) {
									aheadAlong = along;
									ahead = &o;
									aheadA = oa;
								}
							}
							const char* me = actor->GetDisplayFullName();
							const bool  recent = ahead && a_v.dodgeFor == ahead->actor && g_chatClock - a_v.dodgeAt < 3.0f;
							if (ahead && !recent) {
								const auto  op = aheadA->GetPosition();
								const char* them = aheadA->GetDisplayFullName();
								const bool  theyWalk = ahead->phase == Phase::Walking && ahead->yieldFor <= 0.0f && ahead->leg < ahead->path.size() && !ahead->path.empty();
								float       ohx = 0.0f, ohy = 0.0f;
								if (theyWalk) {
									const auto& ot = ahead->path[ahead->leg];
									const float ol = std::hypot(ot.x - op.x, ot.y - op.y);
									if (ol > 1.0f) {
										ohx = (ot.x - op.x) / ol, ohy = (ot.y - op.y) / ol;
									}
								}
								const float dot = ohx * hx + ohy * hy;
								// a step over, to their right, a little way on: free floor, and a clear line there and on to where they
								// were going (no way: a smaller step; none: as before, below)
								auto keepRight = [&]() {
									const float rx = hy, ry = -hx;
									const float on = std::clamp(aheadAlong * 0.5f, 30.0f, 70.0f);
									for (const float off : { 45.0f, 30.0f }) {
										const sim::Vec2 want{ pos.x + hx * on + rx * off, pos.y + hy * on + ry * off, pos.z };
										bool            ok = false;
										const auto      q = g_grid.NearestFree(want, ok, 1);
										if (!ok || std::hypot(q.x - want.x, q.y - want.y) > 16.0f || std::fabs(q.z - pos.z) > 40.0f ||
											!g_grid.LineFree(V2(pos), q) || !g_grid.LineFree(q, to)) {
											continue;
										}
										a_v.path.insert(a_v.path.begin() + static_cast<std::ptrdiff_t>(a_v.leg), q);
										a_v.flag.reset();
										a_v.legAge = 0.0f;
										return true;
									}
									return false;
								};
								a_v.dodgeFor = ahead->actor;
								a_v.dodgeAt = g_chatClock;
								if (theyWalk && dot < -0.5f) {
									// coming the other way
									if (keepRight()) {
										Log(fmt::format("{}: {} coming the other way: keeps to the right", me ? me : "?", them ? them : "?"));
									} else if (ahead->actor < a_v.actor && aheadAlong < 90.0f) {
										Hold(actor, true);
										a_v.yieldFor = 0.6f;  // (no room to their right: one of the two waits a moment, never both)
									}
								} else if (theyWalk && dot > 0.5f) {
									// the same way, ahead of them: followed (only when right on their heels, a moment's pause)
									if (aheadAlong < 45.0f) {
										Hold(actor, true);
										a_v.yieldFor = 0.4f;
									}
								} else if (theyWalk) {
									// across their way: of the two, the one without the way lets the other by (never both)
									const auto key = std::minmax(a_v.actor, ahead->actor);
									auto       wit = g_way.find(key);
									const bool theirs = wit != g_way.end() && g_chatClock <= wit->second.until ? wit->second.who != a_v.actor : ahead->actor < a_v.actor;
									if (theirs && aheadAlong < 120.0f) {
										Hold(actor, true);
										a_v.yieldFor = 0.7f;
										Log(fmt::format("{}: {} crossing ahead: lets them by", me ? me : "?", them ? them : "?"));
									}
								} else if (ahead->phase == Phase::Wandering && !ahead->aside && !ahead->called && StepAside(*ahead, a_v)) {
									a_v.blockedBy = 0;  // (looking round in their way: they step aside, and we go on)
								} else {
									// stood in the way (at a shelf, paying, waiting): round them, before reaching them
									auto p = PathAround(a_v, V2(pos), a_v.path.back());
									float oldLen = hl, newLen = 0.0f;
									for (std::size_t i = a_v.leg + 1; i < a_v.path.size(); ++i) {
										oldLen += std::hypot(a_v.path[i].x - a_v.path[i - 1].x, a_v.path[i].y - a_v.path[i - 1].y);
									}
									for (std::size_t i = 1; i < p.size(); ++i) {
										newLen += std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y);
									}
									if (p.size() >= 2 && newLen < oldLen + 300.0f) {
										a_v.path = std::move(p);
										a_v.leg = 0;
										a_v.flag.reset();
										a_v.legAge = 0.0f;
										Log(fmt::format("{}: {} stood in the way ahead: round them before reaching them", me ? me : "?", them ? them : "?"));
									} else if (keepRight()) {
										Log(fmt::format("{}: {} stood in the way ahead: a step round them", me ? me : "?", them ? them : "?"));
									}
								}
							}
							if (a_v.yieldFor > 0.0f) {
								break;
							}
						}
					}
					a_v.legAge += a_dt;
					const bool started = a_v.flag != nullptr;
					const int  st = started ? a_v.flag->state.load() : -1;
					const auto& wp = a_v.path[(std::min)(a_v.leg, a_v.path.size() - 1)];
					// (on the way out, the last leg: by the door is there. Everyone leaving made for the one spot just
					// inside it, where those coming in stand looking round: they jostled there a minute)
					const bool  lastOut = a_v.after == Phase::Leaving && a_v.leg + 1 >= a_v.path.size();
					bool        close = World::Dist2D(pos, RE::NiPoint3(wp.x, wp.y, pos.z)) < (lastOut ? 120.0f : 40.0f);
					// (on to the next leg the moment its point's in clear sight, a body's width wide, from where they are:
					// not walked to each corner first. Sofie took 22 s over 8 legs to a shelf a few metres off, slowing
					// and turning at every one)
					if (!close && started && !a_v.aside && a_v.leg + 1 < a_v.path.size() && (a_v.skipCheck -= a_dt) <= 0.0f) {
						a_v.skipCheck = 0.25f;
						const auto& nx = a_v.path[a_v.leg + 1];
						close = std::fabs(nx.z - pos.z) < 30.0f && std::fabs(wp.z - pos.z) < 30.0f && g_grid.LineClear(V2(pos), nx);
					}
					if (!started || st == 1 || close) {
						if (started && (st == 1 || close)) {
							++a_v.leg;
							a_v.retries = 0;
							a_v.jams = 0;
							// (not the side steps: a step the game takes as done at once, never moving, had them step
							// again and again, for ever, at the same spot)
						}
						if (a_v.leg >= a_v.path.size() && a_v.aside) {
							a_v.flag.reset();
							a_v.path.clear();  // (stepped aside: they wait here, above, till the other's by)
							Hold(actor, true);
							if (auto* ga = RE::TESForm::LookupByID<RE::Actor>(a_v.asideFor)) {
								actor->SetHeading(World::Yaw(pos, ga->GetPosition()));  // (watching them by)
							}
							break;
						}
						if (a_v.leg >= a_v.path.size()) {
							a_v.flag.reset();
							a_v.path.clear();
							a_v.stuckAt.clear();  // (got there)
							a_v.stuckWalks = 0;
							a_v.stuckFor = 0;
							Hold(actor, true);  // (there: they stay while they look, pay, or look round)
							a_v.phase = a_v.after;
							a_v.timer = 0.0f;
							if (a_v.facing && a_v.after != Phase::Taking) {
								actor->SetHeading(*a_v.facing);  // (square on to the face they stand at)
							} else if (a_v.looking) {
								if (auto* r = World::ByID(a_v.looking)) {
									actor->SetHeading(World::Yaw(pos, r->GetPosition()));
								}
							}
							break;
						}
						if (!WalkTo(a_v, a_v.path[a_v.leg])) {
							a_v.flag.reset();
						}
						break;
					}
					// Run into someone (two after the same way, bumping and bumping): one goes round, the other stands still
					// till they're by. Someone stood (looking at a shelf, paying): we go round them. Both walking: the one
					// with the way goes round, the other's held where they are a moment (nobody stepping back into them)
					if (a_v.still > 1.0f && a_v.yieldFor <= 0.0f && !a_v.path.empty() && a_v.jams < 6) {
						Visitor*   other = nullptr;
						RE::Actor* otherA = nullptr;
						float      best = 85.0f;
						for (auto& o : g_visitors) {
							auto* oa = &o != &a_v && o.shop == a_v.shop ? ActorOf(o) : nullptr;
							if (!oa) {
								continue;
							}
							const auto  op = oa->GetPosition();
							const float d = std::hypot(op.x - pos.x, op.y - pos.y);
							if (d < best && std::fabs(op.z - pos.z) < 60.0f) {
								best = d;
								other = &o;
								otherA = oa;
							}
						}
						if (other) {
							++a_v.jams;
							const char* me = actor->GetDisplayFullName();
							const char* them = otherA->GetDisplayFullName();
							const bool  theyWalk = other->phase == Phase::Walking && !other->path.empty();
							// Who has the way, settled once for the two of them and kept (12 s): each deciding afresh, by
							// who was stood or walking that moment, had them both give way, or both go, by turns (Estel and
							// Jerulith: step aside, stand still, go round, let by, back and forth half a minute)
							const auto key = std::minmax(a_v.actor, other->actor);
							auto       wit = g_way.find(key);
							if (wit == g_way.end() || g_chatClock > wit->second.until) {
								const bool mine = !theyWalk || other->yieldFor > 0.0f || other->aside || a_v.actor < other->actor;
								wit = g_way.insert_or_assign(key, WayOf{ mine ? a_v.actor : other->actor, g_chatClock + 12.0f, false }).first;
							}
							bool ourWay = wit->second.who == a_v.actor;
							// (the same one again and again this walk: the way round them isn't one. A Carriage Guard went
							// round a Shadowstar Guard every second for twenty, holding him still each time, neither getting
							// anywhere. The third time: walking, they're let by and we stand; stood, it's no way there, and
							// we go somewhere else for now, round where it was)
							if (a_v.roundBlocker == other->actor) {
								++a_v.roundTries;
							} else {
								a_v.roundBlocker = other->actor;
								a_v.roundTries = 1;
							}
							if (a_v.roundTries >= 3 && ourWay) {
								if (theyWalk && !wit->second.swapped) {
									// (once for the two of them, and kept: the way's theirs now)
									ourWay = false;
									wit->second.who = other->actor;
									wit->second.until = g_chatClock + 12.0f;
									wit->second.swapped = true;
									a_v.roundTries = 0;
									other->yieldFor = 0.0f;
									other->flag.reset();  // (on their way again)
									Log(fmt::format("{}: ran into {} again (3 times): lets them by", me ? me : "?", them ? them : "?"));
								} else if (!theyWalk || wit->second.swapped) {
									const auto& to = a_v.path[a_v.leg];
									const float hl = std::hypot(to.x - pos.x, to.y - pos.y);
									if (a_v.looking) {
										if (a_v.stuckFor != a_v.looking) {
											a_v.stuckAt.clear();
											a_v.stuckWalks = 0;
											a_v.stuckFor = a_v.looking;
										}
										++a_v.stuckWalks;
										a_v.stuckAt.push_back(hl > 1.0f ? sim::Vec2{ pos.x + (to.x - pos.x) / hl * 40.0f, pos.y + (to.y - pos.y) / hl * 40.0f, pos.z } : V2(pos));
										if (a_v.stuckAt.size() > 6) {
											a_v.stuckAt.erase(a_v.stuckAt.begin());
										}
									}
									Log(fmt::format("{}: {} stands in the way ({} times, no way round): somewhere else for now", me ? me : "?", them ? them : "?",
										a_v.roundTries));
									a_v.roundTries = 0;
									a_v.roundBlocker = 0;
									Hold(actor, true);
									a_v.flag.reset();
									a_v.path.clear();
									a_v.still = 0.0f;
									a_v.lastPos = pos;
									if (a_v.after == Phase::Leaving) {
										a_v.phase = Phase::Leaving;
									} else {
										PlanNext(a_v, a_s);
									}
									break;
								}
							}
							// in a tight spot, face to face: the one giving way steps aside, off the other's way, and the
							// other goes on by the way they were going
							if (other->phase == Phase::Walking || other->phase == Phase::Wandering || !ourWay) {
								Visitor& yielder = ourWay ? *other : a_v;
								const Visitor& goer = ourWay ? a_v : *other;
								if (!other->aside && StepAside(yielder, goer)) {
									Visitor& g = ourWay ? a_v : *other;
									g.flag.reset();  // (on their way again, the same way)
									g.yieldFor = 0.0f;
									g.still = 0.0f;
									g.lastPos = (ourWay ? actor : otherA)->GetPosition();
									if (ourWay) {
										a_v.legAge = 0.0f;
									}
									break;
								}
							}
							if (ourWay) {
								if (theyWalk) {
									// (they stand still, where they are, till we're by)
									Hold(otherA, true);
									other->flag.reset();
									other->yieldFor = 2.5f;
									other->still = 0.0f;
								}
								auto p = PathAround(a_v, V2(pos), a_v.path.back());
								a_v.still = 0.0f;
								a_v.lastPos = pos;
								if (p.size() >= 2) {
									a_v.path = std::move(p);
									a_v.leg = 0;
									a_v.flag.reset();
									a_v.legAge = 0.0f;
									Log(fmt::format("{}: ran into {} ({:.0f} off){}: goes round them ({} legs)", me ? me : "?", them ? them : "?", best,
										theyWalk ? ", who stands still for them" : ", stood there", a_v.path.size()));
								} else {
									Hold(actor, true);
									a_v.yieldFor = 1.5f;
									Log(fmt::format("{}: ran into {} ({:.0f} off): no way round them, waits", me ? me : "?", them ? them : "?", best));
								}
							} else {
								Hold(actor, true);
								a_v.flag.reset();
								a_v.yieldFor = 2.5f;
								a_v.still = 0.0f;
								a_v.lastPos = pos;
								Log(fmt::format("{}: ran into {} ({:.0f} off): stands still while they go round", me ? me : "?", them ? them : "?", best));
							}
							break;
						}
					}
					// Stopped against something (a table, a corner, someone standing there): a way round it. What's just ahead
					// of them, toward where they're going, is taken off the map for this one walk, and the way found again
					// from where they stand to where they were going: round the table's end, not through it
					// Stopped a second time on one walk, or stopped close to where they were going: they give up on it (no
					// trying the same way again and again) and carry on from where they are. On their way out they find
					// another way round each time, never the same one (each spot they're stopped at is off the plan)
					// Stopped with someone close ahead (beyond arm's length, so not "ran into" above, but in their way all
					// the same): they wait a moment for them to pass, keeping where they were going. Giving up the stop
					// here had them turn and walk back the way they came, their shelf forgotten
					if (a_v.still > 1.2f && a_v.yieldFor <= 0.0f && !a_v.path.empty() && a_v.jams < 6 && a_v.after != Phase::Leaving) {
						const auto& to = a_v.path[a_v.leg];
						const float tx = to.x - pos.x, ty = to.y - pos.y, tl = std::hypot(tx, ty);
						const char* inWay = nullptr;
						for (const auto& o : g_visitors) {
							auto* oa = &o != &a_v ? ActorOf(o) : nullptr;
							if (!oa || tl < 1.0f) {
								continue;
							}
							const auto  op = oa->GetPosition();
							const float ox = op.x - pos.x, oy = op.y - pos.y, od = std::hypot(ox, oy);
							if (od < 150.0f && std::fabs(op.z - pos.z) < 60.0f && (ox * tx + oy * ty) > 0.3f * od * tl) {
								inWay = oa->GetDisplayFullName();
								break;
							}
						}
						if (inWay) {
							++a_v.jams;
							Hold(actor, true);
							a_v.flag.reset();
							a_v.yieldFor = 1.5f;
							a_v.still = 0.0f;
							a_v.lastPos = pos;
							Log(fmt::format("{}: {} in the way ahead: waits for them to pass", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
								*inWay ? inWay : "someone"));
						}
					}
					bool quit = false;
					const bool leaving = a_v.after == Phase::Leaving;
					if (a_v.still > 1.2f && a_v.yieldFor <= 0.0f && !a_v.path.empty() && !leaving) {
						const auto& end = a_v.path.back();
						quit = a_v.reroutes >= 1 || std::hypot(end.x - pos.x, end.y - pos.y) < 100.0f;
						const auto& to = a_v.path[a_v.leg];
						const float hl = std::hypot(to.x - pos.x, to.y - pos.y);
						if (quit && hl > 1.0f) {
							// what stopped them, nobody standing there: off the floor plan for everyone (unless that shuts
							// anyone in), so nobody's sent into it again
							const sim::Vec2 ahead{ pos.x + (to.x - pos.x) / hl * 48.0f, pos.y + (to.y - pos.y) / hl * 48.0f, pos.z };
							auto closeBy = [&](RE::Actor* a) { return a && a != actor && World::Dist2D(a->GetPosition(), RE::NiPoint3(ahead.x, ahead.y, ahead.z)) < 70.0f; };
							bool someone = closeBy(RE::PlayerCharacter::GetSingleton()) || closeBy(Staff::HandAtCounter(a_s.id));
							for (const auto& o : g_visitors) {
								someone = someone || closeBy(ActorOf(o));
							}
							if (!someone && SolidAhead(actor, ahead)) {
								const sim::WalkGrid before = g_grid;
								if (LearnBlock(a_s, ahead)) {
									if (g_grid.FindPath(V2(pos), V2(EntryPoint(a_s))).size() >= 2) {
										g_learned.push_back(ahead);
										Log(fmt::format("  something in the way at {:.0f},{:.0f}, nobody there: off the floor plan for everyone", ahead.x, ahead.y));
									} else {
										g_grid = before;
									}
								}
							}
							Log(fmt::format("{}: stopped again at {:.0f},{:.0f}: they give up on that stop", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", pos.x, pos.y));
						}
					}
					if (a_v.still > 1.2f && a_v.reroutes < (leaving ? 4 : 1) && !quit && a_v.yieldFor <= 0.0f && !a_v.path.empty()) {
						const auto& to = a_v.path[a_v.leg];
						float       hx = to.x - pos.x, hy = to.y - pos.y;
						const float hl = std::sqrt(hx * hx + hy * hy);
						if (hl > 1.0f) {
							hx /= hl, hy /= hl;
							const sim::Vec2 here = V2(pos), dest = a_v.path.back();
							const sim::Vec2 ahead{ pos.x + hx * 48.0f, pos.y + hy * 48.0f, here.z };
							// Nobody standing there: something is, that the floor plan missed. Off it for everyone (they
							// all go round it from now on, not into it one after another); someone there: round them,
							// this once
							bool someone = false;
							auto closeBy = [&](RE::Actor* a) { return a && a != actor && World::Dist2D(a->GetPosition(), RE::NiPoint3(ahead.x, ahead.y, ahead.z)) < 70.0f; };
							for (const auto& o : g_visitors) {
								someone = someone || closeBy(ActorOf(o));
							}
							someone = someone || closeBy(RE::PlayerCharacter::GetSingleton()) || closeBy(Staff::HandAtCounter(a_s.id));
							std::vector<sim::Vec2> np;
							if (!someone && SolidAhead(actor, ahead)) {
								const sim::WalkGrid before = g_grid;
								if (LearnBlock(a_s, ahead)) {
									np = g_grid.FindPath(here, dest);
								}
								if (np.size() >= 2) {
									g_learned.push_back(ahead);
									Log(fmt::format("  something in the way at {:.0f},{:.0f}, nobody there: off the floor plan for everyone", ahead.x, ahead.y));
								} else {
									g_grid = before;  // (that would shut them in: as it was)
								}
							}
							if (np.size() < 2) {
								sim::WalkGrid round = g_grid;
								round.BlockAround(ahead, 1);
								np = round.FindPath(here, dest);
							}
							if (np.size() >= 2) {
								++a_v.reroutes;
								a_v.path = std::move(np);
								a_v.leg = 0;
								a_v.still = 0.0f;
								a_v.slides = 0;
								a_v.retries = 0;
								a_v.legAge = 0.0f;
								a_v.lastPos = pos;
								Log(fmt::format("{}: stopped at {:.0f},{:.0f} on the way: a way round ({} legs)",
									actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", pos.x, pos.y, a_v.path.size()));
								if (!WalkTo(a_v, a_v.path[a_v.leg])) {
									a_v.flag.reset();
								}
								break;
							}
						}
					}
					// Walked into something (a table's edge, a corner the game's own walking cut): a side step along it, to the
					// open side that's nearer where they're going, then on. Left or right of the way they face, straight
					// across and a little on, a short step and a longer one; on free floor, and nothing between
					if (a_v.still > 1.2f && a_v.slides < 1 && !quit && a_v.yieldFor <= 0.0f) {
						const auto& to = a_v.path[a_v.leg];
						float       hx = to.x - pos.x, hy = to.y - pos.y;
						const float hl = std::sqrt(hx * hx + hy * hy);
						if (hl > 1.0f) {
							hx /= hl, hy /= hl;
							const sim::Vec2 here = V2(pos);
							sim::Vec2       best{};
							float           bestD = 1e9f;
							for (const float side : { 1.0f, -1.0f }) {
								for (const float d : { 45.0f, 75.0f }) {
									for (const float on : { 0.4f, 0.0f }) {
										const float     sx = -hy * side + hx * on, sy = hx * side + hy * on;
										const sim::Vec2 want{ pos.x + sx * d, pos.y + sy * d, here.z };
										bool            ok = false;
										const auto      nf = g_grid.NearestFree(want, ok, 1);
										if (!ok || std::hypot(nf.x - want.x, nf.y - want.y) > 20.0f || !g_grid.LineFree(here, nf)) {
											continue;
										}
										const float dd = std::hypot(to.x - nf.x, to.y - nf.y);
										if (dd < bestD) {
											bestD = dd;
											best = nf;
										}
									}
								}
							}
							if (bestD < 1e8f) {
								++a_v.slides;
								a_v.still = 0.0f;
								a_v.lastPos = pos;
								a_v.path.insert(a_v.path.begin() + static_cast<std::ptrdiff_t>(a_v.leg), best);
								a_v.legAge = 0.0f;
								Log(fmt::format("{}: walked into something at {:.0f},{:.0f}: a step along it, to {:.0f},{:.0f}",
									actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", pos.x, pos.y, best.x, best.y));
								Log("  " + InTheWay(actor, RE::NiPoint3(to.x, to.y, to.z)));
								if (!WalkTo(a_v, best)) {
									a_v.flag.reset();
								}
								break;
							}
						}
					}
					// couldn't get there, or stuck: asked again; still stuck, they give up on that stop and carry on from where
					// they are (never moved there: no teleporting)
					// (out by the game's own way, and the game can't: our floor plan's way, leg by leg)
					if (st == 2 && leaving && a_v.path.size() == 2 && a_v.leg == 1 && a_v.reroutes == 0) {
						auto p = PathAround(a_v, V2(pos), a_v.path.back());
						if (p.size() > 2) {
							++a_v.reroutes;
							a_v.path = std::move(p);
							a_v.leg = 0;
							a_v.flag.reset();
							a_v.legAge = 0.0f;
							a_v.still = 0.0f;
							Log(fmt::format("{}: the game couldn't walk them straight out: our floor plan's way ({} legs)",
								actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", a_v.path.size() - 1));
							break;
						}
					}
					if (st == 2 && !a_v.toldStuck) {
						a_v.toldStuck = true;
						// (somewhere the game itself can't walk anyone, under a stair, say: off our grid from now on. Not if
						// that's by the door or shuts anything off: the door's own spot had been taken off, twice, by
						// someone the game was slow to walk there in a crowd)
						LearnBlock(a_s, a_v.path[a_v.leg]);
						Log(fmt::format("{}: the game couldn't walk them to {:.0f},{:.0f}", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?",
							a_v.path[a_v.leg].x, a_v.path[a_v.leg].y));
					}
					if (quit || a_v.still > 8.0f || (st == 2 && a_v.legAge > 2.0f)) {
						// (on their way out, in your sight: they keep trying, never vanishing in front of you)
						Log(fmt::format("{}: stuck at {:.0f},{:.0f},{:.0f} ({:.0f} above the ground floor) on the way to {:.0f},{:.0f},{:.0f} (leg {} of {}{})",
							actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", pos.x, pos.y, pos.z, pos.z - g_floorZ,
							a_v.path[a_v.leg].x, a_v.path[a_v.leg].y, a_v.path[a_v.leg].z, a_v.leg + 1, a_v.path.size(),
							a_v.looking && a_v.stuckFor == a_v.looking ? fmt::format("; {} walk(s) there stuck before", a_v.stuckWalks) : std::string()));
						Log(fmt::format("  standing on {}; going to {}", NavAt(pos),
							NavAt(RE::NiPoint3(a_v.path[a_v.leg].x, a_v.path[a_v.leg].y, a_v.path[a_v.leg].z))));
						Log("  " + InTheWay(actor, RE::NiPoint3(a_v.path[a_v.leg].x, a_v.path[a_v.leg].y, a_v.path[a_v.leg].z)));
						if (leaving && World::Dist2D(pos, EntryPoint(a_s)) < 260.0f) {
							Log(fmt::format("{}: stuck by the door on the way out: out they go", actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
							a_v.flag.reset();
							a_v.path.clear();
							a_v.phase = Phase::Leaving;
							break;
						}
						if (!quit && leaving && World::InView(pos)) {
							a_v.still = 0.0f;
							a_v.legAge = 0.0f;
							WalkTo(a_v, a_v.path[a_v.leg]);  // try again
							break;
						}
						Log(fmt::format("{}: stuck on the way: they carry on from where they are",
							actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?"));
						// the third time on the same spot (or sunk into the floor): their body's caught there, whatever way
						// they're sent. Freed: a step onto open floor beside it, stood on the floor
						if (a_v.pinned > 0 && std::hypot(pos.x - a_v.pinnedAt.x, pos.y - a_v.pinnedAt.y) < 25.0f) {
							++a_v.pinned;
						} else {
							a_v.pinned = 1;
							a_v.pinnedAt = V2(pos);
						}
						const bool sunk = a_v.interior && pos.z < g_floorZ - 4.0f && pos.z > g_floorZ - 60.0f;
						if (a_v.interior && (a_v.pinned >= 3 || (sunk && a_v.pinned >= 2))) {
							sim::Vec2 free{};
							bool      found = false;
							for (int ring = 1; ring <= 3 && !found; ++ring) {
								for (int k = 0; k < 8 && !found; ++k) {
									const float     ang = k * 0.7853982f;
									const sim::Vec2 at{ pos.x + std::cos(ang) * 40.0f * ring, pos.y + std::sin(ang) * 40.0f * ring, pos.z };
									bool            ok = false;
									const sim::Vec2 nf = g_grid.NearestFree(at, ok, 2);
									if (ok && std::hypot(nf.x - pos.x, nf.y - pos.y) >= 30.0f) {
										free = nf;
										found = true;
									}
								}
							}
							if (found) {
								const float z = (std::max)(pos.z, g_floorZ) + 6.0f;
								Log(fmt::format("{}: caught on the one spot {} times ({:.0f},{:.0f}, {:.0f} into the floor): a step free, to {:.0f},{:.0f}",
									actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", a_v.pinned, pos.x, pos.y, (std::max)(0.0f, g_floorZ - pos.z), free.x, free.y));
								actor->SetPosition(RE::NiPoint3(free.x, free.y, z), true);
								a_v.pinned = 0;
								a_v.stuckAt.clear();
								a_v.lastPos = RE::NiPoint3(free.x, free.y, z);
							}
						}
						// (stuck up off the ground floor, on a stair's treads: off the grid from now on, so nobody's sent that way
						// again. Not on the ground floor itself: someone in the way there would have closed a gap for good)
						if (pos.z - g_floorZ > 20.0f) {
							g_grid.BlockAround(V2(pos), 1);
						}
						// where it was, for their next way there to go round (theirs only: nothing in the way that anyone
						// else need keep off)
						if (a_v.looking) {
							const auto& to = a_v.path[a_v.leg];
							const float hl = std::hypot(to.x - pos.x, to.y - pos.y);
							const sim::Vec2 at = hl > 1.0f ? sim::Vec2{ pos.x + (to.x - pos.x) / hl * 40.0f, pos.y + (to.y - pos.y) / hl * 40.0f, pos.z } : V2(pos);
							if (a_v.stuckFor != a_v.looking) {
								a_v.stuckAt.clear();
								a_v.stuckWalks = 0;
								a_v.stuckFor = a_v.looking;
							}
							++a_v.stuckWalks;
							a_v.stuckAt.push_back(at);
							if (a_v.stuckAt.size() > 6) {
								a_v.stuckAt.erase(a_v.stuckAt.begin());
							}
						}
						a_v.retries = 0;
						a_v.still = 0.0f;
						a_v.flag.reset();
						a_v.path.clear();
						Hold(actor, true);
						if (a_v.after == Phase::Leaving) {
							a_v.phase = Phase::Leaving;  // (on their way out: gone, as they'd have been at the door)
						} else if (a_v.after == Phase::Taking) {
							// what they chose is out of reach: only what they stand right beside (the rest left on the shelf)
							a_v.picks.erase(std::remove_if(a_v.picks.begin(), a_v.picks.end(), [&](const Visitor::Pick& p) { return !Beside(actor, p.stack); }),
								a_v.picks.end());
							TakePicks(a_v, a_s);
							PlanNext(a_v, a_s);
						} else if (a_v.after == Phase::Browsing) {
							// Their shelf, another way there (round where they stuck: stuckAt), up to 3 walks; then the next
							// one. Never a look from where they stuck: they stood metres short of the shelf, looking at it
							if (a_v.looking && a_v.stuckWalks < 3 && a_v.planAt > 0 && a_v.planAt <= a_v.plan.size() &&
								a_v.plan[a_v.planAt - 1] == a_v.looking) {
								--a_v.planAt;
							}
							a_v.looking = 0;
							PlanNext(a_v, a_s);
						} else if (a_v.after == Phase::Seated) {
							a_v.phase = Phase::Seated;  // (the sit package takes them the rest of the way, to the seat itself)
						} else {
							PlanNext(a_v, a_s);
						}
					}
					break;
				}
			case Phase::Browsing:
				// (been to it: never again this visit. Counted once they're at it, not when they set out: turned back
				// from the door, they go on to the one they were making for)
				if (a_v.looking && std::find(a_v.visited.begin(), a_v.visited.end(), a_v.looking) == a_v.visited.end()) {
					a_v.visited.push_back(a_v.looking);
				}
				if (a_v.browseFor <= 0.0f) {
					// how long at this one: half again either way of the setting (rolled once; rolled each frame it was
					// always about the shortest)
					a_v.browseFor = Config::Get().browseSeconds * std::uniform_real_distribution<float>(0.6f, 1.6f)(g_rng);
					if (!ChatLine(actor, EspIds::ChatPool::Browse, 0.15f, &a_v)) {  // ("Hmm. What's this?")
						ChatLine(actor, EspIds::ChatPool::Hum, 0.45f, &a_v);  // (a hum over what's there, now and then)
					}
					a_v.examine = g_rng() % 3 == 0;
					if (a_v.examine) {
						actor->NotifyAnimationGraph("IdleExamine");  // (a closer look)
					}
				}
				a_v.timer += a_dt;
				if (a_v.timer >= a_v.browseFor) {
					a_v.browseFor = 0.0f;
					if (a_v.examine) {
						// (the closer look ended: it holds till stopped, and they stood staring at the shelf on and on,
						// the walk to the next one asked for and not taken)
						actor->NotifyAnimationGraph("IdleStop");
						a_v.examine = false;
					}
					Browse(a_v, a_s);
					if (a_v.picks.empty()) {
						ChatLine(actor, EspIds::ChatPool::NothingHere, 0.2f, &a_v);  // ("Hmm. Nothing here after all.")
					}
					if (!a_v.picks.empty() && GoToPick(a_v, a_s)) {
						break;  // (over beside it first)
					}
					// no way over to it: only what they stand right beside (never through a wall, nor off another floor)
					a_v.picks.erase(std::remove_if(a_v.picks.begin(), a_v.picks.end(), [&](const Visitor::Pick& p) { return !Beside(actor, p.stack); }),
						a_v.picks.end());
					TakePicks(a_v, a_s);
					if (a_v.planAt < a_v.plan.size() && g_rng() % 3 == 0) {
						// now and then a few seconds' looking round before the next shelf: a step or two about
						a_v.wander = std::uniform_real_distribution<float>(2.0f, 5.0f)(g_rng);
						a_v.phase = Phase::Wandering;
						a_v.path.clear();
						a_v.timer = 0.0f;
						break;
					}
					PlanNext(a_v, a_s);
				}
				break;
			case Phase::Taking:
				if (a_v.timer == 0.0f) {
					// reaching for it: the game's own pick-up (low for a thing below their waist)
					a_v.tookIt = false;
					auto*       thing = World::ByID(a_v.looking);
					const float dz = thing ? thing->GetPosition().z - pos.z : 80.0f;
					actor->NotifyAnimationGraph(dz < 55.0f ? "IdleActivatePickUpLow" : "IdleActivatePickUp");
				}
				a_v.timer += a_dt;
				if (!a_v.tookIt && a_v.timer >= 1.2f) {
					a_v.tookIt = true;
					if (const auto before = a_v.picks.size(); before) {
						std::erase_if(a_v.picks, [&](const Visitor::Pick& p) { return !Beside(actor, p.stack); });
						if (a_v.picks.size() < before) {
							Log(fmt::format("  {}: not right beside {} of what they chose: left on the shelf",
								actor->GetDisplayFullName() ? actor->GetDisplayFullName() : "?", before - a_v.picks.size()));
						}
					}
					TakePicks(a_v, a_s);
					// now and then, a look at what they took (turning it over in their hands), a hum over it
					a_v.examine = g_rng() % 2 == 0;
					if (a_v.examine) {
						actor->NotifyAnimationGraph("IdleExamine");
						ChatLine(actor, EspIds::ChatPool::Hum, 0.6f, &a_v);
					}
				}
				if (a_v.tookIt && a_v.timer >= (a_v.examine ? 4.0f : 1.4f)) {
					if (a_v.examine) {
						actor->NotifyAnimationGraph("IdleStop");
					}
					PlanNext(a_v, a_s);
				}
				break;
			case Phase::Paying:
				// no hand: you serve them (talk to them across the counter). Waited on too long, they leave the money on
				// the counter and go, put out; you gone from the shop (or the setting off), they pay as they go, as ever
				if (!a_v.owed.empty() && !a_v.servedByYou && !HandIn(a_s)) {
					if (YouServe(a_s)) {
						if (!a_v.forYou) {
							a_v.forYou = true;
							a_v.waitPay = 0.0f;
							const char* nm = actor->GetDisplayFullName();
							World::Notify(Lang::F("{who} is waiting at the counter", fmt::arg("who", nm && *nm ? nm : Lang::T("Someone"))));
						}
						a_v.waitPay += a_dt;
						// (no "Hmm?" at the counter: the notice says they're waiting)
						if (auto* player = RE::PlayerCharacter::GetSingleton(); player && World::Dist2D(actor->GetPosition(), player->GetPosition()) < 600.0f) {
							actor->SetHeading(World::Yaw(actor->GetPosition(), player->GetPosition()));  // (looking to you)
						}
						if (a_v.waitPay < Config::Get().servePatience) {
							a_v.timer = 0.0f;
							break;
						}
						const char* nm = actor->GetDisplayFullName();
						World::Notify(Lang::F("{who} left the money on the counter: tired of waiting", fmt::arg("who", nm && *nm ? nm : Lang::T("Someone"))));
						a_s.state.reputation = sim::ClampRep(a_s.state.reputation - 0.5f);
					}
					PayUp(a_v, a_s);
					a_v.planAt = a_v.plan.size();
					a_v.paid = true;
					g_paidAt[a_v.shop] = g_chatClock;  // (the next one up in a couple of seconds: this one out of the way first)
					a_v.after = Phase::Leaving;
					PlanNext(a_v, a_s);
					break;
				}
				// things to pay for: the hand behind the counter first. Called back if they're about the shop; kept waiting
				// long (sat down, stuck, the long way round), the hand's put there. Nobody pays to an empty counter
				if ((!a_v.owed.empty() || a_v.toOrder) && !a_v.servedByYou && !Staff::AtCounter(a_s.id)) {
					a_v.waitPay += a_dt;
					Staff::ToCounter(a_s.id, a_v.waitPay > 12.0f);
					a_v.timer = 0.0f;
					break;
				}
				if (a_v.timer == 0.0f && (!a_v.owed.empty() || a_v.toOrder) && !a_v.servedByYou) {
					// the hand turns to them across the counter, and greets them ("What can I do for you?")
					// (once a customer: a wait for her put the sale back to its start, and she'd greeted them again and again)
					// Now and then only: the game's hellos are mostly "Hmm?" and "What?" (she's no merchant of its own to
					// say "What can I do for you?"), and said to every customer one after another it was all she said.
					// One in three, and not within 40 s of her last
					// Better: what's for sale here, in her voice ("The finest weapons and armor."; "Drink for the thirsty, food
					// for the hungry."), every other customer or so, and not within 12 s of her last word. Or, now and
					// then, the customer first: "How much?"
					static float s_handHello = -100.0f;
					if (auto* hand = Staff::Serve(a_s.id, ActorOf(a_v)); hand && Config::Get().customerChatter && !a_v.servedHello) {
						a_v.servedHello = true;
						if (g_chatClock - g_handSaid > 12.0f && ChatLine(hand, ServePool(a_s.kind), 0.55f, nullptr, true)) {
							g_handSaid = g_chatClock;
						} else if (!ChatLine(actor, EspIds::ChatPool::AskPrice, 0.3f, &a_v, true) && g_chatClock - s_handHello > 40.0f &&
								   std::uniform_real_distribution<float>(0.0f, 1.0f)(g_rng) < 0.34f) {
							s_handHello = g_chatClock;
							ChatLine(hand, EspIds::ChatPool::HandHello, 1.0f, nullptr, true);  // ("What can I do for you?", in her voice)
						}
					}
				}
				// the sale, seen: they hand over their coin (a purse's clink), she hands over the goods
				if (!a_v.owed.empty() && (a_v.servedByYou || Staff::HandAtCounter(a_s.id))) {
					const float t0 = a_v.timer, t1 = a_v.timer + a_dt;
					if (t0 < 0.8f && t1 >= 0.8f) {
						actor->NotifyAnimationGraph("IdleGive");
						World::SoundAt(0x000899AE, actor);  // Skyrim.esm: ITMCoinPouchDown
					}
					if (t0 < 2.2f && t1 >= 2.2f && !a_v.servedByYou) {
						Staff::HandOver(a_s.id);
					}
					if (t0 < 2.7f && t1 >= 2.7f) {
						ChatLine(actor, EspIds::ChatPool::Thanks, 0.3f, &a_v);  // ("Thank you.", the goods in hand)
					}
				}
				a_v.timer += a_dt;
				if (a_v.timer >= (a_v.owed.empty() && !a_v.toOrder ? 2.5f : 4.0f)) {
					if (!a_v.owed.empty() || a_v.toOrder) {
						Staff::DoneServing(a_s.id);
					}
					if (!a_v.owed.empty() && !ChatLine(actor, EspIds::ChatPool::AgreePrice, 0.2f, &a_v, true)) {
						ChatLine(actor, EspIds::ChatPool::Goodbye, 0.75f, &a_v, true);  // (paid: "Safe travels.", "Farewell."; or "For that price? Sure.")
					}
					if (a_v.servedByYou) {
						ServedByYou(a_v, a_s);
					}
					PayUp(a_v, a_s);  // (to the hand, or you, at the counter)
					if (a_v.toOrder) {
						a_v.toOrder = false;
						PlaceOrder(a_v, a_s);  // (asked of the hand, across the counter)
					}
					a_v.planAt = a_v.plan.size();
					a_v.paid = true;
					g_paidAt[a_v.shop] = g_chatClock;  // (the next one up in a couple of seconds: this one out of the way first)
					a_v.after = Phase::Leaving;
					PlanNext(a_v, a_s);
				}
				break;
			case Phase::Seated:
				{
					// Sat at a table in the tavern: the sit package (Hearthshop's own) seats them in their linked ref, the
					// chair or bench; sat, a mouthful (the chair's eating idle, then its drinking one, food and drink both),
					// a while, and up again and on their way. Not sat in 20 s (taken, no way in): up, and off
					auto*      seat = World::ByID(a_v.seat);
					static auto* s_sit = EspIds::kCustomerSitPackage ? RE::TESForm::LookupByID<RE::TESPackage>(World::Ours(EspIds::kCustomerSitPackage)) : nullptr;
					const bool sitting = actor->AsActorState()->GetSitSleepState() == RE::SIT_SLEEP_STATE::kIsSitting;
					const char* nm = actor->GetDisplayFullName();
					auto done = [&](const char* a_why) {
						Unseat(a_v, actor);
						if (a_v.idleSit) {
							// (sat passing the time: up now to ask for what they'll have, and back to a table with it after)
							a_v.idleSit = false;
							a_v.lingerFor = 0.0f;
							a_v.seatWait = -1.0f;
						} else {
							a_v.ate = true;
						}
						a_v.seat = 0;
						a_v.standing = -1.0f;
						Log(fmt::format("{}: {}", nm ? nm : "?", a_why));
						// (a moment, then on: what's next planned. Left at none, they'd stood there for good)
						a_v.phase = Phase::Wandering;
						a_v.wander = 1.0f;
						a_v.path.clear();
					};
					if (a_v.standing >= 0.0f) {
						// (getting up: given a few seconds, then out of it at once)
						if ((a_v.standing += a_dt) > 4.0f && sitting) {
							actor->StopInteractingQuick(true);
						}
						if (!sitting || a_v.standing > 4.5f) {
							done(a_v.idleSit ? "up from the table, to ask at the counter" : "up from the table, on their way");
						}
						break;
					}
					if (!seat || !s_sit) {
						done(!s_sit ? "no sit package in Hearthshop.esp: on their way" : "their seat's gone: on their way");
						break;
					}
					if (actor->extraList.GetLinkedRef(nullptr) != seat) {
						actor->extraList.SetLinkedRef(seat, nullptr);
					}
					// (put on them, and left: no re-evaluating after. The game's evaluation takes them back to their own
					// packages, and threw the sit package straight off again: never once on them, nobody ever sat)
					if (auto* proc = actor->GetActorRuntimeData().currentProcess; proc && proc->currentPackage.package != s_sit) {
						actor->PutCreatedPackage(s_sit, true, false, true);
					}
					a_v.seatedFor += a_dt;
					if (!sitting) {
						// (for the log, every 2 s: how far from the seat, what they're about)
						if (static_cast<int>(a_v.seatedFor / 2.0f) != static_cast<int>((a_v.seatedFor - a_dt) / 2.0f)) {
							auto*       proc = actor->GetActorRuntimeData().currentProcess;
							auto*       pk = proc ? proc->currentPackage.package : nullptr;
							const auto  sp = seat->GetPosition(), ap = actor->GetPosition();
							Log(fmt::format("{}: making for their seat {:08X} ({:.0f}s): {:.0f} off it at {:.0f},{:.0f},{:.0f}; package {:08X}{}; sit state {}; linked to {:08X}{}",
								nm ? nm : "?", a_v.seat, a_v.seatedFor, World::Dist2D(ap, sp), ap.x, ap.y, ap.z, pk ? pk->GetFormID() : 0,
								pk == s_sit ? " (ours, to sit)" : " (not ours)", static_cast<int>(actor->AsActorState()->GetSitSleepState()),
								actor->extraList.GetLinkedRef(nullptr) ? actor->extraList.GetLinkedRef(nullptr)->GetFormID() : 0,
								actor->IsAIEnabled() ? "" : ", AI off"));
						}
						// Near it a few seconds and not sat: the seat used, as the game uses furniture for anyone (activated by
						// them: they walk round to its way in and sit). The sit package alone had left them stood by it
						if (a_v.seatedFor > 4.0f && !a_v.seatNudged && World::Dist2D(actor->GetPosition(), seat->GetPosition()) < 250.0f) {
							a_v.seatNudged = true;
							seat->ActivateRef(actor, 0, nullptr, 1, false);
							Log(fmt::format("{}: not sat in 4 s, by it: the seat {:08X} used by them (as the game does)", nm ? nm : "?", a_v.seat));
						}
						if (a_v.seatedFor > 20.0f) {
							done("couldn't sit (in 20 s): on their way");
						}
						break;
					}
					if (a_v.sat == 0.0f) {
						Log(fmt::format("{}: sat down in {:08X} ({:.0f} s after making for it)", nm ? nm : "?", a_v.seat, a_v.seatedFor));
					}
					a_v.sat += a_dt;
					// (a moment to settle, then eating; food and drink both, the drink in the second half)
					const bool drinkNow = a_v.food == 0 || (a_v.drinks > 0 && a_v.sat > a_v.sitFor * 0.5f);
					// (sat with their drink a while: now and then, a word over it. "Another round, on me!")
					if (!a_v.toasted && !a_v.idleSit && a_v.sat > 6.0f) {
						a_v.toasted = true;
						ChatLine(actor, EspIds::ChatPool::Patron, 0.3f, &a_v);
					}
					if (a_v.idleSit) {
						// (nothing to eat or drink yet: sat, a while, then up to ask at the counter)
					} else if (a_v.sat > 2.0f && a_v.sat < a_v.sitFor - 3.0f) {
						const int want = drinkNow ? 2 : 1;
						if (a_v.mouthful != want) {
							if (a_v.mouthful) {
								actor->NotifyAnimationGraph("IdleStop");
							}
							// (the game's own idles, sat: its tankard or bread in hand by the animation's own; else the bare event)
							static auto* s_eat = RE::TESForm::LookupByID<RE::TESIdleForm>(0x00065D06);    // Skyrim.esm: ChairEatingStart
							static auto* s_drink = RE::TESForm::LookupByID<RE::TESIdleForm>(0x00065D07);  // Skyrim.esm: ChairDrinkingStart
							auto*        idle = drinkNow ? s_drink : s_eat;
							auto*        proc = actor->GetActorRuntimeData().currentProcess;
							if (!idle || !proc || !proc->PlayIdle(actor, idle, nullptr)) {
								actor->NotifyAnimationGraph(drinkNow ? "ChairDrinkingStart" : "ChairEatingStart");
							}
							a_v.mouthful = want;
							Log(fmt::format("{}: sat at the table: {}", nm ? nm : "?", drinkNow ? "drinking" : "eating"));
						}
					} else if (a_v.sat >= a_v.sitFor - 3.0f && a_v.mouthful) {
						actor->NotifyAnimationGraph("IdleStop");
						a_v.mouthful = 0;
					}
					if (a_v.sat >= a_v.sitFor) {
						Unseat(a_v, actor);
						a_v.standing = 0.0f;
					}
				}
				break;
			case Phase::Leaving:
				if (a_v.seat) {
					Unseat(a_v, actor);  // (sat, and sent out: closing time)
					a_v.seat = 0;
				}
				if (a_v.interior && !a_v.toDoor) {
					// Out through the door: up to it first, the last steps (from where the way out ended, or where they
					// stuck on it), and it opens as they come up. (Gone where the way out ended, a way off it, and the
					// door opened after: they'd vanished into thin air)
					a_v.toDoor = true;
					auto* door = ExitDoor(a_s);
					if (door && actor) {
						const auto  dp = door->GetPosition(), ap = actor->GetPosition();
						const float d = World::Dist2D(ap, dp);
						if (d > 80.0f && d < 700.0f) {
							const float k = 40.0f / d;
							a_v.path = { sim::Vec2{ dp.x + (ap.x - dp.x) * k, dp.y + (ap.y - dp.y) * k, ap.z } };
							NewWalk(a_v);
							a_v.looking = 0;
							a_v.phase = Phase::Walking;
							a_v.after = Phase::Leaving;
							break;
						}
					}
				}
				if (a_v.interior) {
					if (auto* door = ExitDoor(a_s)) {
						if (!a_v.doorOpened) {
							RE::BGSOpenCloseForm::SetOpenState(door, true, false);
						}
						const RE::FormID did = door->GetFormID();
						const int        ms = a_v.doorOpened ? 1500 : 2500;  // (opened as they came up: shut soon after they're through)
						std::thread([did, ms]() {
							std::this_thread::sleep_for(std::chrono::milliseconds(ms));
							SKSE::GetTaskInterface()->AddTask([did]() {
								if (auto* d = World::ByID(did)) {
									RE::BGSOpenCloseForm::SetOpenState(d, false, false);
								}
							});
						}).detach();
					}
				}
				PayUp(a_v, a_s);  // (never got to the counter: paid all the same)
				if (a_v.bought == 0) {
					ChatLine(ActorOf(a_v), EspIds::ChatPool::Goodbye, 0.5f, &a_v);  // (nothing for them today: a word on the way out)
				}
				a_done = true;
				break;
			}
		}
	}

	bool BusyWithQuest(RE::Actor* a_actor) { return a_actor && OnQuest(a_actor); }

	namespace
	{
		// a customer at the counter with things to pay for, whom you could serve now (not the hand already at it)
		Visitor* ToServe(const RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return nullptr;
			}
			for (auto& v : g_visitors) {
				if (v.actor != a_ref->GetFormID() || v.phase != Phase::Paying || v.owed.empty() || v.servedByYou) {
					continue;
				}
				auto* s = Shops::ById(v.shop);
				if (!s || !s->serveYourself || Shops::Current() != s || (HandIn(*s) && v.timer > 0.0f)) {
					return nullptr;
				}
				return &v;
			}
			return nullptr;
		}
	}

	bool Serve(RE::TESObjectREFR* a_ref)
	{
		auto* v = ToServe(a_ref);
		if (!v) {
			return false;
		}
		// the sooner, the more they leave over (waiting on you; with a hand about, as she'd have been)
		const float w = v->forYou ? v->waitPay : 0.0f;
		v->tipShare = w < 10.0f ? 0.15f : w < 25.0f ? 0.08f : 0.03f;
		v->servedByYou = true;
		v->timer = 0.0f;
		if (auto* actor = ActorOf(*v); actor) {
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				actor->SetHeading(World::Yaw(actor->GetPosition(), player->GetPosition()));
			}
		}
		Log(fmt::format("  served by you at the counter (waited {:.0f}s)", w));
		return true;
	}

	namespace
	{
		// a person's activation (TESNPC's, as the game's player activates anyone): a customer to serve, served, and
		// no talk; anyone else as ever
		struct NpcActivate
		{
			static bool thunk(RE::TESNPC* a_this, RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_by, std::uint8_t a_arg3, RE::TESBoundObject* a_obj, std::int32_t a_count)
			{
				if (a_by && a_by->IsPlayerRef() && Serve(a_target)) {
					return true;
				}
				if (a_by && a_by->IsPlayerRef() && Workshop::IsMannequin(a_target)) {
					Workshop::Dress(a_target);  // (a mannequin: its inventory, to dress it; it has nothing to say)
					return true;
				}
				return func(a_this, a_target, a_by, a_arg3, a_obj, a_count);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		// its prompt: "Serve" and who, what and how much, in place of "Talk"
		struct NpcActivateText
		{
			static bool thunk(RE::TESNPC* a_this, RE::TESObjectREFR* a_by, RE::BSString& a_dst)
			{
				const bool r = func(a_this, a_by, a_dst);
				auto*      ch = RE::CrosshairPickData::GetSingleton();
				RE::NiPointer<RE::TESObjectREFR> target = ch ? ch->GetActiveTarget().get() : RE::NiPointer<RE::TESObjectREFR>();
				if (std::string t; target && target->GetBaseObject() == a_this && ServeText(target.get(), t)) {
					a_dst = t.c_str();
					return true;
				}
				if (target && Workshop::IsMannequin(target.get())) {
					const char* nm = target->GetDisplayFullName();
					a_dst = (std::string(Lang::T("Dress")) + "\n" + (nm && *nm ? nm : Lang::T("Mannequin"))).c_str();
					return true;
				}
				return r;
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void InstallServeHooks()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_TESNPC[0] };
		NpcActivate::func = vtbl.write_vfunc(0x37, NpcActivate::thunk);
		NpcActivateText::func = vtbl.write_vfunc(0x4C, NpcActivateText::thunk);
		spdlog::info("Serving at the counter: the talk prompt hooked");
	}

	bool ServeText(const RE::TESObjectREFR* a_ref, std::string& a_text)
	{
		const auto* v = ToServe(a_ref);
		if (!v) {
			return false;
		}
		int gold = 0, things = 0;
		for (const auto& o : v->owed) {
			gold += o.gold;
			things += o.count;
		}
		auto*       actor = ActorOf(*v);
		const char* nm = actor ? actor->GetDisplayFullName() : "";
		a_text = std::string(Lang::T("Serve")) + "\n" + Lang::F("{who} ({count} for {gold} gold)", fmt::arg("who", nm ? nm : ""), fmt::arg("count", things), fmt::arg("gold", gold));
		return true;
	}

	void HoldStill(RE::Actor* a_a)
	{
		static auto* s_nothing = RE::TESForm::LookupByID<RE::TESPackage>(0x000654E2);  // Skyrim.esm: DoNothing
		auto*        proc = a_a ? a_a->GetActorRuntimeData().currentProcess : nullptr;
		if (!s_nothing || !proc || proc->currentPackage.package == s_nothing) {
			return;
		}
		a_a->PutCreatedPackage(s_nothing, true, false, true);
	}

	bool IsCustomer(const RE::Actor* a_actor)
	{
		if (!a_actor) {
			return false;
		}
		const auto id = a_actor->GetFormID();
		return std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& v) { return v.actor == id; });
	}

	int  InShop() { return static_cast<int>(g_visitors.size()); }
	bool ComingToCounter(int a_shopId)
	{
		return std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& v) {
			return v.shop == a_shopId && (v.phase == Phase::Paying || (v.phase == Phase::Walking && v.after == Phase::Paying));
		});
	}

	bool ChatSlot()
	{
		if (!Config::Get().customerChatter || g_chatClock - g_lastChat < 4.0f) {
			return false;
		}
		g_lastChat = g_chatClock;
		return true;
	}

	bool Owing(int a_shopId)
	{
		return std::any_of(g_visitors.begin(), g_visitors.end(), [&](const Visitor& v) { return v.shop == a_shopId && !v.owed.empty(); });
	}
	bool        LayoutBlocked() { return g_blocked; }
	std::string LayoutBlockedWhy() { return g_blockedWhy; }
	const sim::WalkGrid* Grid() { return g_gridShop ? &g_grid : nullptr; }

	bool StageSpot(const Shops::Shop& a_s, RE::NiPoint3& a_at, float& a_yaw)
	{
		if (g_gridShop != a_s.id) {
			return false;
		}
		const auto* f = Shops::Forms(a_s.kind);
		auto*       cell = f ? RE::TESForm::LookupByID<RE::TESObjectCELL>(World::Ours(f->cell)) : nullptr;
		if (!f || !cell) {
			return false;
		}
		RE::NiPoint3 handAt;
		auto*        counter = Staff::PayCounter(a_s.id, handAt);
		auto*        door = ExitDoor(a_s);
		const auto   entry = EntryPoint(a_s);
		const RE::NiPoint3 mid((f->minX + f->maxX) * 0.5f, (f->minY + f->maxY) * 0.5f, g_floorZ);
		auto clearBase = [&](const sim::Vec2& a_p) {
			const RE::NiPoint3 p(a_p.x, a_p.y, a_p.z);
			return std::fabs(a_p.z - g_floorZ) < 40.0f && (!counter || World::Dist2D(counter->GetPosition(), p) > 260.0f) &&
			       (!door || World::Dist2D(door->GetPosition(), p) > 300.0f) && World::Dist2D(entry, p) > 260.0f;
		};
		// Near the fire (on the ground floor), but well off its hearth: never on the stones round it (its footprint, and a
		// good stride more all round). Else the middle of the room
		struct Fire
		{
			sim::Vec2 c;
			float     hx, hy, yaw;
		};
		std::vector<Fire> fires;
		cell->ForEachReference([&](RE::TESObjectREFR* a_ref) {
			Fire fi{};
			if (IsFire(a_ref) && !a_ref->IsDisabled() && std::fabs(a_ref->GetPosition().z - g_floorZ) < 80.0f && Footprint(a_ref, fi.c, fi.hx, fi.hy, fi.yaw)) {
				fires.push_back(fi);
			}
			return RE::BSContainer::ForEachResult::kContinue;
		});
		auto offHearths = [&](const sim::Vec2& a_p) {
			for (const auto& fi : fires) {
				const float dx = a_p.x - fi.c.x, dy = a_p.y - fi.c.y;
				const float c = std::cos(-fi.yaw), s = std::sin(-fi.yaw);
				const float lx = dx * c - dy * s, ly = dx * s + dy * c;
				if (std::fabs(lx) < fi.hx + 130.0f && std::fabs(ly) < fi.hy + 130.0f) {
					return false;
				}
			}
			return true;
		};
		auto clear = [&](const sim::Vec2& a_p) { return clearBase(a_p) && offHearths(a_p); };
		for (const auto& fi : fires) {
			const sim::Vec2 fp = fi.c;
			const float     r = (std::max)(fi.hx, fi.hy);
			for (int i = 0; i < 16; ++i) {
				const float a = 6.2832f * static_cast<float>(i) / 16.0f;
				for (const float d : { r + 160.0f, r + 220.0f, r + 290.0f }) {
					bool       ok = false;
					const auto p = g_grid.NearestFree({ fp.x + std::cos(a) * d, fp.y + std::sin(a) * d, g_floorZ }, ok, 2);
					if (ok && clear(p)) {
						a_at = RE::NiPoint3(p.x, p.y, p.z);
						a_yaw = World::Yaw(a_at, mid);  // (facing into the room)
						return true;
					}
				}
			}
		}
		// (the middle of the room, or round it, off any hearth)
		bool      ok = false;
		sim::Vec2 p{};
		for (int ring = 0; ring < 6 && !ok; ++ring) {
			for (int i = 0; i < (ring ? 12 : 1); ++i) {
				const float a = 6.2832f * static_cast<float>(i) / 12.0f, d = 120.0f * static_cast<float>(ring);
				bool        got = false;
				const auto  q = g_grid.NearestFree({ mid.x + std::cos(a) * d, mid.y + std::sin(a) * d, g_floorZ }, got, 4);
				if (got && offHearths(q)) {
					p = q;
					ok = true;
					break;
				}
			}
		}
		if (!ok) {
			return false;
		}
		a_at = RE::NiPoint3(p.x, p.y, p.z);
		a_yaw = counter ? World::Yaw(a_at, counter->GetPosition()) : 0.0f;
		return true;
	}

	void LayoutChanged()
	{
		g_gridDirty = true;
		g_learned.clear();  // (moved about: what stopped them may be gone)
	}


	namespace
	{
		std::set<RE::FormID> g_lidsUp;  // display cases a customer lifted the lid of (put down again when they're done)

		// A customer lifts a glass display case's lid only to take something out of it: once they've chosen what
		// they're buying from it, as they come up to it and while they pick it up (not while just looking it over),
		// and puts it down once they have it. A case you opened yourself is left as you left it.
		void Lids(bool a_allDown)
		{
			std::set<RE::FormID> want;
			if (!a_allDown) {
				for (const auto& v : g_visitors) {
					const bool taking = v.phase == Phase::Taking || (v.phase == Phase::Walking && v.after == Phase::Taking);
					if (!taking || v.picks.empty()) {
						continue;  // (nothing chosen from it, or already in hand)
					}
					const RE::FormID id = v.picks.front().stack.shelf;
					auto*            c = World::ByID(id);
					auto*            a = ActorOf(v);
					const float      reach = v.phase == Phase::Taking ? 300.0f : 160.0f;  // (walking up: once they're close)
					if (c && a && Display::HasLid(c) && c->Is3DLoaded() && a->GetPosition().GetDistance(c->GetPosition()) < reach) {
						want.insert(id);
					}
				}
			}
			for (const auto id : want) {
				if (auto* c = World::ByID(id); c && !Display::IsLidOpen(c) && !Display::LidShutByYouLately(c) && Display::ToggleLid(c, false)) {
					g_lidsUp.insert(id);
				}
			}
			for (auto it = g_lidsUp.begin(); it != g_lidsUp.end();) {
				if (want.contains(*it)) {
					++it;
					continue;
				}
				if (auto* c = World::ByID(*it); c && Display::IsLidOpen(c) && Display::LidUpForCustomer(c)) {
					Display::ToggleLid(c, false);  // (theirs to put down: one you've opened, or touched since, is left)
				}
				it = g_lidsUp.erase(it);
			}
		}
	}

	void SendAllHome()
	{
		Lids(true);  // (any case a customer had open: closed again)
		LetBackIn();  // (anyone kept outside: back to following whoever they guard)
		for (auto& v : g_visitors) {
			SendHome(v);
		}
		if (!g_visitors.empty()) {
			Log(fmt::format("{} sent home", g_visitors.size()));
		}
		g_visitors.clear();
	}

	std::vector<RE::NiPoint3> GridRoute(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
	{
		std::vector<RE::NiPoint3> out;
		auto*                     shop = Shops::Current();
		if (!shop || g_gridShop != shop->id || g_gridDirty) {
			return out;
		}
		for (const auto& p : g_grid.FindPath(V2(a_from), V2(a_to))) {
			out.emplace_back(p.x, p.y, p.z);
		}
		return out;
	}

	void RecheckLater(RE::FormID a_actor)
	{
		if (a_actor) {
			g_recheck.push_back({ a_actor, 1.5f, 0 });
		}
	}

	void Tick(float a_dt)
	{
		CutOutside(a_dt);
		Perf::Timed t("customers (each frame)");
		RecheckTick(a_dt);  // (before anything else: you may be outside by now)
		auto*      shop = Shops::Current();
		const int  sid = shop ? shop->id : 0;
		if (sid != g_lastShop) {
			SendAllHome();
			g_lastShop = sid;
			g_navCutTries = 0;
			g_navCutRetry = 0.0f;
			g_gridDirty = true;
			g_arrival = 0.0f;
		}
		if (!shop || !EspIds::kGenerated) {
			return;
		}
		if (g_navCutRetry > 0.0f && (g_navCutRetry -= a_dt) <= 0.0f) {
			g_gridDirty = true;  // (the navmesh cut again: the game's own cuts may be gone by now)
		}
		if (!g_navOut.empty() && g_navCutRetry <= 0.0f && !g_gridDirty) {
			// (no more tries, or moved on: what was put out a moment is back regardless)
			for (const auto gid : g_navOut) {
				if (auto* r = World::ByID(gid)) {
					r->Enable(false);
				}
			}
			g_navOut.clear();
		}
		if (g_gridDirty || g_gridShop != sid) {
			BuildGrid(*shop);
		}
		KeepOutWrongSex(*shop, a_dt);
		// who came lately can come again after a game day
		const double now = World::Hours();
		while (!g_recentAt.empty() && now - g_recentAt.front().first > 24.0) {
			g_recent.erase(g_recentAt.front().second);
			g_recentAt.pop_front();
		}
		// arrivals, at the economy's rate for this hour of the day (game time)
		const double dh = g_lastHours > 0.0 ? std::clamp(now - g_lastHours, 0.0, 1.0) : 0.0;
		g_lastHours = now;
		g_sinceArrival += a_dt;
		// why nobody's coming (logged when it changes, for reports)
		{
			static std::string s_why;
			static float       s_whyAge = 1e9f;
			s_whyAge += a_dt;
			if (s_whyAge > 5.0f) {
				s_whyAge = 0.0f;
				std::vector<Shops::Stack> stacks;
				auto                      stock = Shops::Stock(*shop, stacks);
				if (stock.empty() && Shops::ServesFromChest(*shop)) {
					stock = Shops::StorageStock(*shop, stacks);  // (the tavern: asked for at its counter)
				}
				std::string               why;
				if (!shop->state.open) {
					why = "closed (open it in the ledger)";
				} else if (!sim::InHours(shop->kind, World::HourOfDay())) {
					why = fmt::format("outside its hours (it's {:.0f}:00)", World::HourOfDay());
				} else if (stock.empty()) {
					why = shop->goods.empty() ? "nothing for sale (put goods out from the workshop bar's Goods)" :
					                            fmt::format("nothing for sale: the {} good(s) out aren't its trade ({})", shop->goods.size(), sim::TradeName(shop->kind));
				} else {
					why = fmt::format("open: {} thing(s) for sale, about {:.1f} customer(s) an hour", stock.size(),
						(std::max)(sim::ArrivalsPerHour(shop->state, stock, World::HourOfDay()), 3.0f) * Config::Get().arrivalScale);
				}
				if (why != s_why) {
					s_why = why;
					spdlog::info("Customers at {}: {}", shop->name, why);
				}
			}
		}
		if (shop->state.open) {  // (a layout that looks blocked only warns: they look over what they can reach)
			// (the stock's counted every few seconds, not every frame: it reads every shelf's inventory)
			static float s_rateAge = 1e9f;
			static int   s_rateShop = 0;
			static float s_rate = 0.0f;
			s_rateAge += a_dt;
			if (s_rateAge > 3.0f || s_rateShop != sid) {
				std::vector<Shops::Stack> stacks;
				auto                      stock = Shops::Stock(*shop, stacks);
				if (stock.empty() && Shops::ServesFromChest(*shop)) {
					stock = Shops::StorageStock(*shop, stacks);  // (the tavern: asked for at its counter, no shelves)
				}
				s_rate = sim::ArrivalsPerHour(shop->state, stock, World::HourOfDay()) * Config::Get().arrivalScale;
				if (s_rate > 0.0f && !stock.empty()) {
					s_rate = (std::max)(s_rate, 3.0f * Config::Get().arrivalScale);  // one thing out is enough: someone stops by
				}
				s_rateAge = 0.0f;
				s_rateShop = sid;
			}
			const float rate = s_rate;
			g_arrival += rate * static_cast<float>(dh);
			// (the door shut, all the way, and none about to swing to: the last one's door closed before the next one's in.
			// A door left open with nobody coming or going (the game's doors stick open now and then) is shut; still open
			// 6 s on, it's taken as shut all the same: a stuck door never keeps everyone out)
			bool doorShut = true;
			{
				static float s_openFor = 0.0f;
				if (auto* door = ExitDoor(*shop)) {
					const auto st = RE::BGSOpenCloseForm::GetOpenState(door);
					doorShut = st == RE::BGSOpenCloseForm::OPEN_STATE::kClosed || st == RE::BGSOpenCloseForm::OPEN_STATE::kNone;
				}
				const bool using_ = std::any_of(g_visitors.begin(), g_visitors.end(), [](const Visitor& o) {
					return o.closeDoorIn > 0.0f || (o.toDoor && o.phase == Phase::Walking);
				});
				if (doorShut && !using_) {
					s_openFor = 0.0f;
				} else if (!using_) {
					s_openFor += a_dt;
					if (s_openFor > 2.0f && s_openFor - a_dt <= 2.0f) {
						if (auto* door = ExitDoor(*shop)) {
							RE::BGSOpenCloseForm::SetOpenState(door, false, false);  // (left open, nobody at it: shut)
						}
					}
					doorShut = s_openFor > 6.0f;
				}
				doorShut = doorShut && !using_;
			}
			if (g_arrival >= 1.0f && g_sinceArrival > 8.0f && doorShut && static_cast<int>(g_visitors.size()) < (std::min)(shop->maxAtOnce, Shops::MaxAtOnceCap(shop->kind))) {  // (each shop's own; its kind's most)
				g_arrival -= 1.0f;
				g_sinceArrival = 0.0f;
				if (auto* a = PickSomeone(*shop)) {
					const char* n = a->GetDisplayFullName();
					spdlog::info("Customers at {}: {} is coming in", shop->name, n && *n ? n : "someone");
					if (Config::Get().toasts) {
						World::Notify(Lang::F("{name} comes into {shop}", fmt::arg("name", n && *n ? n : Lang::T("Someone")), fmt::arg("shop", shop->name)));
					}
					Arrive(*shop, a);
					++shop->visitorsTotal;
				} else {
					static double s_toldAt = -1e9;
					if (now - s_toldAt > 1.0) {  // (once a game hour at most)
						s_toldAt = now;
						if (sim::Unknown(shop->state)) {
							spdlog::info("Customers at {}: a customer was due, but the shop is unknown yet (reputation {:.1f}): today's "
										 "walk-in has been, and nobody the word reached (flyers) can come",
								shop->name, shop->state.reputation);
						} else {
							spdlog::info("Customers at {}: a customer was due, but nobody who could come is within {:.0f} units of the shop "
										 "(Settings: search radius)",
								shop->name, Config::Get().searchRadius);
						}
					}
				}
			}
			g_arrival = (std::min)(g_arrival, 2.0f);
		}
		CallToPay(*shop);
		for (std::size_t i = 0; i < g_visitors.size();) {
			bool done = false;
			{
				const Who who(ActorOf(g_visitors[i]));
				Update(g_visitors[i], *shop, a_dt, done);
			}
			if (done) {
				SendHome(g_visitors[i]);
				g_visitors.erase(g_visitors.begin() + static_cast<std::ptrdiff_t>(i));
			} else {
				++i;
			}
		}
		Lids(false);
		g_chatClock += a_dt;
	}

	// 'CUST' version 1: who was mid-visit, and where they go back to
	void Save(SKSE::SerializationInterface* a_i)
	{
		if (!a_i->OpenRecord('CUST', 3)) {
			return;
		}
		const std::uint32_t n = static_cast<std::uint32_t>(g_visitors.size());
		a_i->WriteRecordData(&n, sizeof(n));
		for (const auto& v : g_visitors) {
			const std::uint8_t in = v.interior ? 1 : 0;
			a_i->WriteRecordData(&v.actor, sizeof(v.actor));
			a_i->WriteRecordData(&v.home, sizeof(v.home));
			a_i->WriteRecordData(&v.marker, sizeof(v.marker));
			a_i->WriteRecordData(&in, sizeof(in));
		}
		// (who's been in, the last game day, and when: kept with the save. Lost on every load, the same people came
		// back in again and again)
		const std::uint32_t r = static_cast<std::uint32_t>(g_recentAt.size());
		a_i->WriteRecordData(&r, sizeof(r));
		for (const auto& [at, id] : g_recentAt) {
			a_i->WriteRecordData(&at, sizeof(at));
			a_i->WriteRecordData(&id, sizeof(id));
		}
		// (version 3: each one's torches, taken while they're in: given back as they're sent home on loading)
		for (const auto& v : g_visitors) {
			const std::uint32_t t = static_cast<std::uint32_t>(v.torches.size());
			a_i->WriteRecordData(&t, sizeof(t));
			for (const auto& [id, c] : v.torches) {
				a_i->WriteRecordData(&id, sizeof(id));
				a_i->WriteRecordData(&c, sizeof(c));
			}
		}
	}

	void LoadRecord(SKSE::SerializationInterface* a_i, std::uint32_t a_version)
	{
		g_visitors.clear();
		if (a_version < 1 || a_version > 3) {
			return;
		}
		std::uint32_t n = 0;
		if (a_i->ReadRecordData(&n, sizeof(n)) != sizeof(n) || n > 64) {
			return;
		}
		for (std::uint32_t k = 0; k < n; ++k) {
			Visitor      v;
			std::uint8_t in = 0;
			RE::FormID   a = 0, h = 0, m = 0;
			if (a_i->ReadRecordData(&a, sizeof(a)) != sizeof(a) || a_i->ReadRecordData(&h, sizeof(h)) != sizeof(h) ||
				a_i->ReadRecordData(&m, sizeof(m)) != sizeof(m) || a_i->ReadRecordData(&in, sizeof(in)) != sizeof(in)) {
				break;
			}
			a_i->ResolveFormID(a, v.actor);
			a_i->ResolveFormID(h, v.home);
			a_i->ResolveFormID(m, v.marker);
			v.interior = in != 0;
			g_visitors.push_back(std::move(v));
		}
		if (a_version >= 2) {
			std::uint32_t r = 0;
			if (a_i->ReadRecordData(&r, sizeof(r)) == sizeof(r) && r <= 4096) {
				for (std::uint32_t k = 0; k < r; ++k) {
					double     at = 0.0;
					RE::FormID id = 0, now = 0;
					if (a_i->ReadRecordData(&at, sizeof(at)) != sizeof(at) || a_i->ReadRecordData(&id, sizeof(id)) != sizeof(id)) {
						break;
					}
					if (a_i->ResolveFormID(id, now) && now) {
						g_recent.insert(now);
						g_recentAt.push_back({ at, now });
					}
				}
			}
		}
		if (a_version >= 3) {
			for (auto& v : g_visitors) {
				std::uint32_t t = 0;
				if (a_i->ReadRecordData(&t, sizeof(t)) != sizeof(t) || t > 64) {
					break;
				}
				for (std::uint32_t k = 0; k < t; ++k) {
					RE::FormID   id = 0, now = 0;
					std::int32_t c = 0;
					if (a_i->ReadRecordData(&id, sizeof(id)) != sizeof(id) || a_i->ReadRecordData(&c, sizeof(c)) != sizeof(c)) {
						break;
					}
					if (a_i->ResolveFormID(id, now) && now) {
						v.torches.push_back({ now, c });
					}
				}
			}
		}
		// everyone who was mid-visit goes home once the game is running
		SKSE::GetTaskInterface()->AddTask([]() { SendAllHome(); });
	}

	void Revert()
	{
		g_visitors.clear();
		g_gridShop = 0;
		g_gridDirty = true;
		g_recent.clear();
		g_recentAt.clear();
		g_lastHours = 0.0;
	}
	bool IsGuard(RE::Actor* a_a) { return Guarding(a_a); }

	const char* NeverComes(RE::Actor* a_a)
	{
		if (!a_a) {
			return "nobody";
		}
		if (a_a->IsGuard()) {
			return "a guard, on duty";
		}
		if (a_a->IsPlayerTeammate() || Guarding(a_a)) {
			return "a bodyguard, follower or hireling: they stay with whoever they guard";
		}
		if (Wench(a_a)) {
			return "one of the Immersive Wenches: they keep to their tavern";
		}
		if (Staff::IsHired(a_a)) {
			return "your hired hand";
		}
		if (Bard::Is(a_a)) {
			return "your tavern's bard";
		}
		if (Cook::Is(a_a)) {
			return "your tavern's cook";
		}
		if (Workshop::IsMannequin(a_a)) {
			return "a mannequin";
		}
		if (a_a->IsChild()) {
			return "a child";
		}
		if (auto* race = a_a->GetRace(); !race || !race->HasKeywordString("ActorTypeNPC")) {
			return "not one of the people";
		}
		if (!Config::Get().allowEssential && a_a->IsEssential()) {
			return "essential (Settings: essential NPCs don't shop)";
		}
		return nullptr;
	}

	RE::Actor* StandIn(RE::Actor* a_for, const Shops::Shop& a_s)
	{
		if (!a_for) {
			return nullptr;
		}
		auto*            town = Flyers::TownOf(a_for->GetCurrentLocation());
		auto*            ws = a_for->GetWorldspace();
		auto*            cell = a_for->GetParentCell();
		const auto       at = a_for->GetPosition();
		std::vector<RE::Actor*> close, others;
		auto consider = [&](RE::Actor* a) {
			if (!a || a == a_for || std::find(close.begin(), close.end(), a) != close.end() || std::find(others.begin(), others.end(), a) != others.end()) {
				return;
			}
			if (std::find(a_s.known.begin(), a_s.known.end(), a->GetFormID()) != a_s.known.end() || !Eligible(a)) {
				return;
			}
			// someone of the same town (or, out of one, close by)
			auto* their = Flyers::TownOf(a->GetCurrentLocation());
			const bool same = town ? their == town : (a->GetParentCell() == cell || (ws && a->GetWorldspace() == ws && World::Dist2D(a->GetPosition(), at) < 4000.0f));
			if (!same) {
				return;
			}
			// (one there, in sight of it: who it's handed on to, first)
			const bool here = a->GetParentCell() == cell && a->GetPosition().GetDistance(at) < 2000.0f;
			(here ? close : others).push_back(a);
		};
		if (auto* pl = RE::ProcessLists::GetSingleton()) {
			for (auto* list : { &pl->highActorHandles, &pl->middleHighActorHandles, &pl->middleLowActorHandles, &pl->lowActorHandles }) {
				for (auto& h : *list) {
					auto ptr = h.get();
					consider(ptr.get());
				}
			}
		}
		if (auto* pc = ws ? ws->persistentCell : nullptr) {
			pc->ForEachReference([&](RE::TESObjectREFR* a_ref) {
				consider(a_ref ? a_ref->As<RE::Actor>() : nullptr);
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}
		auto& from = close.empty() ? others : close;
		if (from.empty()) {
			return nullptr;
		}
		static std::mt19937 s_rng{ std::random_device{}() };
		return from[std::uniform_int_distribution<std::size_t>(0, from.size() - 1)(s_rng)];
	}
}
