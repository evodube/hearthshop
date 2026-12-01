// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "../sim/WalkGrid.h"

namespace Shops
{
	struct Shop;
}

// The people who come in while you're there and the shop is open: someone from the town who isn't busy with a quest
// steps in through the door (taken from the street out of sight, the door swings open as they come in), walks round
// the shelves on Hearthshop's own walk grid, buys what takes their fancy, pays at the counter and goes back to where
// they were. At a stall they walk up from the street.
namespace Customers
{
	void Tick(float a_dt);
	void SendAllHome();               // the player left, or the game is saving: nobody is left standing in a shop
	void LayoutChanged();             // furniture moved: the walk grid is sampled again
	int  InShop();
	bool Owing(int a_shopId);  // someone in the shop has goods to pay for (at the counter, with a hand at work)
	bool ComingToCounter(int a_shopId);  // someone on their way to pay, or at the counter paying
	bool ChatSlot();           // a moment free for someone to say something in the shop (taken if so)
	void RecheckLater(RE::FormID a_actor);
	// a way across the current shop's room round its furniture (the walk grid customers use): the points to walk to,
	// in turn; none if there's no grid or no way
	std::vector<RE::NiPoint3> GridRoute(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to);  // moved off somewhere: their 3D looked at again in a moment (no one left invisible)
	bool LayoutBlocked();             // no way from the door to the counter (or the shelves) on the last sampling
	const sim::WalkGrid* Grid();      // the current shop's (for the Furnish page's check and the debug view)
	bool                 IsCustomer(const RE::Actor* a_actor);
	// the game's own do-nothing package, given them in place of their own plans (which walk them back out)
	void                 HoldStill(RE::Actor* a_actor);
	bool                 BusyWithQuest(RE::Actor* a_actor);  // in a quest that's under way (one in the journal)
	// Serving them yourself (Config serveYourself): someone at the counter with things to pay for, talked to, is served
	// by you (true: the game's talk is left out); and the prompt for it, in place of "Talk"
	bool                 Serve(RE::TESObjectREFR* a_ref);
	bool                 ServeText(const RE::TESObjectREFR* a_ref, std::string& a_text);
	void                 InstallServeHooks();
	// The game's own navmesh cutting round the shops' furniture: every piece put down (not rugs, hangings, lamps, stairs)
	// counts as an obstacle to the game, as its gates and movable shelves do (Obstacle, a base form's flag), so the
	// game cuts the room's navmesh round its collision and walks everyone round it, right up to it
	void                 InstallObstacleHook();
	// the pieces again, from every shop (on load, and as the layout changes). a_reload: any newly counted that's in
	// already, loaded again so the game takes it as one (a piece just put down is loaded again by the placing)
	void                 RefreshObstacles(bool a_reload = false);

	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);  // the 'CUST' record  // anyone who was mid-visit is sent home
	void Revert();
}
