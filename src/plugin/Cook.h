// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

namespace Shops
{
	struct Shop;
}

// The tavern's cook: one of four (EspIds::kCooks: two women, two men, each a different people, each in a voice the
// game's innkeepers speak in), hired in the tavern's ledger. They keep to the kitchen (a sandbox round its fire:
// cooking at a spit or a pot you've put there, sitting, eating, about the room) and talk as the game's innkeepers do:
// "What have you got for sale?" (the inn's food and drink: what you pay goes in the till) and its rumors.
// The tavern's hired hand has the same lines while she's its hand.
namespace Cook
{
	// gold a day: the first day's on taking them on (from your purse, what it's short from the till); each day after,
	// from the till. Not paid for over a week, they go
	inline constexpr int kWage = 60;

	bool Hire(Shops::Shop& a_shop, int a_which, std::string& a_why);
	void LetGo(Shops::Shop& a_shop);
	bool Is(const RE::Actor* a_actor);  // one of the cooks (theirs, wherever they are)
	std::string VoiceOf(int a_which);   // their voice type ("FemaleNord")
	void Tick(float a_dt);
	void Install();  // (the barter menu watched: what you pay them goes in the till)
	void Forget();   // another game is being loaded
}
