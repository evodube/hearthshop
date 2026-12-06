#pragma once
// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).

// The chatter log ([Debug] LogChatter): every line Hearthshop has someone say (Staff::Speak), followed from the
// Say to its subtitle going: when the game began and ended the line, its subtitle's text and how long it stayed up,
// and anything that happened to the speaker while it was playing (moved, unloaded, disabled, a new package, sat or
// stood). A subtitle still up after its line ended, or up far too long, is logged as STUCK. Subtitles from anyone
// else left up that long are logged too, so another mod's can be told from ours.
namespace Chatter
{
	void Install();                                                   // (kDataLoaded: the topic events)
	void Said(RE::Actor* a_actor, RE::FormID a_topic, bool a_sent);   // (Staff::Speak: a Say sent, or not)
	void Tick(float a_dt);
}
