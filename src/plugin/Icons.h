// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Pictures of the catalog's furniture for the workshop bar's cards (as Fallout 4's): each piece's own model, drawn
// once into a small picture from a little above and to the front, lit and textured as the game textures it.
// The models are loaded on the game's thread (Prepare); the pictures are drawn on the render thread, a couple a frame
// (Render), and kept.
namespace Icons
{
	void  Want(RE::FormID a_base);       // a card showing this thing wants its picture (queued)
	void* Get(RE::FormID a_base);        // its picture (an ImTextureID), or null while it isn't drawn yet / can't be
	void  Prepare();                     // the game's thread: load the models wanted (one a frame)
	void  Render(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx);  // the render thread, before the interface is drawn
	// The same from the game's Present, whatever's on screen (the Magelight ledger's open with no ImGui drawn): the
	// device's state kept as it was
	void  RenderAlone(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx);

	// A picture kept as a file too, for the Magelight pages: once drawn, its pixels (BGRA, straight alpha) go to the saver
	void  WantFile(RE::FormID a_base);
	void  Hurry(const std::vector<RE::FormID>& a_bases);  // these first (on screen now, in this order)
	void  SetSaver(void (*a_saver)(RE::FormID a_base, std::vector<std::uint8_t>&& a_bgra, unsigned a_w, unsigned a_h));
}
