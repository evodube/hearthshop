// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

#include "EspIds.h"

// Talk: lines of the game's own, said in the shops (the hand welcoming someone in, telling them what's for sale; a
// customer asking the price), in the speaker's own voice. Hearthshop.esp's chatter topic has an info for each line
// (EspIds::kChatter), sharing one of Skyrim.esm's: its words, and its voice files. Only a line the game has a voice
// file of for the speaker's voice type is said to them (the voice archives are read for which, once, at the start):
// said by someone with no recording of it, a line is a subtitle in silence.
namespace Talk
{
	void Index();       // kDataLoaded: which lines each voice type has (read from the voice archives, off the main thread)
	void GameLoaded();  // the chatter quest started, if a save hasn't it running
	// a line of the pool in their voice (one of those they have, at random). False: none they have, or one's being said
	bool Say(RE::Actor* a_speaker, EspIds::ChatPool a_pool);
	bool Has(RE::Actor* a_speaker, EspIds::ChatPool a_pool);  // a line of the pool in their voice
}
