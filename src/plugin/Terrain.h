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
	// A shop's ground: its footprint (in its own axes), kept between its walls' foot and its floor, level at its doors, blended out over its own reach
	struct Pad
	{
		RE::FormID   worldspace = 0;
		RE::NiPoint3 pos;  // the building's origin
		float        yaw = 0.0f;
		float        minX = 0, minY = 0, maxX = 0, maxY = 0;  // footprint, relative to pos (building axes)
		float        z = 0.0f;                                // the doorstep: the ground's height out in front of each door
		float        lo = 0.0f;                               // along the walls the ground is kept between these: no lower
		float        hi = 0.0f;                               // than the foot of its walls, no higher than its floor
		float        reach = 350.0f;                          // eased back into the land this far past its walls
		struct Door
		{
			float x = 0, y = 0, out = 0;  // relative to pos (building axes), and which way is out
		};
		std::vector<Door> doors;
	};

	bool Install();  // the hook (kDataLoaded)
	bool Active();

	// The shops changed (bought, moved, packed, set up): the pads are rebuilt from them, and loaded ground they
	// change is read again once it's out of play (the next time the area loads). Returns how many of those cells are
	// in play now (0: nothing to wait for).
	int Refresh();
	void SetPads();
	// After Refresh: with cells in play, a hop into a small room and back (two short loading screens) so the game
	// reads the ground again now; or, with that off, a note that it settles the next time the area loads
	void AfterChange(int a_inPlay);  // the shops were just read from a save: the ground loading from now on follows them
	void Clear();  // another game is being loaded
	std::string Stats();  // the grass hook's minute (patches, blades, time) and the footprints: for the log's Perf lines, then zeroed
	void Tick(float a_dt);  // the settings changed: the ground follows (once a slider settles)
}
