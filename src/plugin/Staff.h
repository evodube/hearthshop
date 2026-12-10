// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

namespace Shops
{
	struct Shop;
}

// Hired hands: one per shop, anyone from the town who isn't busy with a quest. Paid a daily wage from the
// till (a week overdue and they quit). They keep the shop's hours (open in the morning, shut at night), serve while
// you're away (more trade), and while you're in the shop they're at work behind the counter: in an alias of
// Hearthshop's own quest, whose packages have them lean on it, or stand and serve. Once you leave, they go back to
// their own lives.
namespace Staff
{
	constexpr int kMaxHires = 1;

	struct Candidate
	{
		RE::FormID  actor = 0;
		std::string name;
		int         wage = 0;
	};
	std::vector<Candidate> Candidates(const Shops::Shop& a_shop);  // people near you who'd take the work
	int                    WageFor(const RE::Actor* a_actor);
	// a hand's day's pay, set in the ledger: from 100 to 500 gold a day, 100 to start
	inline constexpr int   kWageDefault = 100, kWageMin = 100, kWageMax = 500;
	inline constexpr int   kOverdueDays = 7;  // days a hand will go unpaid; a day more and they quit
	bool                   SetWage(Shops::Shop& a_shop, RE::FormID a_actor, int a_gold);
	bool                   Hire(Shops::Shop& a_shop, RE::FormID a_actor, std::string& a_why);
	// a hand needs somewhere to stand: a Hired Counter, with room behind it
	bool                   ReadyForHand(const Shops::Shop& a_shop, std::string& a_why);
	void                   LetGo(Shops::Shop& a_shop, RE::FormID a_actor);
	// what a hand is owed (the days they went unpaid), paid now: from your purse, what it's short from the till
	bool                   PayOwed(Shops::Shop& a_shop, RE::FormID a_actor, std::string& a_why);
	bool                   IsHired(const RE::Actor* a_actor);
	// a customer on the way to pay: the hand back behind the counter (from a walk round the shop), and whether one's there
	void                   ToCounter(int a_shopId, bool a_hurry = false);  // a_hurry: put there, not walked
	RE::Actor*             Serve(int a_shopId, RE::Actor* a_customer);  // the hand at the counter stood to serve them, where she is (or null)
	// a line from one of the game's own topics, in their own voice (the game picks which, as it would)
	bool                   Speak(RE::Actor* a_a, RE::FormID a_topic);
	// a hand at work behind the Hired Counter: the counter, and where they stand behind it (else null)
	RE::TESObjectREFR*     PayCounter(int a_shopId, RE::NiPoint3& a_handAt);
	RE::Actor*             HandAtCounter(int a_shopId);  // the hand behind the counter now (or null)
	// where one stands behind a counter (its long side away from the door): customers pay from the other side
	bool                   CounterBehind(const Shops::Shop& a_s, RE::TESObjectREFR* a_counter, RE::NiPoint3& a_at);
	void                   HandOver(int a_shopId);       // the hand passes the goods across the counter (a gesture)
	void                   DoneServing(int a_shopId);    // the sale's done: back on the lean in a moment
	inline constexpr RE::FormID kTopicHello = 0x000142B5;    // Skyrim.esm: DialogueGenericHello ("What can I do for you?")
	inline constexpr RE::FormID kTopicGoodbye = 0x000140FE;  // Skyrim.esm: DialogueGenericGoodbye ("Safe travels.")
	inline constexpr RE::FormID kTopicIdle = 0x0006AEA3;     // Skyrim.esm: DialogueGeneric's idle sounds (a hum, a sigh)
	bool                   AtCounter(int a_shopId);  // (true with no hand at work: nobody to wait for)
	std::string            NameOf(RE::FormID a_actor);

	void Tick(float a_dt);
	void SendAllHome();  // leaving the shop, saving: nobody's left at work
	void Forget();       // another game is being loaded
	// Away: their work between your visits (goods from storage onto the shelves); a_hours: game hours since the last
	void WorkAway(Shops::Shop& a_shop, double a_hours);
}
