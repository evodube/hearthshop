// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// The ground meets each shop: under the building it's level with the doorstep, and it blends back into the hills
// around it. Done to the game's own height grid as a cell's ground is read from the plugins, before its mesh and
// collision are built from it, so what you see and what you walk on agree. Nothing is saved: the shape follows from
// where the shops stand, every time a cell loads. The game's functions for it are found in its code at start-up
// (any version built like 1.5.97 and 1.7.104; off, and said so in the log, if they aren't found).
namespace Terrain
{
	// One flat pad: a building's footprint (in its own axes) at a height, blended out over Config's distance
	struct Pad
	{
		RE::FormID   worldspace = 0;
		RE::NiPoint3 pos;  // the building's origin
		float        yaw = 0.0f;
		float        minX = 0, minY = 0, maxX = 0, maxY = 0;  // footprint, relative to pos (building axes)
		float        z = 0.0f;                                // the ground's height under it (the doorstep)
	};

	bool Install();  // the hook (kDataLoaded)
	bool Active();

	// The shops changed (bought, moved, packed, set up, loaded): the pads are rebuilt from them and the ground that's
	// loaded is read again where it changes
	void Refresh();
	void Clear();  // another game is being loaded
	void Tick(float a_dt);  // the settings changed: the ground follows (once a slider settles)
}
