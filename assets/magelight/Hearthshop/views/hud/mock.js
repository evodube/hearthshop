/* Hearthshop workshop bar: sample data for looking at the page in a browser (does nothing in game). Left / Right
   pick, Up opens or takes out, Down goes back, as the game's keys do. */
(function () {
	if (window.__MAGELIGHT__) return;
	const groups = [["Goods", "goods"], ["Shelves", "piece:0"], ["Display", "piece:1"], ["Counters", "piece:2"], ["Tables", "piece:3"], ["Seating", "piece:4"], ["Storage", "piece:5"], ["Decor", "piece:6"], ["Lights", "piece:7"]];
	const pieces = { 1: ["Shelf 1", "Shelf 2", "Fine Shelf 1", "Wall Shelf", "Corner Shelf"], 2: ["Display Case", "Jewel Case", "Weapon Rack", "Mannequin"], 3: ["Hired Counter", "Counter", "Fine Counter"], 4: ["Round Table", "Long Table", "Side Table"], 5: ["Chair", "Bench", "Stool"], 6: ["Shop Chest", "Barrel", "Strongbox"], 7: ["Hanging Herbs", "Rug", "Banner", "Potted Plant"], 8: ["Wall Candles", "Lantern", "Chandelier", "Street Lamp"] };
	const kinds = [["Food", 7, 31], ["Drink", 8, 12], ["Ingredients", 6, 18], ["Ore and Ingots", 12, 9], ["Tools", 15, 4]];
	const things = { 7: [["Sweetroll", 8], ["Potato", 6], ["Leek", 5], ["Cabbage", 4], ["Apple Pie", 3]], 8: [["Alto Wine", 5], ["Nord Mead", 7]], 6: [["Salt Pile", 9], ["Lavender", 6], ["Garlic", 3]], 12: [["Iron Ingot", 4], ["Garnet", 2]], 15: [["Pickaxe", 2], ["Hammer", 2]] };
	const V = { level: 0, group: 1, kind: 0, piece: 0, placing: false };
	function state() {
		let cards, sel, crumbs = ["Workshop"];
		if (V.level === 0) { cards = groups.map(([n, m]) => ({ name: n, mark: m })); sel = V.group; }
		else if (V.group === 0 && V.level === 1) { cards = kinds.map(([n, c, k]) => ({ name: n, n: k, mark: "cat:" + c })); sel = V.kind; crumbs.push("Goods"); }
		else if (V.group === 0) { const c = kinds[V.kind][1]; cards = things[c].map(([n, k]) => ({ name: n, n: k, mark: "cat:" + c })); sel = V.piece; crumbs.push("Goods", kinds[V.kind][0]); }
		else { cards = pieces[V.group].map((n) => ({ name: n, mark: "piece:" + (V.group - 1) })); sel = V.piece; crumbs.push(groups[V.group][0]); }
		const keys = V.placing ?
			[["Click", "Put it down"], ["Wheel", "Turn (hold Left Shift: finely)"], ["Page Up / Page Down", "Up / down"], ["Up / Down", "Nearer / further"], ["Middle-click", "Look around it"], ["Left / Right", "Pick another"], ["Right-click", "Back"], ["B", "Close"]] :
			[["Left / Right", "Pick"], ["Up / Click", V.level === 0 || (V.group === 0 && V.level === 1) ? "Open" : "Take it out"]].concat(V.level ? [["Down / Right-click", "Back"]] : []).concat([["B", "Close"]]);
		return { bar: true, style: 1, level: V.level, crumbs, pos: sel + 1 + " / " + cards.length, cards, sel, keys, keysTitle: V.placing ? "Placing" : "",
			target: V.placing ? null : { name: "Bread shelf", keys: [["E", "pick up"], ["Delete", "put away"]] } };
	}
	const push = () => window.hsBar(JSON.stringify(state()));
	window.hsMockBar = function () {
		push();
		document.addEventListener("keydown", (e) => {
			const n = state().cards.length;
			if (e.key === "ArrowLeft" || e.key === "ArrowRight") { const d = e.key === "ArrowLeft" ? -1 : 1; if (V.level === 0) V.group = Math.max(0, Math.min(n - 1, V.group + d)); else if (V.group === 0 && V.level === 1) V.kind = Math.max(0, Math.min(n - 1, V.kind + d)); else V.piece = Math.max(0, Math.min(n - 1, V.piece + d)); }
			else if (e.key === "ArrowUp") { if (V.level === 0) { V.level = 1; V.piece = 0; V.kind = 0; } else if (V.group === 0 && V.level === 1) { V.level = 2; V.piece = 0; } else V.placing = true; }
			else if (e.key === "ArrowDown") { if (V.placing) V.placing = false; else if (V.level > 0) V.level--; }
			else return;
			e.preventDefault(); push();
		});
	};
})();
