// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

namespace Shops
{
	struct Shop;
}

// The tavern's bard: one of four (EspIds::kBards: two women, two men, each a different people, each in a voice the
// game's bards sing in), hired in the tavern's ledger for a fee. While you're in the tavern they stand by its fire and
// play and sing, as the game's own bards do in its inns (Skyrim.esm's BardSongs quest: its songs, its tunes on lute,
// flute and drum, the songs the bard's voice has).
namespace Bard
{
	// gold a day: the first day's on taking them on (from your purse, what it's short from the till); each day after,
	// from the till (what it's short from your purse). Not paid, they go
	inline constexpr int kWage = 100;

	bool        Hire(Shops::Shop& a_shop, int a_which, std::string& a_why);
	void        LetGo(Shops::Shop& a_shop);
	bool        Is(const RE::Actor* a_actor);  // one of the bards (theirs, wherever they are)
	std::string VoiceOf(int a_which);          // their voice type ("FemaleYoungEager")
	std::vector<std::string> SongsOf(int a_which);  // what they sing (as the game picks for their voice)
	// the shop's bard playing now (set playing, you there), and where they stand
	bool        Playing(int a_shop, RE::NiPoint3& a_at);
	void        Tick(float a_dt);
	void        Forget();  // another game is being loaded
}
