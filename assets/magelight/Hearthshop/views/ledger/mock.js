/* Hearthshop ledger: sample data for looking at the page outside the game (a browser). In game the plugin's own
   state replaces it: this file does nothing when Magelight is there. */
(function () {
	if (window.__MAGELIGHT__) return;
	const kinds = [
		["General Goods", "A little of everything: food, tools, ingredients. Steady trade all day.", 2500, 20, true, false],
		["Alchemy", "Potions, poisons and ingredients. Adventurers pay well for a good draught.", 3000, 25, false, false],
		["Jewelry", "Rings, necklaces and gems. Few customers, deep purses: nobles come here.", 4500, 35, false, false],
		["Clothing", "Fine clothes and shoes. The well-to-do of the town are your trade.", 3000, 25, false, false],
		["Blacksmith", "Arms and armour, ore and ingots. Guards, sellswords and adventurers.", 4000, 30, false, false],
		["Tavern", "Food and drink, from late morning to the small hours. The busiest of all.", 5000, 40, false, false],
		["Whiterun Market Stall", "An open plains-market stall. Cheap to set up, busy in daylight.", 600, 5, false, true],
		["Riften Market Stall", "A canal-market stall under a canopy. Locals and Khajiit traders.", 600, 5, false, true],
		["Winterhold Market Stall", "A cold-country stall. Few passers-by, but they need what you sell.", 600, 5, false, true],
	].map((k, i) => ({ kind: i, name: k[0], blurb: k[1], price: k[2], upkeep: k[3], taken: k[4], stall: k[5] }));

	const it = (id, name, n, cat) => ({ id, name, n, cat });
	const S = {
		gold: 3840, phantasm: false, views: false, portraits: {}, pics: {},
		kinds,
		shops: [
			{
				id: 1, name: "The Gilded Ladle", kind: 0, kindName: "General Goods", trade: "anything", stall: false, packed: false, open: true, here: true,
				canFurnish: true, outside: false, why: "", hours: [10, 19], inHours: true, till: 1284, upkeep: 20, markup: 1.15, fair: 1.1, appeal: 1.02,
				maxAtOnce: 4, ground: { on: true, reach: 350, max: 350 }, reputation: 58, soldToday: 23, goldToday: 214, soldTotal: 412, goldTotal: 5180,
				visitors: 601, inNow: 2, hasChest: true, variety: 0.74,
				stock: [[7, 31], [8, 12], [6, 18], [13, 9], [15, 4], [11, 3]].map(([cat, n]) => ({ cat, n })),
				items: [
					it(0x64b3f, "Sweetroll", 8, 7), it(0x64b41, "Potato", 6, 7), it(0x669a5, "Leek", 5, 7), it(0x64b3d, "Cabbage", 4, 7), it(0x65c9f, "Apple Pie", 3, 7),
					it(0x34c5e, "Alto Wine", 5, 8), it(0x3133b, "Nord Mead", 7, 8), it(0x34cdf, "Salt Pile", 9, 6), it(0x6bc02, "Lavender", 6, 6),
					it(0x6bc00, "Garlic", 3, 6), it(0x1d4ec, "Iron Ingot", 4, 13), it(0x5ad9d, "Garnet", 2, 13), it(0x75c1a, "Pickaxe", 2, 15), it(0x2e4e2, "Petty Soul Gem", 3, 11),
				],
				off: [],
				best: [["Sweetroll", 64, 0x64b3f], ["Nord Mead", 41, 0x3133b], ["Salt Pile", 37, 0x34cdf], ["Alto Wine", 22, 0x34c5e], ["Apple Pie", 18, 0x65c9f]].map(([name, n, id]) => ({ name, n, id })),
				log: [
					[0, 15, "Ysolda bought 2 Sweetrolls", 12, true], [0, 14, "A Traveler bought Alto Wine", 9, true], [0, 13, "Lucia opened up", 0, false],
					[0, 12, "You took 600 gold from the till (1,284 left in it)", -600, false], [0, 9, "Lucia's wage", -18, false], [0, 6, "Rent and taxes for 1 day", -20, false],
					[1, 21, "Lucia shut up shop for the night", 0, false], [1, 18, "A Noble bought 2 Garnets", 148, false], [1, 16, "Brenuin bought Nord Mead", 7, false],
					[1, 11, "Took on Lucia at 18 gold a day", 0, false], [2, 15, "Renamed from Dan's General Goods", 0, false], [3, 10, "Bought for 2,500 gold", -2500, false],
				].map(([ago, hour, text, gold, fresh]) => ({ ago, hour, text, gold, fresh })),
				hires: [{ id: 0x1a6a4, name: "Lucia", wage: 100, wageMin: 100, wageMax: 500, unpaid: 0, owed: 0, female: true }],
				flyers: 7, knownBy: 23, word: 21, reach: [{ name: "Whiterun", given: 14, days: 8 }, { name: "Riverwood", given: 6, days: 3 }, { name: "Rorikstead", given: 3, days: 9 }],
				orders: [{ id: 1, item: 0x64b3f, name: "Sweetroll", n: 3, gold: 32, who: "Ysolda", hours: 52, have: 4 }, { id: 2, item: 0x3133b, name: "Nord Mead", n: 2, gold: 24, who: "Brenuin", hours: 9, have: 0 }],
				candidates: [], handWhy: "",
				furniture: [
					[0x8001, "Shelf 1", "", 0, 3.1, true], [0x8002, "Fine Shelf 1", "Bread shelf", 0, 4.6, true], [0x8003, "Hired Counter", "", 2, 2.2, true],
					[0x8004, "Display Case", "Gem case", 1, 5.8, true], [0x8005, "Shop Chest", "", 5, 6.4, true], [0x8006, "Round Table", "", 3, 3.9, true],
					[0x8007, "Wall Candles", "", 7, 2.7, true], [0x8008, "Hanging Herbs", "", 6, 4.1, true],
				].map(([id, name, custom, cat, m, move]) => ({ id, name, custom, cat, m, move })),
				yard: [[0x8101, "Market Crate", "", 6, 14.2, false], [0x8102, "Street Lamp", "", 7, 16.8, false]].map(([id, name, custom, cat, m, move]) => ({ id, name, custom, cat, m, move })),
				look: { id: 0x8002, name: "Bread shelf", cat: 0 }, blocked: false,
			},
			{
				id: 2, name: "Riverwood Stall", kind: 6, kindName: "Whiterun Market Stall", trade: "anything", stall: true, packed: false, open: false, here: false,
				canFurnish: false, outside: false, why: "Go to the shop (inside it, at your stall, or in its yard outside) to furnish it.", hours: [7, 19], inHours: true,
				till: 96, upkeep: 5, markup: 1.6, fair: 1.05, appeal: 0.62, maxAtOnce: 2, ground: { on: false, reach: 0, max: 350 }, reputation: 22,
				soldToday: 0, goldToday: 0, soldTotal: 38, goldTotal: 402, visitors: 71, inNow: 0, hasChest: true, variety: 0.31,
				stock: [{ cat: 16, n: 6 }, { cat: 7, n: 4 }],
				items: [it(0x3ad8e, "Deer Hide", 4, 16), it(0x3ad93, "Wolf Pelt", 2, 16), it(0x65c97, "Venison", 4, 7)],
				off: [], best: [{ name: "Wolf Pelt", n: 12, id: 0x3ad93 }, { name: "Venison", n: 9, id: 0x65c97 }],
				log: [[1, 19, "Closed: nothing left out to sell", 0, false], [2, 8, "Rent and taxes for 1 day", -5, false], [4, 9, "Bought for 600 gold", -600, false]].map(([ago, hour, text, gold, fresh]) => ({ ago, hour, text, gold, fresh })),
				hires: [], handWhy: "A hand needs a Hired Counter to stand behind: put one in the shop first (the workshop bar's Counters).",
				candidates: [], furniture: [[0x8201, "Stall Table", "", 3, 512.4, true]].map(([id, name, custom, cat, m, move]) => ({ id, name, custom, cat, m, move })), yard: [], look: null, blocked: false,
			},
			{
				id: 3, name: "The Frost Hearth", kind: 5, kindName: "Tavern", trade: "food and drink", stall: false, packed: true, open: false, here: false,
				canFurnish: false, outside: false, why: "", hours: [10, 26], inHours: false, till: 0, upkeep: 40, markup: 1.25, fair: 1.25, appeal: 1, maxAtOnce: 6,
				ground: { on: true, reach: 210, max: 350 }, reputation: 41, soldToday: 0, goldToday: 0, soldTotal: 233, goldTotal: 2010, visitors: 318, inNow: 0,
				hasChest: true, variety: 0, stock: [], items: [], off: [], best: [{ name: "Nord Mead", n: 88, id: 0x3133b }],
				log: [[6, 20, "Packed away", 0, false]].map(([ago, hour, text, gold, fresh]) => ({ ago, hour, text, gold, fresh })),
				hires: [], handWhy: "", candidates: [], furniture: [], yard: [], look: null, blocked: false,
			},
		],
		cfg: {
			webLedger: true, pictures: true, uiScale: 1, barScale: 1, motion: true, arrivalScale: 1, browseSeconds: 8, chatter: true, serveYourself: true, orders: true, flyers: true, flyerPrice: 2, searchRadius: 40000, allowEssential: false, stallWalkers: true,
			customerSex: 0, sellScale: 1, upkeep: true, toasts: true, rotateStep: 15, placeDistance: 300, buildDistance: 1400, snap: true, yardSize: 900,
			showYard: true, shapeGround: true, groundOk: true, settleNow: false, logCustomers: false,
			keys: [
				["ledgerKey", "Open the ledger", "Anywhere: buying, business, furnishing, settings. While placing something, it cancels.", 65, "F7", 0],
				["placeKey", "Put it down", "While placing something: put it down there. A click does it too.", 0, "", 0],
				["cancelKey", "Cancel", "While placing something: never mind. Right-click, Esc and the ledger key do it too.", 0, "", 0],
				["rotateLeftKey", "Turn left", "While placing something. The mouse wheel turns things too.", 203, "Left", 0],
				["rotateRightKey", "Turn right", "While placing something.", 205, "Right", 0],
				["raiseKey", "Raise", "While placing something, held: up.", 201, "Page Up", 0],
				["lowerKey", "Lower", "While placing something, held: down.", 209, "Page Down", 0],
				["nearerKey", "Nearer", "While placing something: bring it nearer you.", 200, "Up", 0],
				["furtherKey", "Further", "While placing something: push it further off.", 208, "Down", 0],
				["fineKey", "Fine turn (hold)", "Held while turning: a degree at a time.", 42, "Left Shift", 0],
				["scaleUpKey", "Bigger", "While placing furniture or a decoration: 5% bigger.", 78, "Num +", 0],
				["scaleDownKey", "Smaller", "While placing furniture or a decoration: 5% smaller.", 74, "Num -", 0],
				["freeKey", "Free placement (hold)", "Held while placing: no snapping, and goods go just where you aim.", 56, "Left Alt", 0],
				["flipKey", "Flip", "While placing a good, furniture or a decoration: a quarter turn end over end.", 33, "F", 0],
				["sideFlipKey", "Flip on its side", "While placing a good, furniture or a decoration: a quarter turn over on its side.", 34, "G", 0],
				["lookKey", "Look around", "While placing: the preview stays put and the camera's free.", 0, "", 0],
				["workshopKey", "Workshop bar", "In your shop: furnish it from the cards along the bottom of the screen.", 48, "B", 1],
				["barLeftKey", "Bar: left", "The workshop bar: the card to the left.", 203, "Left", 1],
				["barRightKey", "Bar: right", "The workshop bar: the card to the right.", 205, "Right", 1],
				["barOpenKey", "Bar: open / take out", "Open the group picked, or take the piece out to place it.", 200, "Up", 1],
				["barBackKey", "Bar: back", "From the pieces back to the groups.", 208, "Down", 1],
				["barPickUpKey", "Bar: pick up", "Pick up the piece you're looking at. Unbound: your activate key.", 0, "", 1],
				["barRemoveKey", "Bar: put away", "Put the piece you're looking at away (press twice).", 211, "Delete", 1],
				["barDressKey", "Bar: dress", "Open the mannequin you're looking at, to dress it.", 19, "R", 1],
				["barPoseKey", "Bar: pose", "Pick a pose for the mannequin you're looking at.", 210, "Insert", 1],
			].map(([id, label, help, code, name, group]) => ({ id, label, help, code, name, group })),
		},
		focus: { shop: 1, leaf: "overview" },
	};
	window.hsMockState = () => JSON.parse(JSON.stringify(S));
	const near = [{ id: 0x13bab, name: "Faendal", wage: 14, female: false }, { id: 0x13478, name: "Camilla Valerius", wage: 16, female: true }, { id: 0x1a66b, name: "Sven", wage: 12, female: false }];
	// what the game would do with the page's actions, so the preview answers as the game does
	window.hsMock = function (ch, o) {
		console.log("[mock]", ch, JSON.stringify(o));
		const cur = S.shops.find((s) => s.id === o.shop);
		const log = (text, gold) => cur && cur.log.unshift({ ago: 0, hour: 15, text, gold: gold || 0, fresh: true });
		if (ch === "act") {
			if (o.k === "SetOpen" && cur) { cur.open = !!o.v; log(cur.name + (o.v ? " opened" : " closed")); }
			if (o.k === "Collect" && cur) { cur.till -= o.v; S.gold += o.v; log("You took " + o.v + " gold from the till", 0); }
			if (o.k === "Rename" && cur) { log("Renamed from " + cur.name); cur.name = o.t; }
			if (o.k === "SetMarkup" && cur) cur.markup = o.v / 100;
			if (o.k === "SetAtOnce" && cur) cur.maxAtOnce = o.v;
			if (o.k === "SetGround" && cur) cur.ground.reach = o.v;
			if (o.k === "LetGo" && cur) { log("Let " + cur.hires[0].name + " go"); cur.hires = []; cur.candidates = near.slice(); }
			if (o.k === "Hire" && cur) { const c = cur.candidates.find((x) => x.id === o.id); if (c) { cur.hires = [Object.assign({ unpaid: 0 }, c)]; cur.candidates = []; log("Took on " + c.name + " at " + c.wage + " gold a day"); } }
			if (o.k === "RemovePiece" && cur) { cur.furniture = cur.furniture.filter((x) => x.id !== o.id); cur.yard = cur.yard.filter((x) => x.id !== o.id); if (cur.look && cur.look.id === o.id) cur.look = null; }
			if (o.k === "RenamePiece" && cur) cur.furniture.concat(cur.yard, cur.look ? [cur.look] : []).forEach((x) => { if (x.id === o.id) x.custom = o.t; });
			if (o.k === "Pack" && cur) { cur.packed = true; cur.open = false; log("Packed away"); }
			if (o.k === "MoveShop" && cur && cur.packed) { cur.packed = false; log("Set up again"); }
			if (o.k === "Buy") { const k = S.kinds[o.v]; window.hsToast(JSON.stringify({ text: "In game: the " + k.name + " appears in front of you to put down" })); }
			if (o.k === "OpenWorkshop" || o.k === "MovePiece" || (o.k === "MoveShop" && cur && !cur.packed)) window.hsToast(JSON.stringify({ text: "In game: the ledger closes and you place it" }));
		}
		if (ch === "ui") {
			if (o.cfg) S.cfg[o.cfg] = typeof S.cfg[o.cfg] === "boolean" ? !!o.v : o.v;
			if (o.key) { const k = S.cfg.keys.find((x) => x.id === o.key); k.code = o.v; k.name = o.v ? o.name || k.name : ""; }
			if (o.close) window.hsToast(JSON.stringify({ text: "In game: the ledger closes" }));
			return;
		}
		setTimeout(() => window.hsState(window.hsMockState()), 60);
	};
})();
