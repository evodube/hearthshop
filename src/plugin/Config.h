// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Data\SKSE\Plugins\Hearthshop.ini
namespace Config
{
	struct Values
	{
		// Keys (DirectInput scan codes)
		int ledgerKey = 0x41;     // F7: the shop ledger, anywhere (and, while placing something, never mind); 0 = unbound
		int rotateLeftKey = 0xCB;  // Left arrow (while placing): turn; the mouse wheel turns too
		int rotateRightKey = 0xCD; // Right arrow
		int raiseKey = 0xC8;       // Up arrow (while placing, held): raise
		int lowerKey = 0xD0;       // Down arrow: lower
		int lookKey = 0;           // while placing: look around the preview (free camera); middle-click does it too
		int flipKey = 0xC7;        // Home (placing): a quarter turn end over end (twice: upside down)
		int sideFlipKey = 0xCF;    // End (placing): a quarter turn over on its side
		int placeKey = 0;          // while placing: put it down (a click does it too); 0 = the click only
		int cancelKey = 0;         // while placing: never mind (right-click, Esc and the ledger key do it too)
		int nearerKey = 0;         // while placing: bring it nearer (the modifier + wheel does it too)
		int furtherKey = 0;        //                push it further
		int fineKey = 0x1D;        // held while turning: a degree at a time (Left Ctrl)
		int scaleUpKey = 0x0D;     // = (while placing furniture or a decoration): bigger
		int scaleDownKey = 0x0C;   // -: smaller
		int wheelMoveKey = 0x2A;   // held with the wheel: nearer / further instead of turning (Left Shift)
		int freeKey = 0x2A;        // held while placing: no snapping to the grid or to 15 degrees (Left Shift); 0 = none
		bool pad = true;           // a controller works the workshop bar and placing (Back held: the ledger)
		int workshopKey = 0x30;    // B: the workshop bar, in your shop (furnishing it); 0 = unbound
		int barLeftKey = 0xCB;     // the bar: the card to the left (Left arrow)
		int barRightKey = 0xCD;    //          the card to the right (Right arrow)
		int barOpenKey = 0xC8;     //          open the group / take the piece out (Up arrow)
		int barBackKey = 0xD0;     //          back to the groups (Down arrow; Backspace too)
		int barPickUpKey = 0;      //          pick up the piece you look at (0: your activate key)
		int barRemoveKey = 0xD3;   //          put it away, pressed twice (Delete)
		int barDressKey = 0x1C;    //          dress the mannequin you look at (Enter)
		int barPoseKey = 0xD2;     //          pose the mannequin you look at (Insert; with Living Mannequins' pose patch)

		// Customers
		int   maxCustomers = 4;          // in the shop at once: a new shop's (and an older save's) to start with; each shop has its own
		int   maxUpstairs = 2;           // on a floor above the door's at once (0: no limit): more, and they jammed its stairs
		float arrivalScale = 1.0f;       // x the economy's arrivals while you're there
		float searchRadius = 60000.0f;   // how far around the shop's door people are picked from (game units)
		bool  allowEssential = true;     // essential NPCs can shop (those in a quest never are)
		int   customerSex = 0;           // who comes in: 0 everyone, 1 women, 2 men
		float browseSeconds = 4.0f;      // at each shelf
		bool  serveYourself = true;      // with you in the shop and no hand at work, customers wait at the counter for you to serve them
		float servePatience = 45.0f;     // seconds they wait there for you (then they leave the money on the counter, put out)
		float furnitureGap = 16.0f;      // the room's navmesh cut this far round each piece (game units): how near people walk to it
		bool  orders = true;             // now and then a customer asks for something you don't have out: an order, to bring them in a few days
		bool  flyers = true;             // flyers (notes), printed at the ledger and given to people round the land ("Give a flyer"): customers from further off
		int   flyerPrice = 2;            // gold a flyer
		bool  customerChatter = true;    // the game's own lines: the hand's greeting at the counter, a goodbye

		// Economy
		float sellScale = 1.0f;          // x the gold each sale makes
		int   shopPrice = 1;             // x what a shop costs to buy: 1, 2 or 3
		bool  upkeep = true;             // daily rent and taxes

		// Placement
		float placeDistance = 260.0f;    // furniture, in front of you
		float buildDistance = 700.0f;    // shops: their near side, in front of you (700 = 10 m)
		float rotateStep = 15.0f;        // degrees a turn (the wheel and the arrow keys)
		bool  snap = true;               // furniture snaps to 15 degrees and 8 units
		bool  materials = true;          // furniture costs materials to build (Materials), from your pack
		float yardSize = 900.0f;         // the yard round a shop you can furnish outside: out this far each way (12.5 m: 25 m across)
		bool  showYard = true;           // its edge drawn on the ground while furnishing outside
		bool  shapeGround = true;        // the ground meets each shop: level with its doorstep under it, blended out
		float groundBlend = 384.0f;      // how far round a shop the ground is blended back into the land
		float doorYard = 192.0f;         // level ground out from each door before the blend
		bool  settleNow = true;          // reshaping the ground right away: a hop into a small room and back

		// Interface
		float uiScale = 0.8f;
		float barScale = 0.9f;           // the workshop bar's own size (its page; the ledger has uiScale)
		float mouseSpeed = 1.0f;
		bool  toasts = true;             // "Ulfberth bought 2 Iron Daggers"
		bool  webLedger = true;          // the ledger as Magelight UI's HTML page, when it's installed (off: the classic one)
		int   webStyle = 1;              // the Magelight pages' look: 0 the merchant's ledger (brass and walnut), 1 Dear Diary (near-black pages in a bronze frame, warm text)
		bool  motion = true;             // the Magelight pages' animations (pages sliding in, figures rolling, coins flying); off: shown at once
		bool  pictures = true;           // the Magelight ledger's pictures: goods and furniture from their models (Phantasm's, or ours), hands' portraits (Phantasm)

		// Diagnostics
		bool debugGrid = false;          // show the customers' walk grid on the Furnish page
		bool logInput = false;
		bool logCustomers = true;
		bool logChatter = true;          // every line Hearthshop has someone say, followed to its subtitle going (Hearthshop.log)
	};

	const Values& Get();
	Values&       Edit();
	void          Load();
	void          Save();
	const char*   KeyName(int a_scan);
	std::vector<std::pair<int, const char*>> AllKeys();  // every key with a name, in scan-code order

	// Binding a key from a menu that doesn't hand us the keyboard (SKSE Menu Framework's): the keyboard read directly.
	// Call every frame while waiting; returns a DirectInput scan code when a key goes down, 0x01 for Esc, -1 for none yet.
	int PollKeyPress();
	bool IsHeld(int a_scan);  // a key held down right now (a DirectInput scan code), or a controller button standing for it
	void PadHold(int a_scan, bool a_on);  // a controller button held that stands for this key (building: see main.cpp)
	void ResetKeyPoll();  // (when the wait starts: keys already held don't count)
}
