// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Pictures for the Magelight ledger, drawn by Phantasm (an optional SKSE plugin, Phantasm.dll) when it's installed:
// - each good (and each piece of the catalog) on its own, on a transparent ground: a still, saved once as a PNG in
//   Data\Magelight\Hearthshop\pics, named by its plugin and form id, kept between games;
// - your hired hand, and the people you could hire, standing in a cut-out portrait (Data\...\portraits), drawn once a
//   game when they're near;
// - a good turned in your hand: a live view of it, dragged round and wheeled closer on the page.
// Without Phantasm, goods and pieces are drawn by Hearthshop's own renderer (Icons: the model, lit and textured as the
// game textures it), kept the same way; portraits and turning things in the hand need Phantasm. With Pictures=0 there
// are none: the page draws silhouettes and marks instead.
namespace Pictures
{
	void          Startup();  // kDataLoaded: the pictures already made, and Phantasm
	void          Tick();     // main thread: the next picture asked for
	bool          Phantasm(); // installed (0.2.0 or newer) and Pictures on
	bool          Views();    // goods can be turned in the hand (its live item views, and a Magelight to show them)
	std::string   ItemUrl(RE::FormID a_base);      // "../../pics/<file>", or "" (one is drawn when it can be)
	std::string   PortraitUrl(RE::FormID a_actor); // "../../people/<file>", or "" (drawn when they're near)
	void          Retake(RE::FormID a_actor);      // a new portrait, the next time they're near
	void          DrawCatalog();                   // every catalog piece with no picture yet: drawn (once a game is in)
	void          Hurry(const std::vector<RE::FormID>& a_bases);  // drawn first: on screen now, in this order
	std::uint32_t Stamp();    // counts up with each new picture

	// the live view of a good (one at a time): its picture's URL comes to the sink when it's drawing, "" when it ends
	void OpenView(RE::FormID a_base, std::uint32_t a_w, std::uint32_t a_h);
	void CloseView();
	void Orbit(float a_dx, float a_dy);
	void Zoom(float a_dz);
	void SetViewSink(void (*a_sink)(RE::FormID a_base, const std::string& a_url));
}
