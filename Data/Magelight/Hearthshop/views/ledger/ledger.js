/* Hearthshop - the shop ledger (Magelight UI page). GPL-3.0, see LICENSE.txt.
   Hearthshop.dll calls window.hsState(json) with the shops (src/plugin/WebUi.cpp), window.hsLang(json) with the
   player's language's lines, window.hsOpen('1'/'0') as the ledger opens and closes, window.hsView(json) with a live
   view of an item (Phantasm) and window.hsToast(json) for a word from the game. The page answers with
   magelight.send('act', {k, shop, id, v, t}) for what the game does, and magelight.send('ui', {...}) for itself. */
(function () {
	"use strict";

	// ------------------------------------------------------------ host
	const ML = window.magelight || null;
	const IN_GAME = !!window.__MAGELIGHT__;
	let LANG = {};
	const t = (s) => LANG[s] || s;
	const N = (s) => s;  // a line shown through t() later (a table's): marked for tools/lang_extract.py
	// named blanks, as the game's own text: tf("{gold} gold", {gold: 5}); a translation may move them about
	const tf = (s, o) => t(s).replace(/\{(\w+)\}/g, (m, k) => (o && o[k] !== undefined ? o[k] : m));
	function send(ch, obj) {
		const txt = JSON.stringify(obj || {});
		if (ML) ML.send(ch, txt); else if (window.hsMock) window.hsMock(ch, obj);
	}
	const act = (k, o) => send("act", Object.assign({ k, shop: typeof U.where === "number" ? U.where : 0 }, o || {}));
	const sound = (n) => { if (ML && ML.sound) ML.sound(n); };
	function escCapture(on) { if (ML) ML.send("__escapecapture", on ? "1" : "0"); }

	// ------------------------------------------------------------ state
	let S = null;  // the shops, from the plugin
	const U = { where: 0, leaf: "overview", cat: -1, editName: false, capture: null, inspect: null, modal: null, open: !IN_GAME, seenShop: 0 };
	try { const k = localStorage.getItem("hshop.ui"); if (k) { const o = JSON.parse(k); U.where = o.where; U.leaf = o.leaf || "overview"; } } catch (e) {}
	function remember() { try { localStorage.setItem("hshop.ui", JSON.stringify({ where: U.where, leaf: U.leaf })); } catch (e) {} }

	const CATS = [N("Weapons"), N("Armor"), N("Clothing"), N("Jewelry"), N("Potions"), N("Poisons"), N("Ingredients"), N("Food"), N("Drink"), N("Books"), N("Scrolls"), N("Soul Gems"), N("Ore and Ingots"), N("Miscellaneous"), N("Spell Tomes"), N("Tools"), N("Hides and Leather")];

	// ------------------------------------------------------------ helpers
	const esc = (s) => String(s == null ? "" : s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
	const $ = (id) => document.getElementById(id);
	const num = (n) => Math.round(n || 0).toLocaleString("en-US");
	const shop = () => (S && typeof U.where === "number" ? S.shops.find((s) => s.id === U.where) : null);
	const clock = (h) => { h = ((h % 24) + 24) % 24; return h === 0 ? t("midnight") : h === 12 ? t("noon") : h < 12 ? tf("{hour} am", { hour: h }) : tf("{hour} pm", { hour: h - 12 }); };
	const when = (e) => e.ago <= 0 ? tf("Today, {time}", { time: clock(e.hour) }) : e.ago === 1 ? tf("Yesterday, {time}", { time: clock(e.hour) }) : tf("{days} days ago", { days: e.ago });
	function appeal(s, markup) { const r = markup / s.fair; return r <= 1 ? 1 + (1 - r) * 1.2 : Math.exp(-(r - 1) * 2.2); }
	function verdict(a) { return a > 1.4 ? [t("A bargain: crowds, thin profit"), "good"] : a > 0.95 ? [t("Fair: the town's price"), "good"] : a > 0.5 ? [t("Dear: fewer will buy"), "warn"] : [t("Gouging: hardly anyone will buy"), "bad"]; }
	const repWord = (r) => r < 15 ? t("Unknown") : r < 35 ? t("Known in town") : r < 55 ? t("Well thought of") : r < 75 ? t("Respected") : r < 90 ? t("Renowned") : t("Famous across the hold");

	// ------------------------------------------------------------ drawings
	const ICON = {
		overview: '<path d="M4 20V10M10 20V4M16 20v-7M22 20H2"/>',
		goods: '<path d="M3 9h18l-2 11H5zM8 9l2-5M16 9l-2-5"/>',
		hand: '<circle cx="12" cy="7" r="3.5"/><path d="M4.5 21c.8-4.4 3.8-7 7.5-7s6.7 2.6 7.5 7"/>',
		furnish: '<path d="M4 20V6h16v14M4 13h16M9 6v14"/>',
		shop: '<path d="M4 10l1.5-5h13L20 10M4 10v10h16V10M4 10h16M9 20v-5h6v5"/>',
		settings: '<circle cx="12" cy="12" r="3"/><path d="M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1L7 17M17 7l2.1-2.1"/>',
		guide: '<path d="M4 5.5C6.5 4 9.5 4 12 6c2.5-2 5.5-2 8-.5V19c-2.5-1.5-5.5-1.5-8 .5-2.5-2-5.5-2-8-.5zM12 6v13.5"/>',
		controls: '<rect x="2" y="6" width="20" height="12" rx="2"/><path d="M6 10h.01M10 10h.01M14 10h.01M18 10h.01M7 14h10"/>',
		coin: '<circle cx="12" cy="12" r="8"/><path d="M12 7v10M9 9.5h4.5a1.5 1.5 0 0 1 0 3h-3a1.5 1.5 0 0 0 0 3H15"/>',
		people: '<circle cx="9" cy="8" r="3"/><path d="M3 20c.6-3.4 3-5.5 6-5.5s5.4 2.1 6 5.5M16 5a3 3 0 0 1 0 6M18 14.5c1.6.6 2.8 2.6 3 5.5"/>',
		star: '<path d="M12 3l2.7 5.6 6.1.9-4.4 4.3 1 6.1L12 17l-5.4 2.9 1-6.1-4.4-4.3 6.1-.9z"/>',
		clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/>',
		warn: '<path d="M12 3l10 18H2zM12 10v5M12 18h.01"/>',
		plus: '<path d="M12 5v14M5 12h14"/>', check: '<path d="M4 12l5 5L20 6"/>', move: '<path d="M12 3v18M3 12h18M8 7l4-4 4 4M8 17l4 4 4-4M7 8l-4 4 4 4M17 8l4 4-4 4"/>',
		pen: '<path d="M4 20l4-1L19 8l-3-3L5 16zM14 7l3 3"/>', x: '<path d="M6 6l12 12M18 6L6 18"/>', box: '<path d="M3 8l9-5 9 5v8l-9 5-9-5zM3 8l9 5 9-5M12 13v8"/>',
		turn: '<path d="M20 12a8 8 0 1 1-2.3-5.6M20 4v4h-4"/>', hammer: '<path d="M14 4l6 6-3 3-6-6zM11 7L3 15l3 3 8-8"/>',
	};
	const ico = (n) => '<svg viewBox="0 0 24 24">' + (ICON[n] || "") + "</svg>";
	const MARK = window.HSMarks.MARK;  // goods by kind, as a silhouette (no picture from Phantasm): 64x64 (../marks.js)
	const mark = (cat, wait) => '<div class="mark' + (wait ? " await" : "") + '"><svg viewBox="0 0 64 64">' + (MARK[cat] || MARK[13]) + "</svg></div>";
	// a picture seen for the first time fades in (not again each time the page is drawn)
	const PICSEEN = new Set();
	const picImg = (u, extra) => { const fresh = !PICSEEN.has(u); PICSEEN.add(u); return '<img src="' + esc(u) + '" alt=""' + (fresh ? ' class="fresh"' : "") + (extra || "") + ">"; };
	const PIECE = window.HSMarks.PIECE;
	const piece = (g) => '<svg viewBox="0 0 64 64">' + (PIECE[g] || PIECE[6]) + "</svg>";
	const SIL = {
		m: '<svg class="sil" viewBox="0 0 200 220" preserveAspectRatio="xMidYMax meet"><path d="M100 30c-24 0-40 19-40 44 0 17 8 32 20 40l-2 14c-34 6-58 24-66 52-3 10-4 26-4 40h184c0-14-1-30-4-40-8-28-32-46-66-52l-2-14c12-8 20-23 20-40 0-25-16-44-40-44z"/><path class="rim" d="M60 74c0-25 16-44 40-44s40 19 40 44"/></svg>',
		f: '<svg class="sil" viewBox="0 0 200 220" preserveAspectRatio="xMidYMax meet"><path d="M100 26c-28 0-46 22-46 50 0 22 4 42-6 60 10 4 22 2 30-2l-1 6c-32 7-54 24-62 50-3 10-3 22-3 30h176c0-8 0-20-3-30-8-26-30-43-62-50l-1-6c8 4 20 6 30 2-10-18-6-38-6-60 0-28-18-50-46-50z"/><path class="rim" d="M54 76c0-28 18-50 46-50s46 22 46 50"/></svg>',
	};
	const portrait = (p) => { const u = S.portraits && S.portraits[p.id]; return u ? '<img src="' + esc(u) + '" alt="">' : SIL[p.female ? "f" : "m"]; };
	// (a picture coming: the mark shimmers while it's drawn; none to come, no id, a still mark)
	const still = (id, cat) => { SHOWN.push(id); const u = S.pics && S.pics[id]; return u ? picImg(u) : mark(cat, S.cfg.pictures && !!id); };
	// the pictures on the page, top first: the game draws those ahead of the rest
	let SHOWN = [], lastWant = "";
	function wantShown() {
		const w = Array.from(new Set(SHOWN.filter((id) => id && !(S.pics && S.pics[id])))).join(",");
		if (w && w !== lastWant && IN_GAME) send("ui", { want: w });
		lastWant = w;
	}
	const COINS = '<svg class="coins" viewBox="0 0 92 70"><defs><linearGradient id="cg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#f8e2a2"/><stop offset="1" stop-color="#a87a2c"/></linearGradient></defs>' +
		[0, 1, 2, 3, 4].map((i) => '<ellipse cx="34" cy="' + (60 - i * 7) + '" rx="22" ry="7" fill="url(#cg)" stroke="#6b4f1e"/>').join("") +
		[0, 1, 2].map((i) => '<ellipse cx="68" cy="' + (62 - i * 7) + '" rx="18" ry="6" fill="url(#cg)" stroke="#6b4f1e"/>').join("") + "</svg>";
	const PURSE = '<svg viewBox="0 0 46 40"><path d="M10 14q-6 8-6 14 0 10 19 10t19-10q0-6-6-14z" fill="#5a3b22" stroke="#d3ab55" stroke-width="1.3"/><path d="M14 14q9-6 18 0" fill="none" stroke="#d3ab55" stroke-width="1.6"/><path d="M15 10q8 4 16 0l-2-6q-6 3-12 0z" fill="#6b4728" stroke="#d3ab55" stroke-width="1.2"/><circle cx="34" cy="30" r="7" fill="#e9c46e" stroke="#7a5a22"/></svg>';
	const LANTERN = '<svg class="lantern" viewBox="0 0 30 38"><path d="M11 3h8M15 1v2M8 8h14l-2-5h-10z" fill="none" stroke="#d3ab55" stroke-width="1.4"/><rect class="glass" x="8" y="8" width="14" height="22" rx="2"/><g class="flame"><path d="M15 12q4 5 0 10-4-5 0-10z" fill="#ffd27a"/><path d="M15 15q2 3 0 6-2-3 0-6z" fill="#fff4cc"/></g><rect x="8" y="8" width="14" height="22" rx="2" fill="none" stroke="#d3ab55" stroke-width="1.4"/><path d="M15 8v22M6 30h18v3H6z" fill="none" stroke="#d3ab55" stroke-width="1.2"/></svg>';
	const BRAND = '<svg viewBox="0 0 40 40"><path d="M6 14l3-8h22l3 8" fill="none" stroke="#d3ab55" stroke-width="1.6"/><path d="M6 14q3.5 4 7 0 3.5 4 7 0 3.5 4 7 0 3.5 4 7 0" fill="none" stroke="#d3ab55" stroke-width="1.6"/><path d="M8 17v17h24V17M17 34v-9h6v9" fill="none" stroke="#d3ab55" stroke-width="1.6"/><circle cx="27" cy="24" r="2" fill="#f4d991"/></svg>';
	// the kinds' signboards, for Buy a Shop: a bracket, two chains and a board with its emblem
	const EMBLEM = [
		'<path d="M-14 -4q-4 6-4 12 0 8 18 8t18-8q0-6-4-12zM-10 -4q10-6 20 0M-6 -10q6 4 12 0"/>',
		'<path d="M-4 -16h8v8q12 6 10 18-2 8-14 8t-14-8q-2-12 10-18zM-12 4h24"/>',
		'<circle cx="0" cy="4" r="11"/><circle cx="0" cy="4" r="6"/><path d="M-5 -12l5-6 5 6-5 7z"/>',
		'<path d="M-8 -16h16l9 8-5 5v21h-24v-21l-5-5zM-4 -16q4 6 8 0"/>',
		'<path d="M-18 -2h30q6 0 8 6h-14l-2 6h6v6h-22v-6h6l-2-6h-4z"/>',
		'<path d="M-12 -12h20v30h-20zM8 -6h6q4 0 4 4v8q0 4-4 4h-6M-12 -6h20"/>',
		'<path d="M0 18v-34M0 -12q-6-2-6-8M0 -12q6-2 6-8M0 -4q-6-2-6-8M0 -4q6-2 6-8M0 4q-6-2-6-8M0 4q6-2 6-8"/>',
		'<path d="M-18 2q10-14 26-6l10-6v20l-10-6q-16 8-26-2zM-10 0h.01"/>',
		'<path d="M0 -18v36M-16 -9l32 18M-16 9l32-18M-4 -14l4 4 4-4M-4 14l4-4 4 4"/>',
	];
	const emblem = (k) => '<svg viewBox="-24 -24 48 48">' + (EMBLEM[k] || EMBLEM[0]) + "</svg>";
	function signboard(k) {
		const em = '<g transform="translate(105 66)" fill="rgba(211,171,85,.16)" stroke="#d3ab55" stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round">' + EMBLEM[k] + "</g>";
		return '<svg viewBox="0 0 210 112"><path d="M26 8v100M26 14h120" stroke="#3c2a1c" stroke-width="6" stroke-linecap="round"/><path d="M30 14q20 18 40 0" fill="none" stroke="#8c6a2b" stroke-width="2"/><path d="M70 14v18M140 14v18" stroke="#8c6a2b" stroke-width="1.6" stroke-dasharray="3 2"/><rect x="58" y="32" width="94" height="68" rx="6" fill="#2b1c12" stroke="#8c6a2b" stroke-width="1.5"/><rect x="63" y="37" width="84" height="58" rx="3" fill="none" stroke="rgba(211,171,85,.25)"/>' + em + "</svg>";
	}

	// ------------------------------------------------------------ the spine
	function renderSpine() {
		let h = '<div class="brand">' + BRAND + '<div><div class="w">Hearthshop</div><div class="s">' + esc(t("The merchant's ledger")) + "</div></div></div>";
		h += '<div class="purse">' + PURSE + '<div><b class="num" data-tw="purse" data-to="' + S.gold + '">' + num(S.gold) + "</b><span>" + esc(t("gold you carry")) + "</span></div></div>";
		h += '<div class="tags"><div class="tagsec"><span>' + esc(t("Your shops")) + "</span><span>" + S.shops.length + "</span></div>";
		for (const s of S.shops) {
			const lampCls = s.packed ? "packed" : s.open ? "lit" : "";
			const sub = s.packed ? t("Packed away") : s.here ? t("You're here") : s.kindName;
			h += '<button class="tag' + (U.where === s.id ? " on" : "") + '" data-act="where" data-v="' + s.id + '" data-ml-sound="uijournaltabssd" data-hover="1"><div class="ic">' + emblem(s.kind) + '</div><div class="tx"><div class="n">' + esc(s.name) + '</div><div class="k">' + esc(sub) + "</div></div>";
			h += '<div style="display:flex;flex-direction:column;align-items:flex-end;gap:6px"><span class="lamp ' + lampCls + '"></span><span class="gold" data-tw="tag' + s.id + '" data-to="' + s.till + '">' + num(s.till) + "</span></div></button>";
		}
		h += '<button class="tag buy' + (U.where === "buy" ? " on" : "") + '" data-act="where" data-v="buy" data-ml-sound="uijournaltabssd" data-hover="1"><div class="ic">' + ico("plus") + '</div><div class="tx"><div class="n">' + esc(t("Buy a shop")) + '</div><div class="k">' + esc(t("A shop of your own")) + "</div></div></button></div>";
		h += '<div class="backs"><button class="tab2' + (U.where === "guide" ? " on" : "") + '" data-act="where" data-v="guide" data-ml-sound="uijournaltabssd">' + ico("guide") + esc(t("Guide")) + '</button><button class="tab2' + (U.where === "settings" ? " on" : "") + '" data-act="where" data-v="settings" data-ml-sound="uijournaltabssd">' + ico("settings") + esc(t("Settings")) + "</button></div>";
		h += '<div class="keys"><span><kbd>Q</kbd><kbd>E</kbd>' + esc(t("Shops")) + "</span><span><kbd>1</kbd>-<kbd>5</kbd>" + esc(t("Pages")) + "</span><span><kbd>Esc</kbd>" + esc(t("Close")) + "</span></div>";
		$("spine").innerHTML = h;
	}

	// ------------------------------------------------------------ the head
	function renderHead() {
		const s = shop();
		let h;
		if (s) {
			const name = U.editName ? '<input class="rename" id="nameIn" maxlength="40" value="' + esc(s.name) + '">' : '<h1 class="edit" data-act="editName" title="' + esc(t("Rename the shop")) + '">' + esc(s.name) + "</h1>";
			const hours = tf("Open {from} to {to}", { from: clock(s.hours[0]), to: clock(s.hours[1]) });
			h = '<div class="tt">' + name + '<div class="sub"><span>' + esc(s.kindName) + '</span><i class="dot"></i><span>' + esc(hours) + '</span><i class="dot"></i>' +
				(s.packed ? '<span class="shut">' + esc(t("Packed away")) + "</span>" : s.inHours ? '<span class="now">' + esc(t("Within its hours now")) + "</span>" : '<span class="shut">' + esc(t("Outside its hours: nobody comes")) + "</span>") + "</div></div>";
			if (!s.packed) h += '<button class="sign' + (s.open ? " open" : "") + swinging() + '" data-act="toggleOpen" data-ml-sound="' + (s.open ? "uiquestinactive" : "uiquestactive") + '">' + LANTERN + '<div><div class="w">' + esc(s.open ? t("Open") : t("Closed")) + '</div><div class="s">' + esc(s.open ? t("Click to close up") : s.needsHand ? t("Hire a hand to open") : t("Click to open up")) + "</div></div></button>";
		} else {
			const ttl = { buy: [t("Buy a shop"), tf("You carry {gold} gold. A shop is built outdoors, where you look.", { gold: num(S.gold) })], guide: [t("Guide"), t("How to run your shops, from the first one to a busy trade")], settings: [t("Settings"), t("Saved to Hearthshop.ini as you change them")] }[U.where];
			h = '<div class="tt"><h1>' + esc(ttl[0]) + '</h1><div class="sub"><span>' + esc(ttl[1]) + "</span></div></div>";
		}
		const hd = $("head");
		hd.classList.remove("swap");
		if (U.headWhere !== U.where) { void hd.offsetWidth; hd.classList.add("swap"); U.headWhere = U.where; }
		hd.innerHTML = h;
		if (U.editName) { const i = $("nameIn"); i.focus(); i.select(); escCapture(true); }
	}

	const LEAVES = [["overview", N("The counting table"), "overview"], ["goods", N("On the shelves"), "goods"], ["hand", N("Hired hand"), "hand"], ["furnish", N("Furnish"), "furnish"], ["shop", N("The shop"), "shop"]];
	function renderLeaves() {
		const s = shop();
		if (!s) { $("leaves").innerHTML = ""; $("leaves").style.display = "none"; INK = null; return; }
		$("leaves").style.display = "";
		$("leaves").innerHTML = LEAVES.map(([id, label, ic], i) => {
			let tail = "";
			if (id === "goods") tail = '<span class="cnt">' + s.items.reduce((a, x) => a + x.n, 0) + "</span>";
			if (id === "hand" && s.hires.some((x) => x.unpaid)) tail = '<span class="badge">!</span>';
			if (id === "overview" && s.log.some((x) => x.fresh)) tail = '<span class="badge">' + s.log.filter((x) => x.fresh).length + "</span>";
			return '<button class="leaf' + (U.leaf === id ? " on" : "") + '" data-act="leaf" data-v="' + id + '" data-ml-sound="uijournaltabssd">' + ico(ic) + esc(t(label)) + tail + "</button>";
		}).join("") + '<span class="ink" id="ink"></span>';
		moveInk();
	}

	// ------------------------------------------------------------ the pages
	function pageOverview(s) {
		if (s.packed) {
			return '<div class="bench">' + piece(5).replace("<svg", '<svg class="big" style="fill:rgba(211,171,85,.15);stroke:#d3ab55;stroke-width:1.2"') + '<div class="grow"><div class="t">' + esc(t("Packed away")) + '</div><div class="s">' + esc(t("Packed away: no trade and no rent until it's set up again. Everything in it is kept.")) + '</div></div><button class="btn gold" data-act="moveShop" data-ml-sound="uiquestactive">' + ico("move") + esc(t("Set it up here")) + "</button></div>" + accountSlip(s);
		}
		const a = appeal(s, s.markup);  // (the Gouging warning)
		let h = "";
		// unknown yet (under "Known in town"): only those flyers reached come, and a walk-in a day
		if (s.unknown) h += '<div class="alert soft" style="margin-bottom:18px">' + ico("warn") + '<div class="grow">' + esc(t("Nobody's heard of this shop yet. Hand out flyers: until it's known in town, only those who've heard of it come in.")) + '</div><button class="btn gold sm" data-act="printFlyers" data-v="10">' + esc(tf("Print 10 ({gold} gold)", { gold: 10 * (S.cfg.flyerPrice || 0) })) + "</button></div>";
		h += '<div class="tiles">';
		h += '<div class="tile till"><div class="l">' + ico("coin") + esc(t("The till")) + '</div><div class="v num" data-count="' + s.till + '" data-tw="till' + s.id + '">' + num(s.till) + '<small>' + esc(t("gold")) + '</small></div>' + COINS;
		h += '<div class="acts">' + (s.till > 0 ? '<button class="btn gold sm" data-act="collect" data-v="' + s.till + '">' + esc(t("Collect all")) + '</button><button class="btn sm" data-act="collectSome">' + esc(t("Collect")) + "</button>" : '<span class="note">' + esc(t("Nothing to collect yet")) + "</span>") + (S.gold > 0 ? '<button class="btn sm" data-act="putIn">' + esc(t("Put in")) + "</button>" : "") + "</div></div>";
		h += '<div class="tile"><div class="l">' + ico("clock") + esc(t("Today")) + '</div><div class="v num" data-count="' + s.goldToday + '" data-tw="today' + s.id + '">' + num(s.goldToday) + "<small>" + esc(t("gold")) + '</small></div><div class="s">' + esc(tf("{count} sold", { count: s.soldToday })) + "</div></div>";
		h += '<div class="tile"><div class="l">' + ico("people") + esc(t("Customers")) + '</div><div class="v num" data-count="' + s.visitors + '" data-tw="vis' + s.id + '">' + num(s.visitors) + '</div><div class="s">' + esc(s.here ? tf("{count} in the shop now", { count: s.inNow }) : tf("{count} sold in all, {gold} gold", { count: num(s.soldTotal), gold: num(s.goldTotal) })) + "</div></div>";
		const pips = Math.round(s.reputation / 10);
		h += '<div class="tile"><div class="l">' + ico("star") + esc(t("Reputation")) + '</div><div class="v" style="font-size:30px;line-height:1.15;white-space:normal">' + esc(repWord(s.reputation)) + '</div><div class="rep">' + Array.from({ length: 10 }, (_, i) => '<i style="--i:' + i + '" class="' + (i < pips ? "on" : "") + '"></i>').join("") + "</div></div>";
		h += "</div>";
		const warn = [];
		if (!s.items.length && !s.fromChest) warn.push([s.off.length ? t("Nothing this shop sells!") : t("Nothing! Nobody stops at bare shelves."), true]);
		if (!s.hasChest) warn.push([t("Place a Shop Chest (Furniture > Storage): your goods come from it, and other chests stay yours."), false]);
		const owedHand = s.hires.find((x) => x.owed > 0);
		if (owedHand) warn.push([tf("{name} is owed a day's pay: keep gold in the till", { name: owedHand.name }), true, '<button class="btn gold sm" data-ml-sound="itmgolddownsd" data-act="payHand" data-id="' + owedHand.id + '">' + esc(tf("Pay {gold} owed", { gold: owedHand.owed })) + "</button>"]);
		if (a <= 0.5) warn.push([t("Gouging: hardly anyone will buy"), true]);
		h += warn.map(([w, bad, btn]) => '<div class="alert' + (bad ? "" : " soft") + '" style="margin-bottom:12px">' + ico("warn") + '<div class="grow">' + esc(w) + "</div>" + (btn || "") + "</div>").join("");
		h += '<div class="grid g3"><div class="col">' + accountSlip(s) + '</div><div class="col">';
		h += ordersSheet(s);
		h += '<div class="sheet"><h2>' + esc(t("Best sellers")) + '<span class="aside">' + esc(tf("{gold} gold in all", { gold: num(s.goldTotal) })) + "</span></h2>";
		if (!s.best.length) h += '<div class="note">' + esc(t("Nothing sold yet.")) + "</div>";
		else { const top = s.best[0].n; h += '<div class="best">' + s.best.slice(0, 5).map((b, i) => '<div class="bestrow" data-act="inspect" data-id="' + b.id + '" data-name="' + esc(b.name) + '" data-cat="7"><div class="r">' + (i + 1) + '</div><div class="p">' + still(b.id, 7) + '</div><div><div class="nm">' + esc(b.name) + '</div><div class="bar" style="width:' + Math.round((b.n / top) * 100) + '%"></div></div><div class="x">×' + b.n + "</div></div>").join("") + "</div>"; }
		h += "</div>";
		h += "</div></div>";
		return h;
	}
	// what customers asked for: brought from your pack, by the day it's due
	function ordersSheet(s) {
		if (!s.orders || !s.orders.length) return "";
		const left = (o) => (o.hours >= 36 ? tf("{count} days left", { count: Math.round(o.hours / 24) }) : o.hours > 1 ? tf("{count} hours left", { count: o.hours }) : t("Due now"));
		let h = '<div class="sheet orders"><h2>' + esc(t("Orders")) + '<span class="aside">' + esc(t("from your pack")) + "</span></h2>";
		h += s.orders.map((o, i) => {
			const ok = o.have >= o.n, soon = o.hours <= 12;
			return '<div class="order" style="--i:' + i + '"><div class="p">' + still(o.item, 7) + '</div><div class="bd"><div class="nm">' + esc(o.n > 1 ? o.n + " × " + o.name : o.name) + '</div><div class="who">' + esc(tf("for {name}", { name: o.who })) + ' · <span class="' + (soon ? "soon" : "") + '">' + esc(left(o)) + '</span></div></div><div class="pay num">+' + num(o.gold) + "</div>" +
				'<div class="acts"><button class="btn sm ' + (ok ? "gold" : "off") + '" data-act="fillOrder" data-v="' + o.id + '" title="' + esc(ok ? "" : tf("You have {count}", { count: o.have })) + '">' + esc(ok ? t("Hand it over") : tf("{have} of {count}", { have: o.have, count: o.n })) + '</button><button class="btn sm ghost" data-act="dropOrder" data-v="' + o.id + '" title="' + esc(t("Turn it down")) + '">' + ico("x") + "</button></div></div>";
		}).join("");
		return h + "</div>";
	}
	function accountSlip(s) {
		let h = '<div class="slipwrap"><div class="slip"><h2>' + esc(t("The account")) + '<span class="aside">' + esc(t("newest first")) + '</span></h2><ul class="acct">';
		if (!s.log.length) h += '<li class="empty"><span>' + esc(t("Nothing written yet.")) + "</span></li>";
		s.log.forEach((e, i) => { h += '<li class="' + (e.fresh ? "fresh" : "") + (newLine(s, e) ? " new" : "") + '" style="--i:' + Math.min(i, 12) + '"><span class="w">' + esc(when(e)) + '</span><span class="t">' + esc(e.text) + '</span><span class="g ' + (e.gold < 0 ? "out" : e.gold > 0 ? "in" : "") + '">' + (e.gold ? (e.gold < 0 ? "-" : "+") + num(Math.abs(e.gold)) : "") + "</span></li>"; });
		h += "</ul>";
		const net = s.log.reduce((a, e) => a + e.gold, 0);
		h += '<div class="sum"><span>' + esc(t("In sum")) + "</span><span>" + esc(tf("{count} lines", { count: s.log.length })) + '</span><span class="g ' + (net < 0 ? "out" : "in") + '">' + (net < 0 ? "-" : "+") + num(Math.abs(net)) + "</span></div></div></div>";
		return h;
	}

	function pageGoods(s) {
		let h = '<div class="sheet" style="margin-bottom:20px"><div class="row" style="align-items:flex-start;gap:30px"><div class="grow"><h2 style="margin-bottom:6px">' + esc(t("What your customers came for")) + '</h2><div class="note">' + esc(tf("Deals in {goods}.", { goods: s.trade })) + '</div><div class="meter"><i data-w="' + Math.round(s.variety * 100) + '"></i></div><div class="note">' + esc(tf("{percent}% of what its customers look for is on the shelves", { percent: Math.round(s.variety * 100) })) + "</div></div>";
		h += '<div style="max-width:52%"><div class="cats"><button class="cat' + (U.cat < 0 ? " on" : "") + '" data-act="cat" data-v="-1">' + esc(t("All")) + " <b>" + s.items.reduce((a, x) => a + x.n, 0) + "</b></button>" + s.stock.map((c) => '<button class="cat' + (U.cat === c.cat ? " on" : "") + '" data-act="cat" data-v="' + c.cat + '"><svg viewBox="0 0 64 64">' + MARK[c.cat] + "</svg>" + esc(t(CATS[c.cat])) + " <b>" + c.n + "</b></button>").join("") + "</div></div></div></div>";
		if (s.off.length) h += '<div class="alert" style="margin-bottom:16px">' + ico("warn") + "<div>" + esc(tf("{things} on the shelves won't sell here. A {kind} only sells {goods}.", { things: s.off.map((o) => t(CATS[o.cat]) + " (" + o.n + ")").join(", "), kind: s.kindName, goods: s.trade })) + "</div></div>";
		const list = s.items.filter((x) => U.cat < 0 || x.cat === U.cat);
		if (!list.length) {
			h += '<div class="bench">' + piece(0).replace("<svg", '<svg class="big" style="fill:rgba(211,171,85,.15);stroke:#d3ab55;stroke-width:1.2"') + '<div class="grow"><div class="t">' + esc(t("Bare shelves")) + '</div><div class="s">' + esc(t("Put goods out from the workshop bar's Goods: on shelves, tables and in cases.")) + '</div></div><button class="btn gold" data-act="workshop" data-ml-sound="ok">' + esc(t("Open the workshop bar")) + "</button></div>";
			return h;
		}
		h += '<div class="items">' + list.map((x, i) => '<button class="item" data-act="inspect" data-id="' + x.id + '" data-name="' + esc(x.name) + '" data-cat="' + x.cat + '" data-hover="1" style="--i:' + Math.min(i, 20) + '"><span class="ct">×' + x.n + '</span><div class="pic">' + still(x.id, x.cat) + '</div><div class="nm">' + esc(x.name) + "</div></button>").join("") + "</div>";
		h += '<div class="note mt">' + esc(S.views ? t("Click a good to turn it in your hand.") : S.cfg.pictures ? t("Each good is drawn from its own model the first time it's shown. Click one for a closer look.") : t("Pictures are off (Settings): marks instead.")) + "</div>";
		return h;
	}

	// The tavern's bard: four to choose from (each their own voice, and the songs it has); one plays at a time
	function bardSheet(s) {
		if (!s.bards || !s.bards.length) return "";
		let h = '<div class="groupt" style="margin-top:28px">' + esc(t("The bard")) + "<span>" + esc(tf("{gold} gold a day it's open, from the till: they play and sing while you're in", { gold: s.bardWage })) + "</span></div>";
		h += '<div class="people">' + s.bards.map((b) => {
			const on = s.bard === b.i;
			const btn = on ? '<button class="btn sm danger hold" data-hold="letBardGo" title="' + esc(t("Hold to let them go")) + '"><i class="fill"></i><span>' + esc(t("Let go")) + "</span></button>" : '<button class="btn gold sm" data-act="hireBard" data-v="' + b.i + '" data-ml-sound="itmgolddownsd">' + esc(s.bard >= 0 ? t("Play here instead") : t("Hire")) + "</button>";
			return '<div class="person' + (on ? " on" : "") + '"><div class="ph">' + (b.id ? portrait(b) : SIL[b.female ? "f" : "m"]) + '</div><div class="bd"><div class="nm">' + esc(b.name) + '</div><div class="wg">' + esc(b.people + " \u00b7 " + (b.female ? t("Female") : t("Male"))) + (on ? " \u00b7 " + esc(t("Playing here")) : "") + "</div>" + btn + "</div></div>";
		}).join("") + "</div>";
		if (s.bardOwed > 0) h += '<div class="alert mt">' + ico("warn") + '<div class="grow">' + esc(tf("Pay overdue {days} days ({gold} gold): paid from the till as soon as there's enough. Over a week without pay and they leave.", { days: s.bardUnpaid, gold: s.bardOwed })) + "</div></div>";
		return h;
	}

	// The tavern's cook: four to choose from; one keeps the kitchen at a time, and sells you food and drink
	function cookSheet(s) {
		if (!s.cooks || !s.cooks.length) return "";
		let h = '<div class="groupt" style="margin-top:28px">' + esc(t("The cook")) + "<span>" + esc(tf("{gold} gold a day it's open, from the till: they keep the kitchen, and sell you food and drink", { gold: s.cookWage })) + "</span></div>";
		h += '<div class="people">' + s.cooks.map((c) => {
			const on = s.cook === c.i;
			const btn = on ? '<button class="btn sm danger hold" data-hold="letCookGo" title="' + esc(t("Hold to let them go")) + '"><i class="fill"></i><span>' + esc(t("Let go")) + "</span></button>" : '<button class="btn gold sm" data-act="hireCook" data-v="' + c.i + '" data-ml-sound="itmgolddownsd">' + esc(s.cook >= 0 ? t("Cook here instead") : t("Hire")) + "</button>";
			return '<div class="person' + (on ? " on" : "") + '"><div class="ph">' + (c.id ? portrait(c) : SIL[c.female ? "f" : "m"]) + '</div><div class="bd"><div class="nm">' + esc(c.name) + '</div><div class="wg">' + esc(c.people + " \u00b7 " + (c.female ? t("Female") : t("Male"))) + (on ? " \u00b7 " + esc(t("Cooking here")) : "") + "</div>" + btn + "</div></div>";
		}).join("") + "</div>";
		if (s.cookOwed > 0) h += '<div class="alert mt">' + ico("warn") + '<div class="grow">' + esc(tf("Pay overdue {days} days ({gold} gold): paid from the till as soon as there's enough. Over a week without pay and they leave.", { days: s.cookUnpaid, gold: s.cookOwed })) + "</div></div>";
		return h;
	}

	function pageHand(s) {
		return pageHandOnly(s) + bardSheet(s) + cookSheet(s);
	}
	function pageHandOnly(s) {
		let h = "";
		const hand = s.hires[0];
		if (hand) {
			h += '<div class="sheet"><div class="hand"><div class="frame"><div class="win">' + portrait(hand) + '</div><div class="plate"><b>' + esc(hand.name) + "</b><span>" + esc(t("Hired hand")) + "</span></div></div><div>";
			h += '<h2 style="font:600 34px/1.1 var(--display);margin:6px 0 14px">' + esc(tf("{name} keeps {shop}", { name: hand.name, shop: s.name })) + "</h2>";
			h += '<div class="facts"><div class="fact"><div class="l">' + esc(t("Wage")) + '</div><div class="v wage" data-act="editWage" data-id="' + hand.id + '" title="' + esc(t("Click to change")) + '">' + esc(tf("{gold} gold a day", { gold: hand.wage })) + ico("pen") + '</div></div><div class="fact"><div class="l">' + esc(t("Paid from")) + '</div><div class="v">' + esc(t("The till")) + '</div></div><div class="fact"><div class="l">' + esc(t("Pay")) + '</div><div class="v ' + (hand.owed > 0 ? "badtx" : "") + '">' + esc(hand.owed > 0 ? tf("Owed {gold}", { gold: hand.owed }) : t("Up to date")) + "</div></div></div>";
			h += '<ul class="duties">' + [t("Keeps the hours: opens up and shuts at night"), t("Serves while you're away: more trade"), t("Stands the Hired Counter while you're in"), t("Carries goods from storage to the shelves")].map((d) => "<li>" + ico("check") + esc(d) + "</li>").join("") + "</ul>";
			if (hand.owed > 0) h += '<div class="alert mt">' + ico("warn") + '<div class="grow">' + esc(tf("Pay overdue {days} days. Over a week without pay and they quit; keep gold in the till.", { days: hand.unpaid })) + '</div><button class="btn gold sm" data-ml-sound="itmgolddownsd" data-act="payHand" data-id="' + hand.id + '">' + esc(tf("Pay {gold} owed", { gold: hand.owed })) + "</button></div>";
			h += '<div class="row mt" style="margin-top:22px">' + (S.phantasm && S.cfg.pictures ? '<button class="btn sm ghost" data-act="retake" data-id="' + hand.id + '">' + ico("turn") + esc(t("A new portrait")) + "</button>" : "") + '<span class="grow"></span><button class="btn danger hold" data-hold="letGo" data-id="' + hand.id + '" title="' + esc(t("Hold to let them go")) + '"><i class="fill"></i><span>' + esc(t("Let go")) + "</span></button></div>";
			h += "</div></div></div>";
			const lately = s.log.filter((e) => e.text.indexOf(hand.name) >= 0).slice(0, 8);
			if (lately.length) h += '<div class="slipwrap" style="margin-top:20px"><div class="slip"><h2>' + esc(tf("{name} in the account", { name: hand.name })) + '</h2><ul class="acct">' + lately.map((e) => '<li><span class="w">' + esc(when(e)) + '</span><span class="t">' + esc(e.text) + '</span><span class="g ' + (e.gold < 0 ? "out" : e.gold > 0 ? "in" : "") + '">' + (e.gold ? (e.gold < 0 ? "-" : "+") + num(Math.abs(e.gold)) : "") + "</span></li>").join("") + "</ul></div></div>";
			return h;
		}
		h += '<div class="sheet"><h2>' + esc(t("Nobody yet")) + '</h2><div class="note" style="max-width:820px">' + esc(t("A hand keeps the hours, serves while you're away (more trade) and, while you're in, stands the Hired Counter and carries goods from storage (a chest, a barrel) to the shelves. Paid from the till for each day it's open.")) + "</div>";
		if (s.handWhy) h += '<div class="alert soft mt">' + ico("warn") + "<div>" + esc(s.handWhy) + "</div></div>";
		h += "</div>";
		if (!s.handWhy && !s.packed) {
			h += '<div class="groupt" style="margin-top:24px">' + esc(t("Near you")) + "<span>" + esc(t("Not guards, traders or anyone on a quest")) + "</span></div>";
			if (!s.candidates.length) h += '<div class="note">' + esc(t("Nobody near you to take on: hire someone where they are (not guards, not anyone with a trade of their own, not on a quest).")) + "</div>";
			else h += '<div class="people">' + s.candidates.map((c) => '<div class="person"><div class="ph">' + portrait(c) + '</div><div class="bd"><div class="nm">' + esc(c.name) + '</div><div class="wg">' + esc(tf("{gold} gold a day", { gold: c.wage })) + '</div><button class="btn gold sm" data-act="hire" data-id="' + c.id + '" data-ml-sound="itmgolddownsd">' + esc(t("Hire")) + "</button></div></div>").join("") + "</div>";
		}
		return h;
	}

	function pieceRow(p, s, cls) {
		const nm = p.custom ? esc(p.custom) + "<em>" + esc(p.name) + "</em>" : esc(p.name);
		const moveBtn = '<button class="btn sm' + (p.move ? "" : " off") + '" data-act="movePiece" data-id="' + p.id + '" title="' + esc(p.move ? t("Pick it up and put it somewhere else") : s.outside ? t("Go inside to move it") : t("Go outside, into the yard, to move it")) + '">' + ico("move") + esc(t("Move")) + "</button>";
		if (p.base) SHOWN.push(p.base);
		return '<div class="piece ' + (cls || "") + '"><div class="pi">' + (p.base && S.pics && S.pics[p.base] ? picImg(S.pics[p.base]) : piece(p.cat)) + '</div><div class="nm">' + nm + '</div><div class="m">' + (p.m != null ? esc(tf("{metres} m", { metres: p.m.toFixed(0) })) : "") + '</div><div class="bt"><button class="btn sm ghost" data-act="renamePiece" data-id="' + p.id + '">' + ico("pen") + "</button>" + moveBtn + '<button class="btn sm danger hold" data-hold="removePiece" data-id="' + p.id + '" title="' + esc(t("Hold to put it away")) + '"><i class="fill"></i><span>' + esc(t("Remove")) + "</span></button></div></div>";
	}
	let furnWhere = null; // the Furnish page's tab, Inside or Outside, once picked (for that shop)
	function pageFurnish(s) {
		if (!s.canFurnish) return '<div class="alert soft">' + ico("warn") + "<div>" + esc(s.why || t("Go to the shop (inside it, or in its yard outside) to furnish it.")) + "</div></div>";
		const key = (S.cfg.keys.find((k) => k.id === "workshopKey") || {}).name;
		let h = '<div class="bench" style="margin-bottom:20px"><svg class="big" viewBox="0 0 96 96"><rect x="10" y="58" width="76" height="26" rx="4" fill="#2b1c12" stroke="#8c6a2b"/>' + [0, 1, 2, 3].map((i) => '<rect x="' + (14 + i * 18) + '" y="' + (30 + (i === 1 ? -8 : 0)) + '" width="14" height="24" rx="2" fill="' + (i === 1 ? "rgba(211,171,85,.35)" : "rgba(211,171,85,.12)") + '" stroke="#d3ab55"/>').join("") + '</svg><div class="grow"><div class="t">' + esc(t("The workshop bar")) + '</div><div class="s">' + esc(key ? tf("Press {key} in your shop for cards along the bottom of the screen while you walk about: pick a piece, put it down where you look.", { key }) : t("The workshop bar: cards along the bottom of the screen while you walk about (give it a key in Controls).")) + '</div></div><button class="btn gold" data-act="workshop" data-ml-sound="ok">' + ico("hammer") + esc(t("Open the workshop bar")) + "</button></div>";
		if (s.blocked && !s.outside) h += '<div class="alert soft" style="margin-bottom:16px">' + ico("warn") + "<div>" + esc(t("Customers may not reach the counter or every shelf from the door: they'll look from where they can.")) + "</div></div>";
		// two tabs, Inside and Outside: the side you're on to start with, then whichever you pick
		const where = furnWhere && furnWhere.shop === s.id ? furnWhere.v : s.outside ? "out" : "in";
		const tabs = [["in", t("Inside"), s.furniture.length], ["out", t("Outside, in the yard"), s.yard.length]];
		h += '<div class="seg" style="margin-bottom:16px">' + tabs.map(([k, l, n]) => '<button class="' + (where === k ? "on" : "") + '" data-act="furnTab" data-v="' + k + '">' + esc(l) + " (" + n + ")</button>").join("") + "</div>";
		if (s.look) h += '<div class="sheet" style="margin-bottom:16px"><h2>' + esc(t("You were looking at")) + '</h2><div class="pieces">' + pieceRow(Object.assign({ m: null, move: true, custom: s.look.custom || "" }, s.look), s, "look") + "</div></div>";
		const [list, title, none] = where === "out" ? [s.yard, t("Outside, in the yard"), t("Nothing out here yet. Furniture, decor and lights can go anywhere inside the yard's edge.")] : [s.furniture, t("Inside"), s.outside ? t("Nothing inside yet.") : t("Nothing yet. Place a shelf and a counter to start.")];
		h += '<div class="sheet"><h2>' + esc(title) + '<span class="aside">' + esc(tf("{count} pieces, nearest first", { count: list.length })) + '</span></h2><div class="pieces">' + (list.length ? list.slice().sort((a, b) => a.m - b.m).map((p) => pieceRow(p, s)).join("") : '<div class="note">' + esc(none) + "</div>") + "</div></div>";
		return h;
	}

	function pageShop(s) {
		const a = appeal(s, s.markup), v = verdict(a);
		const p = (x, lo, hi) => ((x - lo) / (hi - lo)) * 100;
		let h = '<div class="grid g2"><div class="col"><div class="sheet"><h2>' + esc(t("Prices")) + "</h2>";
		h += '<div class="price"><div>' + priceScale(s) + '<input class="range" id="markup" type="range" min="50" max="300" step="1" value="' + Math.round(s.markup * 100) + '" style="--p:' + p(s.markup * 100, 50, 300) + '%"></div><div><div class="pctbig" id="pctbig">' + Math.round(s.markup * 100) + '<small>%</small></div><div class="verdict ' + v[1] + '" id="verdict">' + esc(v[0]) + "</div></div></div>";
		h += '<div class="row mt"><span class="note grow">' + esc(tf("Of each good's value. The town's fair price is {percent}%.", { percent: Math.round(s.fair * 100) })) + '</span><button class="btn sm" data-act="fair">' + esc(t("Fair price")) + "</button></div></div>";
		h += '<div class="sheet"><h2>' + esc(t("Customers at once")) + '</h2><div class="field"><div class="main"><div class="s">' + esc(t("How many people can be inside at the same time.")) + '</div></div><div class="stepper"><button data-act="atOnce" data-v="-1" data-ml-sound="uiselectoff">−</button><b>' + s.maxAtOnce + '</b><button data-act="atOnce" data-v="1" data-ml-sound="uiselecton">+</button></div></div><div class="note">' + esc(s.maxAtOnce === 0 ? t("Nobody comes in") : s.maxAtOnce === 1 ? t("1 at a time") : tf("{count} at a time", { count: s.maxAtOnce })) + "</div>" +
			(s.maxAtOnceRec && s.maxAtOnce > s.maxAtOnceRec ? '<div class="alert soft mt">' + ico("warn") + "<div>" + esc(tf("More than the {count} this shop takes well: customers may get in each other's way or stuck.", { count: s.maxAtOnceRec })) + "</div></div>" : "") + "</div>";
		// (this shop's own: serving them yourself, and orders)
		const shopSw = (key, act, title, sub) => '<div class="setting"><div class="main"><div class="t">' + esc(t(title)) + '</div><div class="s">' + esc(t(sub)) + '</div></div><div class="ctl"><button class="switch' + (s[key] ? " on" : "") + '" data-act="shopSw" data-key="' + key + '" data-call="' + act + '" aria-label="' + esc(t(title)) + '"></button></div></div>';
		h += '<div class="sheet"><h2>' + esc(t("At the counter")) + "</h2>" +
			shopSw("serveYourself", "SetServeYourself", "Serve them yourself", "With you here and no hand at work, customers wait at the counter for you to serve them.") +
			shopSw("takeOrders", "SetTakeOrders", "Take orders", "Now and then a customer asks for something you don't have out: bring it from your pack within a week for a good price.") + "</div>";
		if (s.ground.on) {
			const m = s.ground.reach / 70;
			h += '<div class="sheet"><h2>' + esc(t("Ground around it")) + '</h2><div class="field"><div class="main"><input class="range" id="ground" type="range" min="0" max="' + (s.ground.max / 70).toFixed(1) + '" step="0.1" value="' + m.toFixed(1) + '" style="--p:' + p(m, 0, s.ground.max / 70) + '%"></div><div class="v" id="groundv">' + esc(m < 0.05 ? t("Under it") : tf("{metres} m", { metres: m.toFixed(1) })) + '</div></div><div class="note">' + esc(t("Level with the door under the shop and 2.5 m all round it, then sloped back into the land by this far past its walls. Changes show the next time the area loads.")) + "</div></div>";
		}
		h += '</div><div class="col"><div class="sheet"><h2>' + esc(t("Name")) + '</h2><input class="namein" id="shopName" maxlength="40" value="' + esc(s.name) + '"><div class="note mt">' + esc(t("Shown in the ledger, on its doors and in the notes in the corner.")) + "</div></div>";
		h += '<div class="sheet"><h2>' + esc(t("Rent and trade")) + '</h2><div class="field"><div class="main"><div class="t">' + esc(t("Rent and taxes")) + '</div><div class="s">' + esc(t("Taken from the till for each day a shop was open (an hour's enough); short, and the shop's good name suffers. Shut all day: no rent, no wages.")) + '</div></div><div class="v">' + esc(tf("{gold} a day", { gold: s.upkeep })) + '</div></div><div class="field"><div class="main"><div class="t">' + esc(t("Deals in")) + '</div><div class="s">' + esc(s.trade) + "</div></div></div></div>";
		if (S.cfg.flyers !== false) h += flyersSheet(s);
		h += '<div class="sheet"><h2>' + esc(t("The building")) + '</h2><div class="note">' + esc(t("Move it now, or pick it up to set up somewhere else later. The room inside stays as you left it.")) + '</div><div class="row mt"><button class="btn" data-act="moveShop">' + ico("move") + esc(t("Move it")) + '</button><button class="btn danger hold" data-hold="pack" title="' + esc(t("Hold to pick it up")) + '"><i class="fill"></i><span>' + esc(t("Pick it up")) + "</span></button></div></div>";
		h += "</div></div>";
		return h;
	}
	// flyers: printed here, handed to people out in the land; where the word has gone, and what it brings
	function flyersSheet(s) {
		const price = S.cfg.flyerPrice || 0;
		s.flyers = s.flyers || 0; s.reach = s.reach || []; s.knownBy = s.knownBy || 0; s.word = s.word || 0;
		let h = '<div class="sheet flyers"><h2>' + esc(t("Flyers")) + '<span class="aside">' + esc(tf("{count} on you", { count: s.flyers })) + "</span></h2>";
		h += '<div class="note">' + esc(t("Talk to people round the land and choose \"Give a flyer\": anyone given one, and the people of the towns you hand them out in, may come in, however far. The word fades ten days after the last one there.")) + "</div>";
		h += '<div class="row mt" style="gap:8px;flex-wrap:wrap"><button class="btn sm gold" data-act="printFlyers" data-v="10">' + esc(tf("Print 10 ({gold} gold)", { gold: 10 * price })) + "</button></div>";
		if (s.word > 0 || s.knownBy > 0) h += '<div class="field mt"><div class="main"><div class="t">' + esc(tf("Trade +{percent}% from word of mouth", { percent: s.word })) + '</div><div class="s">' + esc(tf("{count} people have one", { count: s.knownBy })) + "</div></div></div>";
		if (s.reach.length) h += '<div class="reach">' + s.reach.map((r, i) => '<span class="place" style="--i:' + i + '"><b>' + esc(r.name) + "</b>" + esc(tf("{count} handed out", { count: r.given })) + " · " + esc(r.days === 1 ? t("1 day left") : tf("{count} days left", { count: r.days })) + "</span>").join("") + "</div>";
		return h + "</div>";
	}
	// the price on a scale: bargain to gouging, where fair is and where you are (in step with the slider under it)
	const scaleAt = (pct) => ((Math.max(50, Math.min(300, pct)) - 50) / 250) * 100;
	function priceScale(s) {
		const f = s.fair * 100;
		const zones = [[50, f * 0.72, "#6fbf86"], [f * 0.72, f * 1.02, "#d3ab55"], [f * 1.02, f * 1.32, "#e8a14f"], [f * 1.32, 300, "#d2604c"]];
		let g = '<div class="scale">';
		zones.forEach(([a, b, c]) => { const x0 = scaleAt(a), x1 = scaleAt(b); if (x1 > x0) g += '<i class="zone" style="left:' + x0 + "%;width:" + (x1 - x0) + "%;background:" + c + '"></i>'; });
		for (let p = 50; p <= 300; p += 50) g += '<span class="tick" style="left:' + scaleAt(p) + '%">' + p + "%</span>";
		g += '<span class="fairmark" style="left:' + scaleAt(f) + '%">' + esc(t("fair")) + '</span><i class="needle" id="needle" style="left:' + scaleAt(s.markup * 100) + '%"></i></div>';
		return g;
	}

	function pageBuy() {
		const card = (k) => {
			const poor = !k.taken && S.gold < k.price;
			const btn = k.taken ? '<button class="btn sm off">' + esc(t("Owned")) + "</button>" : '<button class="btn ' + (poor ? "off" : "gold") + ' sm" data-act="buy" data-v="' + k.kind + '" data-ml-sound="itmgolddownsd">' + esc(poor ? tf("You need {gold} gold", { gold: num(k.price) }) : t("Buy")) + "</button>";
			return '<div class="kind' + (k.taken ? " owned" : "") + (poor ? " poor" : "") + '"><div class="art" data-owned="' + esc(t("Owned")) + '">' + signboard(k.kind) + '</div><div class="bd"><div class="nm">' + esc(k.name) + '</div><div class="bl">' + esc(k.blurb) + '</div><div class="ft"><div class="grow"><div class="pr">' + esc(tf("{gold} gold", { gold: num(k.price) })) + '</div><div class="up">' + esc(tf("{gold} a day in rent and taxes", { gold: k.upkeep })) + "</div></div>" + btn + "</div></div></div>";
		};
		let h = '<div class="groupt">' + esc(t("Shops, with a room inside")) + "<span>" + esc(t("One of each kind")) + '</span></div><div class="kinds">' + S.kinds.map(card).join("") + "</div>";
		return h;
	}

	function pageControls() {
		const row = (k) => '<div class="keyrow"><div><div class="t">' + esc(k.label) + '</div><div class="s">' + esc(k.help) + '</div></div><button class="keycap' + (U.capture === k.id ? " wait" : k.code ? "" : " none") + '" data-act="bind" data-v="' + k.id + '" data-ml-sound="ok">' + esc(U.capture === k.id ? t("Press a key...") : k.code ? k.name : t("Unbound")) + '</button><button class="btn sm ghost' + (k.code ? "" : " off") + '" data-act="unbind" data-v="' + k.id + '" title="' + esc(t("Unbind")) + '">' + ico("x") + "</button></div>";
		const g = (n) => S.cfg.keys.filter((k) => k.group === n).map(row).join("");
		// a controller's buttons (fixed; Settings: Controller)
		const pad = S.cfg.pad ? '<div class="sheet"><h2>' + esc(t("With a controller")) + "</h2>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("D-pad")) + '</div><div class="s">' + esc(t("The workshop bar's arrows: left and right pick a card; up opens a group, takes the piece out and raises it; down goes back and lowers it.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("A")) + '</div><div class="s">' + esc(t("Pick up the piece you're aiming at, or put down the one in your hand.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("B")) + '</div><div class="s">' + esc(t("Back a step, or put back the piece in your hand.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("LB / RB")) + '</div><div class="s">' + esc(t("Turn the piece (hold to keep turning).")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("LT / RT")) + '</div><div class="s">' + esc(t("Bring it nearer or push it further.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("Y / right stick click")) + '</div><div class="s">' + esc(t("Flip it end over end / flip it on its side.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("X (held) / left stick click (held)")) + '</div><div class="s">' + esc(t("Free placement / turn a degree at a time.")) + "</div></div></div>" +
			'<div class="keyrow"><div><div class="t">' + esc(t("Back")) + '</div><div class="s">' + esc(t("Put away the piece you're aiming at (twice). Held a moment: shut the bar, or open this ledger.")) + "</div></div></div>" + "</div>" : "";
		return '<div class="setcols"><div class="sheet"><h2>' + esc(t("The ledger and placing things")) + "</h2>" + g(0) + '</div><div class="sheet"><h2>' + esc(t("The workshop bar")) + "</h2>" + g(1) + "</div>" + pad + "</div>";
	}

	// ------------------------------------------------------------ the guide: how the mod's run, chapter by chapter, with
	// your own keys in it (as bound); the last chapter is the keys themselves, to change
	// a key as bound now; unbound, what does it instead (a click, your activate key)
	function kb(id, unbound) {
		const k = S.cfg.keys.find((x) => x.id === id);
		return k && k.code ? "<kbd>" + esc(k.name) + "</kbd>" : esc(unbound);
	}
	function guideChapters() {
		const P = (x) => "<p>" + x + "</p>";
		const steps = (list) => '<ol class="gsteps">' + list.map((x) => "<li>" + x + "</li>").join("") + "</ol>";
		const tip = (x) => '<div class="gtip">' + ico("star") + "<span>" + x + "</span></div>";
		const go = (v, label) => '<button class="btn sm ghost" data-act="where" data-v="' + v + '">' + esc(label) + "</button>";
		return [
			{ ic: "plus", title: t("Your first shop"), body: () =>
				P(esc(t("A shop is a building of your own, put up outdoors wherever you like: in a town, by a road, out in the wilds."))) +
				steps([
					tf("Open this ledger ({key}, or F3 with Hearthhub) and choose {buy}.", { key: kb("ledgerKey", t("its key (unset: see Keys)")), buy: "<b>" + esc(t("Buy a shop")) + "</b>" }),
					esc(t("Pick what it sells: general goods, a tavern, a smithy, alchemy, jewelry or clothing. Each kind sells only its own goods.")),
					tf("The shop appears in front of you. Turn it with the mouse wheel, move it nearer or further with Shift + wheel, and put it down with {key}.", { key: kb("placeKey", t("a click")) }),
					esc(t("Walk in through its door: an empty room, yours to furnish.")),
				]) + tip(esc(t("Under a shop the ground is levelled with its door and blended into the land around it."))) + go("buy", t("Buy a shop")) },
			{ ic: "furnish", title: t("Furnishing"), body: () =>
				P(tf("In your shop, press {key} for the workshop bar.", { key: kb("workshopKey", t("its key (unset: see Keys)")) })) +
				steps([
					tf("{l} and {r} pick a group (shelves, tables, decor, lighting...); {o} opens it, and again takes the piece out.", { l: kb("barLeftKey", t("its key (unset: see Keys)")), r: kb("barRightKey", t("its key (unset: see Keys)")), o: kb("barOpenKey", t("its key (unset: see Keys)")) }),
					tf("It goes where you look. Turn it with the wheel or {l} {r}, raise or lower it with {u} {d}, and put it down with a click.", { l: kb("rotateLeftKey", t("its key (unset: see Keys)")), r: kb("rotateRightKey", t("its key (unset: see Keys)")), u: kb("raiseKey", t("its key (unset: see Keys)")), d: kb("lowerKey", t("its key (unset: see Keys)")) }),
					esc(t("Things that hang go on the wall you aim at, right where the crosshair is; chandeliers hang from the ceiling.")),
					tf("To move something, look at it and press {p}; to put it away, {x} twice (what's in it goes to your pack).", { p: kb("barPickUpKey", t("your activate key")), x: kb("barRemoveKey", t("its key (unset: see Keys)")) }),
				]) + P(esc(t("Every shop needs a main counter (Counters), a Shop Chest (Storage), and shelves or tables for the goods. A tavern needs only the main counter and the Shop Chest, and opens only with a hired hand. Outside, the yard around the shop can be furnished the same way."))) +
				(S.cfg.materials ? P(esc(t("Furniture costs materials to build, as in Hearthfire: sawn logs and nails for wood, iron ingots, quarried stone, clay, glass, linen and leather, hinges, locks and iron fittings, more for bigger pieces. The bar shows what the picked piece needs and what you have; it comes from your pack as you put it down, and goes back to your pack when you put it away. Moving a piece is free, and so are natural things and small clutter. Turn it off in Settings."))) : "") +
				tip(tf("Hold {key} for free placement: no snapping, and goods go just where you aim.", { key: kb("freeKey", t("its key (unset: see Keys)")) })) },
			{ ic: "goods", title: t("Stocking the shelves"), body: () =>
				steps([
					esc(t("Open the workshop bar's Goods: what you carry that this shop can sell.")),
					esc(t("Put them out on shelves, tables and in cases, as you would furniture. Customers buy what they can see.")),
					esc(t("Keep spare stock in the Shop Chest: a hired hand carries it out to the empty places.")),
				]) + P(esc(t("The shop's On the shelves page shows what its customers come for, and how much of it you have out."))) +
				tip(esc(t("Bare shelves turn people away: nobody stops at an empty shop."))) },
			{ ic: "people", title: t("Opening up"), body: () =>
				P(esc(t("Open it from its page. Customers come in while it's open, by day; a hired hand opens up in the morning and shuts up at night for you."))) +
				steps([
					esc(t("They browse the shelves, pick things up, and queue at the main counter to pay.")),
					tf("With {serve} ticked (the shop's page) and no hand at work, talk to them at the main counter to ring it up. Quick service earns a tip.", { serve: "<b>" + esc(t("Serve them yourself")) + "</b>" }),
					esc(t("Untick it and they pay on their own: nothing for you to do.")),
					esc(t("Their gold goes in the shop's till.")),
				]) + P(esc(t("A new shop is unknown: until word gets round, only people you've handed a flyer to (and the odd passer-by) come in. Good sales at fair prices build its reputation."))) +
				tip(esc(t("Settings, Who comes in: everyone, only women, or only men. It decides who you can hire too."))) },
			{ ic: "star", title: t("Flyers"), body: () =>
				steps([
					esc(t("On a shop's page, print flyers (10 at a time).")),
					esc(t("Anywhere in Skyrim, talk to people and choose \"Give a flyer\", then which shop.")),
					esc(t("Your Speech decides how many are interested. Those who are may come, and the word spreads in the town where you handed it out.")),
				]) + P(esc(t("The word fades ten days after the last flyer in a town, so keep handing them out where you want customers from."))) },
			{ ic: "hand", title: t("Hiring a hand"), body: () =>
				P(esc(t("A hired hand keeps the shop for you: opens up in the morning and shuts at night, serves while you're away (more trade) and, while you're in, stands the Hired Counter and fills the shelves from storage. A tavern can't open without one: they pour."))) +
				steps([
					tf("Put a {counter} in the shop (the workshop bar's Counters), with room behind it to stand: that's where they work.", { counter: "<b>" + esc(t("Hired Counter")) + "</b>" }),
					esc(t("Go where the person you want is (in town, at an inn) and open the ledger near them: they need to be close by, or in the same room.")),
					tf("On the shop's {page} page, under {near}, pick someone and click {hire}. They'll be at the shop when you get there.", { page: "<b>" + esc(t("Hired hand")) + "</b>", near: "<b>" + esc(t("Near you")) + "</b>", hire: "<b>" + esc(t("Hire")) + "</b>" }),
					esc(t("Their wage starts at 100 gold a day: click it on the same page to change it (100 to 500).")),
				]) + P(esc(t("Wages come out of the till for each day the shop was open. If it's short, the pay is owed; over a week without pay and they quit."))) +
				tip(esc(t("Guards, people on a quest, your followers, others' bodyguards and anyone with a trade of their own (shopkeepers, innkeepers, blacksmiths, stewards, Jarls) won't take the work, and Settings, Who comes in, decides between men and women. One hand to a shop; to let them go, hold the button on their page."))) },
			{ ic: "people", title: t("The bard"), body: () =>
				P(esc(t("A tavern can have a bard: they play and sing while you're in, and the place feels alive."))) +
				steps([
					tf("On the tavern's {page} page, under {bard}, pick one of the four and click {hire}. You can do it from anywhere.", { page: "<b>" + esc(t("Hired hand")) + "</b>", bard: "<b>" + esc(t("The bard")) + "</b>", hire: "<b>" + esc(t("Hire")) + "</b>" }),
					esc(t("The first day's pay is taken as you hire them; after that, 100 gold for each day the tavern was open, from the till.")),
					esc(t("Short in the till, the pay is owed; over a week without pay and they leave.")),
				]) +
				P(esc(t("A tavern can have a cook too, on the same page under The cook (60 gold a day). They keep to the kitchen by its fire: put a cooking spit or pot there and they'll use it."))) +
				tip(esc(t("Talk to the cook, or to the tavern's hired hand, as you would an innkeeper: \"What have you got for sale?\" for food and drink (what you pay goes in the till), and the rumors going round."))) },
			{ ic: "coin", title: t("Money"), body: () =>
				steps([
					esc(t("Each shop's sales go in its own till. Collect it on the shop's Counting Table page.")),
					esc(t("Rent and taxes, 50 gold a day, are taken from the till for each day the shop was open, even for an hour. Short, and the shop's good name suffers.")),
					esc(t("Set your prices on the shop's page: cheaper brings crowds, dearer brings profit.")),
				]) + P(esc(t("Your shops trade while you're away, too: you'll find their takings waiting."))) +
				tip(esc(t("Shut all day, a shop owes nothing: no rent and taxes, no wages for its hand or bard. Packed away, the same, and everything in it is kept."))) },
			{ ic: "controls", title: t("Keys"), body: () => '<p class="note">' + esc(t("Every key Hearthshop uses: click one, then press the new key.")) + "</p>" + pageControls() },
		];
	}
	function pageGuide() {
		const ch = guideChapters(), at = Math.min(U.guide || 0, ch.length - 1), c = ch[at];
		let h = '<div class="guide"><div class="sheet chaps">' + ch.map((x, i) => '<button class="chap' + (i === at ? " on" : "") + '" data-act="guideTo" data-v="' + i + '" data-ml-sound="uimenufocus"><span class="no">' + (i + 1) + "</span>" + ico(x.ic) + "<span>" + esc(x.title) + "</span></button>").join("") + "</div>";
		h += '<div class="sheet gpage"><h2>' + esc(c.title) + '<span class="aside">' + esc(tf("{n} of {count}", { n: at + 1, count: ch.length })) + "</span></h2>" + c.body();
		h += '<div class="gnav">' + (at > 0 ? '<button class="btn sm ghost" data-act="guideTo" data-v="' + (at - 1) + '">' + esc(t("Back")) + "</button>" : "<span></span>") + (at < ch.length - 1 ? '<button class="btn sm gold" data-act="guideTo" data-v="' + (at + 1) + '">' + esc(tf("Next: {chapter}", { chapter: ch[at + 1].title })) + "</button>" : "") + "</div></div></div>";
		return h;
	}

	function pageSettings() {
		const C = S.cfg;
		const sw = (key, title, sub) => '<div class="setting"><div class="main"><div class="t">' + esc(t(title)) + '</div><div class="s">' + esc(t(sub)) + '</div></div><div class="ctl"><button class="switch' + (C[key] ? " on" : "") + '" data-act="cfg" data-key="' + key + '" aria-label="' + esc(t(title)) + '"></button></div></div>';
		const sl = (key, title, sub, lo, hi, step, fmt) => '<div class="setting"><div class="main"><div class="t">' + esc(t(title)) + '</div><div class="s">' + esc(t(sub)) + '</div></div><div class="ctl"><input class="range" type="range" data-cfg="' + key + '" data-fmt="' + fmt + '" min="' + lo + '" max="' + hi + '" step="' + step + '" value="' + C[key] + '" style="--p:' + ((C[key] - lo) / (hi - lo)) * 100 + '%"><span class="val">' + fmtVal(fmt, C[key]) + "</span></div></div>";
		const pick = (key, title, sub, labels) => '<div class="setting"><div class="main"><div class="t">' + esc(t(title)) + '</div><div class="s">' + esc(t(sub)) + '</div></div><div class="ctl"><div class="seg">' + labels.map((l, i) => '<button class="' + (C[key] === i ? "on" : "") + '" data-act="cfgPick" data-key="' + key + '" data-v="' + i + '">' + esc(t(l)) + "</button>").join("") + "</div></div></div>";
		const who = pick("customerSex", N("Who comes in"), N("Everyone, only women, or only men (the trade while you're away is the same)."), [N("Everyone"), N("Women"), N("Men")]);
		let h = '<div class="setcols"><div class="col"><div class="sheet"><h2>' + esc(t("Customers")) + "</h2>" +
			sl("arrivalScale", N("How often they come"), N("On top of the shop's own trade: its kind, reputation, prices and stock."), 0, 5, 0.05, "x") +
			sl("browseSeconds", N("Time at each shelf"), N("How long a customer looks before deciding."), 1, 30, 1, "s") +
			sw("chatter", N("Chatter"), N("Customers and your hand talk, in their own voices and the game's own lines.")) +
			sw("serveYourself", N("Serve them yourself"), N("For new shops (each shop has its own, on its Business page): with no hand at work, customers wait at the counter for you. Talk to them to ring it up. Quick service earns a tip.")) +
			sw("flyers", N("Flyers"), N("Print flyers on a shop's page and give them to people round the land (talk to them): customers come from where they went.")) +
			sw("orders", N("Orders"), N("For new shops (each shop has its own, on its Business page): now and then someone asks for something you don't have out. Bring it from your pack within a week for a good price.")) +
			sl("searchRadius", N("Town radius"), N("How far from the shop's door people are taken from."), 1000, 200000, 1000, "n") +
			sw("allowEssential", N("Essential people shop too"), N("Anyone on a quest never does.")) +
			who + "</div>";
		h += '<div class="sheet"><h2>' + esc(t("Trade")) + "</h2>" + sl("sellScale", N("Gold from each sale"), N("x the price each sale makes."), 0.25, 10, 0.05, "x") +
			pick("shopPrice", N("What shops cost"), N("To buy: the usual price, twice it, or three times."), [N("×1"), N("×2"), N("×3")]) +
			sw("upkeep", N("Daily rent and taxes"), N("Taken from the till for each day a shop was open (an hour's enough); short, and the shop's good name suffers. Shut all day: no rent, no wages.")) +
			sw("toasts", N("A note for every sale"), N("\"Ysolda bought 2 Sweetrolls (6 gold)\" in the corner while you're there.")) + "</div></div>";
		h += '<div class="col"><div class="sheet"><h2>' + esc(t("Placing things")) + "</h2>" +
			sl("rotateStep", N("Turn step"), N("Each click of the mouse wheel or the turn keys."), 5, 90, 1, "deg") +
			sl("placeDistance", N("Furniture distance"), N("How far in front of you a piece appears."), 100, 800, 10, "n") +
			sl("buildDistance", N("Shop distance"), N("How far in front of you a shop appears (700 is 10 m)."), 300, 3000, 50, "n") +
			sw("snap", N("Snap furniture to a grid"), N("8 units and 15 degrees, so pieces line up.")) +
			sw("pad", N("Controller"), N("A controller works the workshop bar and placing things (its buttons: Guide > Keys). Back held a moment opens this ledger; a tap of it is still the game's Wait.")) +
			sw("materials", N("Furniture costs materials"), N("Furniture costs materials to build, as Hearthfire's does: sawn logs and nails, iron, stone, clay, glass, linen and leather, hinges and locks. From your pack; given back when a piece is put away. Natural things and small clutter are free.")) +
			sl("yardSize", N("Yard size"), N("How far out from a shop's middle you can furnish outside (900 is 12.5 m)."), 600, 5000, 50, "n") +
			sw("showYard", N("Show the yard's edge"), N("While you furnish outside: a line on the ground round it.")) +
			(C.groundOk ? sw("shapeGround", N("Shape the ground to shops"), N("Under a shop the ground is level with its door, and blends into the land around it.")) : '<div class="setting"><div class="main"><div class="t">' + esc(t("Shape the ground to shops")) + '</div><div class="s warn">' + esc(t("Off: this game version's ground loading wasn't recognised (see Hearthshop.log).")) + "</div></div></div>") +
			sw("settleNow", N("Settle the ground right away"), N("After placing, moving or packing a shop: two short loading screens and it's done.")) + "</div>";
		h += '<div class="sheet"><h2>' + esc(t("The ledger")) + "</h2>" + sw("webLedger", N("This ledger"), N("Off: the classic ledger, as before (it opens next time).")) +
			pick("webStyle", N("Look"), N("The merchant's ledger: brass and walnut. Dear Diary: near-black pages in a bronze frame, warm text, dark-red accents. The workshop bar follows."), [N("Merchant's ledger"), N("Dear Diary")]) +
			sl("uiScale", N("Ledger size"), N("This ledger, bigger or smaller."), 0.7, 1.3, 0.05, "pct") +
			sl("barScale", N("Workshop bar size"), N("The bar along the bottom while you build, bigger or smaller."), 0.7, 1.3, 0.05, "pct") +
			sw("motion", N("Animations"), N("Pages slide in, figures roll, coins fly to your purse. Off: everything shows at once.")) +
			sw("pictures", N("Pictures of things and people"), S.phantasm ? N("Your goods and furniture drawn from their own models, and portraits of your hands, by Phantasm.") : N("Your goods and furniture drawn from their own models. With Phantasm installed: finer pictures, portraits of your hands, and goods you can turn in your hand.")) +
			sw("logCustomers", N("Log customers"), N("Every customer's comings and goings in Hearthshop.log, for reporting problems.")) + "</div></div></div>";
		return h;
	}
	function fmtVal(f, v) { v = +v; return f === "pct" ? tf("{percent}%", { percent: Math.round(v * 100) }) : f === "x" ? "×" + v.toFixed(2) : f === "s" ? tf("{seconds} s", { seconds: v.toFixed(0) }) : f === "deg" ? tf("{degrees}°", { degrees: v.toFixed(0) }) : num(v); }

	// ------------------------------------------------------------ render
	function render(part) {
		if (!S) return;
		if (part !== "page") { renderSpine(); renderHead(); renderLeaves(); }
		const s = shop();
		const pg = $("page");
		const top = pg.scrollTop;
		SHOWN = [];
		let h;
		if (s) h = { overview: pageOverview, goods: pageGoods, hand: pageHand, furnish: pageFurnish, shop: pageShop }[U.leaf](s);
		else h = U.where === "buy" ? pageBuy() : U.where === "guide" ? pageGuide() : pageSettings();
		// (drawn again as the game sends news: nothing comes in again then; a new page comes in from the side it's on)
		pg.classList.remove("enter");
		if (part !== "keep") {
			pg.style.setProperty("--dx", (U.dir || 0) * 40 + "px");
			pg.style.setProperty("--dy", U.dir ? "0px" : "12px");
			void pg.offsetWidth;
			pg.classList.add("enter");
		}
		U.dir = 0;
		pg.innerHTML = "<div>" + h + "</div>";
		if (part === "keep") pg.scrollTop = top;
		requestAnimationFrame(() => document.querySelectorAll(".meter i[data-w]").forEach((m) => (m.style.width = m.dataset.w + "%")));
		if (s && U.leaf === "overview" && U.seenShop !== s.id) { U.seenShop = s.id; for (const k of ["till", "today", "vis"]) NUMS[k + s.id] = 0; }
		tweenNums();
		markLines();
		renderModal();
		renderInspect();
		wantShown();
	}
	// ------------------------------------------------------------ motion
	const calm = () => !!(S && S.cfg && S.cfg.motion === false);
	// Settings > Look: 1 Dear Diary (body.dd, the end of ledger.css), 0 the merchant's ledger. Its lettering is wider or
	// narrower than the other's: the leaf's underline measured again once the font is in
	function look() {
		const dd = !!(S && S.cfg && S.cfg.webStyle === 1);
		if (document.body.classList.contains("dd") === dd) return;
		document.body.classList.toggle("dd", dd);
		if (document.fonts && document.fonts.ready) document.fonts.ready.then(() => requestAnimationFrame(() => { INK = null; moveInk(); }));
	}
	// figures that change roll to their new value (gold up glows, down dims); kept by name, so a redraw mid-roll
	// carries on with the new element
	const NUMS = {}, TWEENS = {};
	let tweening = false;
	function tweenNums() {
		document.querySelectorAll("[data-tw]").forEach((el) => {
			const k = el.dataset.tw, to = +(el.dataset.to !== undefined ? el.dataset.to : el.dataset.count) || 0;
			const from = TWEENS[k] ? TWEENS[k].now : NUMS[k];
			NUMS[k] = to;
			if (from === undefined || from === to || calm()) { if (calm()) delete TWEENS[k]; return; }
			if (!TWEENS[k] || TWEENS[k].to !== to) TWEENS[k] = { from, to, now: from, t0: performance.now(), dur: Math.min(1100, 450 + Math.abs(to - from) * 2) };
		});
		stepTweens(performance.now());
		if (!tweening && Object.keys(TWEENS).length) { tweening = true; requestAnimationFrame(loop); }
	}
	function stepTweens(now) {
		for (const k of Object.keys(TWEENS)) {
			const w = TWEENS[k], u = Math.min(1, (now - w.t0) / w.dur), e = 1 - Math.pow(1 - u, 3);
			w.now = Math.round(w.from + (w.to - w.from) * e);
			const el = document.querySelector('[data-tw="' + k + '"]');
			if (el) {
				const f = el.firstChild;
				if (f && f.nodeType === 3) f.nodeValue = num(w.now);
				el.classList.toggle("up", u < 1 && w.to > w.from && w.from !== 0);
				el.classList.toggle("down", u < 1 && w.to < w.from);
			}
			if (u >= 1) delete TWEENS[k];
		}
	}
	function loop(now) {
		stepTweens(now);
		if (Object.keys(TWEENS).length) requestAnimationFrame(loop); else tweening = false;
	}
	// the account: lines not seen before are written in
	const LOGSEEN = new Set(), LOGKNOWN = new Set();
	const lineKey = (s, e) => s.id + "|" + e.ago + "|" + e.hour + "|" + e.gold + "|" + e.text;
	const newLine = (s, e) => LOGKNOWN.has(s.id) && !LOGSEEN.has(lineKey(s, e));
	function markLines() {
		for (const s of S.shops) { for (const e of s.log) LOGSEEN.add(lineKey(s, e)); LOGKNOWN.add(s.id); }
	}
	// the Open sign: its lantern swings as it's turned (carried on across a redraw)
	const swinging = () => { const d = performance.now() - (U.swingAt || -1e9); return d < 1200 ? ' swing" style="--sw:-' + Math.round(d) + 'ms' : ""; };
	// the leaves' brass underline slides to the one you're on
	let INK = null;
	function moveInk() {
		const ink = $("ink"), on = $("leaves").querySelector(".leaf.on");
		if (!ink || !on) return;
		const x = on.offsetLeft + 14, w = on.offsetWidth - 28;
		if (INK && !calm()) {
			ink.style.transition = "none";
			ink.style.transform = "translateX(" + INK.x + "px)";
			ink.style.width = INK.w + "px";
			void ink.offsetWidth;
			ink.style.transition = "";
		}
		ink.style.transform = "translateX(" + x + "px)";
		ink.style.width = w + "px";
		INK = { x, w };
	}
	// gold collected: coins fly from the till into your purse, and it bumps as they land
	function flyCoins(a, b, n) {
		if (!a || !b || calm()) return;
		const ra = a.getBoundingClientRect(), rb = b.getBoundingClientRect(), k = scaleK(), sz = 20 * k;
		let fx = $("fx");
		if (!fx) { fx = document.createElement("div"); fx.id = "fx"; document.body.appendChild(fx); }
		let landed = 0;
		for (let i = 0; i < n; i++) {
			const c = document.createElement("i");
			c.className = "flycoin";
			c.style.width = c.style.height = sz + "px";
			fx.appendChild(c);
			const sx = ra.left + ra.width * (0.25 + Math.random() * 0.5), sy = ra.top + ra.height * (0.2 + Math.random() * 0.5);
			const ex = rb.left + rb.width / 2, ey = rb.top + rb.height / 2;
			const cx = (sx + ex) / 2 + (Math.random() - 0.5) * 160 * k, cy = Math.min(sy, ey) - (90 + Math.random() * 110) * k;
			const t0 = performance.now() + i * 55, dur = 620 + Math.random() * 220, spin = (Math.random() < 0.5 ? -1 : 1) * (360 + Math.random() * 360);
			c.style.opacity = "0";
			const step = (now) => {
				const u = (now - t0) / dur;
				if (u < 0) { requestAnimationFrame(step); return; }
				if (u >= 1) { c.remove(); if (++landed % 3 === 1 || landed === n) bump(); return; }
				const e = u < 0.5 ? 2 * u * u : 1 - Math.pow(-2 * u + 2, 2) / 2, m = 1 - e;
				const x = m * m * sx + 2 * m * e * cx + e * e * ex - sz / 2, y = m * m * sy + 2 * m * e * cy + e * e * ey - sz / 2;
				c.style.transform = "translate(" + x + "px," + y + "px) rotate(" + spin * u + "deg) scale(" + (1.1 - 0.5 * e) + ")";
				c.style.opacity = u < 0.08 ? String(u / 0.08) : "1";
				requestAnimationFrame(step);
			};
			requestAnimationFrame(step);
		}
	}
	function bump() {
		const p = document.querySelector(".purse");
		if (!p) return;
		p.classList.remove("bump");
		void p.offsetWidth;
		p.classList.add("bump");
	}
	function goTo(where, leaf) {
		if (where === U.where && (!leaf || leaf === U.leaf)) return;
		const li = (l) => LEAVES.findIndex((x) => x[0] === l);
		U.dir = where === U.where && leaf ? Math.sign(li(leaf) - li(U.leaf)) : 0;
		U.where = where; if (leaf) U.leaf = leaf; U.cat = -1; U.editName = false; U.capture = null;
		remember();
		render();
		$("page").scrollTop = 0;
	}

	// ------------------------------------------------------------ inspect: an item turned in the hand
	function renderInspect() {
		const el = $("inspect");
		const I = U.inspect;
		if (!I) { el.className = ""; el.innerHTML = ""; return; }
		el.className = "on";
		const live = I.url ? '<img src="' + esc(I.url) + '" alt="" draggable="false">' : S.pics && S.pics[I.id] ? '<img src="' + esc(S.pics[I.id]) + '" alt="" style="object-fit:contain">' : mark(I.cat);
		el.innerHTML = '<div class="turn"><div class="view" id="turnView">' + live + '<div class="hint">' + esc(I.url ? t("Drag to turn it; the wheel brings it closer") : S.views ? t("Bringing it out...") : t("Turning goods in your hand needs Phantasm")) + '</div></div><div class="bd"><div class="grow"><div class="nm">' + esc(I.name) + '</div><div class="s">' + esc(t(CATS[I.cat] || "")) + '</div></div>' + pickButtons(I) + "</div></div>";
	}
	// off the shelves into your pack: one, or all of them (on the shelves page, while you're in the shop)
	function pickButtons(I) {
		const s = shop(), x = s && I.pick ? s.items.find((y) => y.id === I.id) : null;
		if (!x) return '<button class="btn" data-act="inspectClose">' + esc(t("Close")) + "</button>";
		if (!s.here) return '<span class="note">' + esc(t("Go to the shop to take things off its shelves.")) + '</span><button class="btn ghost" data-act="inspectClose">' + esc(t("Close")) + "</button>";
		return (x.n > 1 ? '<button class="btn" data-act="pickUp" data-v="' + x.n + '">' + esc(tf("Pick up all {count}", { count: x.n })) + "</button>" : "") + '<button class="btn gold" data-act="pickUp" data-v="1">' + esc(t("Pick up")) + "</button>";
	}
	// the game's own sound for taking up that kind of thing (a potion's clink for potions only)
	function upSound(cat) {
		return ["itmgenericweaponupsd", "itmgenericarmorupsd", "itmgenericclothingupsd", "itmgenericupsd", "itmpotionupsd", "itmpotionupsd", "itmgenericingredientupsd", "itmgenericupsd", "itmgenericupsd", "itmgenericbookupsd", "itmgenericbookupsd", "itmgenericupsd", "itmgenericupsd", "itmgenericupsd", "itmgenericbookupsd", "itmgenericupsd", "itmgenericclothingupsd"][cat] || "itmgenericupsd";
	}
	function openInspect(id, name, cat) {
		U.inspect = { id, name, cat, url: "" };
		escCapture(true);
		sound("ok");
		if (S.views) send("ui", { view: "open", id, w: 560, h: 420 });
		renderInspect();
	}
	function closeInspect() {
		if (!U.inspect) return;
		if (S.views) send("ui", { view: "close" });
		U.inspect = null;
		renderInspect();
		escCapture(!!(U.modal || U.editName));
	}

	// ------------------------------------------------------------ modal (a name, an amount)
	function renderModal() {
		const M = U.modal, el = $("modal");
		if (!M) { el.className = ""; el.innerHTML = ""; return; }
		el.className = "on";
		let field = "";
		if (M.kind === "text") field = '<input class="namein" id="modalIn" maxlength="46" value="' + esc(M.value) + '">';
		if (M.kind === "number") field = '<div class="row numpick"><button class="btn sm ghost" data-act="modalStep" data-v="-' + M.step + '">\u2212</button><input class="namein num" id="modalIn" type="number" min="' + M.min + '" max="' + M.max + '" step="' + M.step + '" value="' + M.value + '"><button class="btn sm ghost" data-act="modalStep" data-v="' + M.step + '">+</button></div><div class="note" style="text-align:center;margin-top:6px">' + esc(tf("{lo} to {hi}", { lo: num(M.min), hi: num(M.max) })) + "</div>";
		if (M.kind === "amount") field = '<div class="row"><input class="range grow" id="modalIn" type="range" min="0" max="' + M.max + '" step="1" value="' + M.value + '" style="--p:100%"><div class="pctbig" style="min-width:150px;font-size:44px" id="modalV">' + num(M.value) + "</div></div>";
		el.innerHTML = '<div class="dlg"><h3>' + esc(M.title) + "</h3>" + (M.text ? "<p>" + esc(M.text) + "</p>" : "") + field + '<div class="acts"><button class="btn ghost" data-act="modalNo" data-ml-sound="cancel">' + esc(t("Cancel")) + '</button><button class="btn gold" data-act="modalOk">' + esc(M.ok) + "</button></div></div>";
		const i = $("modalIn");
		if (i && (M.kind === "text" || M.kind === "number")) { i.focus(); i.select(); }
		escCapture(true);
	}
	function modal(m) { U.modal = m; renderModal(); }

	// ------------------------------------------------------------ toasts
	function toast(msg, kind) {
		const el = document.createElement("div");
		el.className = "toast" + (kind === "gold" ? " gold" : "");
		const ic = kind === "gold" ? COINS.replace('class="coins"', 'style="width:26px;height:22px"') : '<svg viewBox="0 0 24 24" style="stroke:' + (kind === "warn" ? "var(--warn)" : "var(--good)") + ';fill:none;stroke-width:2">' + (kind === "warn" ? ICON.warn : ICON.check) + "</svg>";
		el.innerHTML = ic + "<span>" + esc(msg) + "</span>";
		// just under the Open sign, right-aligned with it (the stage is scaled: its own units)
		const box = $("toasts"), sign = document.querySelector(".head .sign"), stage = $("stage");
		if (sign && stage) {
			const sr = sign.getBoundingClientRect(), st = stage.getBoundingClientRect(), k = st.width / (stage.offsetWidth || st.width) || 1;
			box.style.top = Math.round((sr.bottom - st.top) / k + 14) + "px";
			box.style.right = Math.round((st.right - sr.right) / k) + "px";
		} else { box.style.top = ""; box.style.right = ""; }
		box.appendChild(el);
		setTimeout(() => el.remove(), 3200);
	}

	// ------------------------------------------------------------ input
	const H = {
		close: () => send("ui", { close: 1 }),
		where: (el) => { const v = el.dataset.v; goTo(isNaN(+v) ? v : +v); },
		guideTo: (el) => { U.guide = +el.dataset.v; render("page"); },
		leaf: (el) => goTo(U.where, el.dataset.v),
		cat: (el) => { U.cat = +el.dataset.v; sound("uimenufocus"); render("page"); },
		toggleOpen: () => { const s = shop(); if (!s.open && s.needsHand) { toast(tf("{shop} needs a hired hand to open: a tavern has someone to pour", { shop: s.name }), "warn"); goTo(U.where, "hand"); return; } s.open = !s.open; U.swingAt = performance.now(); act("SetOpen", { v: s.open ? 1 : 0 }); toast(s.open ? tf("{shop} is open", { shop: s.name }) : tf("{shop} is closed", { shop: s.name })); render("keep"); },
		collect: (el) => { const s = shop(), g = +el.dataset.v; flyCoins(document.querySelector(".tile.till .coins"), document.querySelector(".purse svg"), Math.min(14, 5 + Math.round(Math.log10(g + 1) * 3))); act("Collect", { v: g }); sound("itmgoldupsd"); toast(tf("{gold} gold collected", { gold: num(g) }), "gold"); S.gold += g; s.till -= g; render("keep"); },
		putIn: () => { const s = shop(); modal({ kind: "amount", title: t("Put gold in the till"), text: t("From your purse: for the rent and wages when trade is slow. What's owed is paid from it as soon as there's enough."), max: S.gold, value: Math.min(S.gold, 100), ok: t("Put in"), run: (v) => { if (v > 0) { act("PutIn", { v }); sound("itmgolddownsd"); toast(tf("{gold} gold put in the till", { gold: num(v) }), "gold"); S.gold -= v; s.till += v; render("keep"); } } }); },
		collectSome: () => { const s = shop(); modal({ kind: "amount", title: t("Take from the till"), text: t("Leave some to pay the rent and your hand from."), max: s.till, value: s.till, ok: t("Collect"), run: (v) => { if (v > 0) H.collect({ dataset: { v } }); } }); },
		editName: () => { U.editName = true; renderHead(); },
		inspect: (el) => { openInspect(+el.dataset.id, el.dataset.name, +el.dataset.cat); U.inspect.pick = el.classList.contains("item"); renderInspect(); },
		pickUp: (el) => {
			const s = shop(), I = U.inspect, x = s && I ? s.items.find((y) => y.id === I.id) : null;
			if (!x) return;
			const n = Math.min(+el.dataset.v, x.n);
			act("PickUp", { id: x.id, v: n }); sound(upSound(U.inspect.cat));
			toast(n > 1 ? tf("Picked up {count} {name}", { count: n, name: x.name }) : tf("Picked up {name}", { name: x.name }));
			x.n -= n; if (x.n <= 0) s.items = s.items.filter((y) => y !== x);
			closeInspect(); render("keep");
		},
		inspectClose: () => { sound("cancel"); closeInspect(); },
		printFlyers: (el) => {
			const s = shop(), n = Math.min(+el.dataset.v, 50 - s.flyers), cost = n * (S.cfg.flyerPrice || 0);
			if (n <= 0) { toast(tf("You have {count} already: hand some out first", { count: s.flyers }), "warn"); sound("cancel"); return; }
			if (cost > S.gold) { toast(tf("Printing {count} costs {gold} gold", { count: n, gold: cost }), "warn"); sound("cancel"); return; }
			act("PrintFlyers", { v: n }); sound("itmbookpageturnforwardsd"); S.gold -= cost; s.flyers += n;
			toast(tf("{count} flyers printed", { count: n })); render("keep");
		},
		fillOrder: (el) => {
			const s = shop(), o = s.orders.find((x) => x.id === +el.dataset.v);
			if (!o || o.have < o.n) { sound("cancel"); return; }
			act("FillOrder", { v: o.id }); sound("itmgoldupsd");
			toast(tf("{name}'s order: {gold} gold in the till", { name: o.who, gold: num(o.gold) }), "gold");
			s.orders = s.orders.filter((x) => x !== o); s.till += o.gold; s.goldToday += o.gold; render("keep");
		},
		dropOrder: (el) => { const s = shop(); act("DropOrder", { v: +el.dataset.v }); sound("uiselectoff"); s.orders = s.orders.filter((x) => x.id !== +el.dataset.v); render("keep"); },
		hire: (el) => { act("Hire", { id: +el.dataset.id }); const s = shop(); const c = s.candidates.find((x) => x.id === +el.dataset.id); if (c) toast(tf("{name} works for {shop} now ({gold} gold a day)", { name: c.name, shop: s.name, gold: c.wage }), "gold"); },
		retake: (el) => { send("ui", { retake: +el.dataset.id }); toast(t("A new portrait when they're near you")); },
		workshop: () => act("OpenWorkshop"),
		movePiece: (el) => act("MovePiece", { id: +el.dataset.id }),
		renamePiece: (el) => { const s = shop(); const p = [s.look].concat(s.furniture, s.yard).find((x) => x && x.id === +el.dataset.id); modal({ kind: "text", title: t("Name this piece"), text: t("Empty gives it back its own."), value: p ? p.custom || p.name : "", ok: t("Save"), run: (v) => { act("RenamePiece", { id: +el.dataset.id, t: v }); s.furniture.concat(s.yard, s.look ? [s.look] : []).forEach((x) => { if (x.id === +el.dataset.id) x.custom = v; }); render("keep"); } }); },
		moveShop: () => act("MoveShop"),
		fair: () => { const s = shop(); s.markup = s.fair; act("SetMarkup", { v: Math.round(s.fair * 100) }); sound("uiselecton"); render("keep"); },
		shopSw: (el) => { const s = shop(); const k = el.dataset.key; s[k] = !s[k]; act(el.dataset.call, { v: s[k] ? 1 : 0 }); render("keep"); },
		atOnce: (el) => { const s = shop(); const v = Math.max(0, Math.min(s.maxAtOnceCap || 12, s.maxAtOnce + +el.dataset.v)); if (v === s.maxAtOnce) return; s.maxAtOnce = v; act("SetAtOnce", { v }); render("keep"); },
		buy: (el) => { act("Buy", { v: +el.dataset.v }); },
		bind: (el) => { U.capture = U.capture === el.dataset.v ? null : el.dataset.v; escCapture(!!U.capture); render("keep"); },
		unbind: (el) => { const k = S.cfg.keys.find((x) => x.id === el.dataset.v); k.code = 0; k.name = ""; send("ui", { key: k.id, v: 0 }); sound("uiselectoff"); render("keep"); },
		cfg: (el) => { const k = el.dataset.key; S.cfg[k] = !S.cfg[k]; sound(S.cfg[k] ? "uiselecton" : "uiselectoff"); send("ui", { cfg: k, v: S.cfg[k] ? 1 : 0 }); render("keep"); },
		furnTab: (el) => { furnWhere = { shop: (shop() || {}).id, v: el.dataset.v }; sound("uimenufocus"); render("keep"); },
		cfgPick: (el) => { const k = el.dataset.key; S.cfg[k] = +el.dataset.v; sound("uimenufocus"); send("ui", { cfg: k, v: S.cfg[k] }); look(); render("keep"); },
		modalOk: () => { const M = U.modal; const i = $("modalIn"); U.modal = null; renderModal(); escCapture(!!(U.inspect || U.editName)); if (M && M.run) M.run(M.kind === "amount" ? +i.value : M.kind === "number" ? Math.max(M.min, Math.min(M.max, Math.round((+i.value || M.value) / M.step) * M.step)) : i ? i.value.trim() : ""); },
		modalStep: (el) => { const M = U.modal, i = $("modalIn"); if (!M || !i) return; i.value = Math.max(M.min, Math.min(M.max, (+i.value || M.value) + +el.dataset.v)); sound("uimenufocus"); },
		// a hand's day's pay: the amount clicked, typed or stepped, 100 to 500
		editWage: (el) => { const s = shop(); const h = s.hires.find((x) => x.id === +el.dataset.id); if (!h) return; modal({ kind: "number", title: tf("{name}'s wage", { name: h.name }), text: t("Gold a day, paid from the till."), min: h.wageMin, max: h.wageMax, step: 10, value: h.wage, ok: t("Set"), run: (v) => { h.wage = v; act("SetWage", { id: h.id, v }); sound("itmgolddownsd"); render("keep"); } }); },
		modalNo: () => { U.modal = null; renderModal(); escCapture(!!(U.inspect || U.editName)); },
		// (clicks, these: they'd been put with the held buttons' (HOLD), where a click never finds them)
		payHand: (el) => { act("PayHand", { id: +el.dataset.id }); },
		hireBard: (el) => { act("HireBard", { v: +el.dataset.v }); },
		hireCook: (el) => { act("HireCook", { v: +el.dataset.v }); },
	};
	const HOLD = {
		letBardGo: () => { const s = shop(); const b = s.bards && s.bards.find((x) => x.i === s.bard); act("LetBardGo"); if (b) toast(tf("Let {name} go", { name: b.name })); },
		letCookGo: () => { const s = shop(); const c = s.cooks && s.cooks.find((x) => x.i === s.cook); act("LetCookGo"); if (c) toast(tf("Let {name} go", { name: c.name })); },
		letGo: (el) => { const s = shop(); const h = s.hires[0]; act("LetGo", { id: +el.dataset.id }); toast(tf("Let {name} go", { name: h ? h.name : "" })); },
		removePiece: (el) => { const s = shop(); act("RemovePiece", { id: +el.dataset.id }); s.furniture = s.furniture.filter((x) => x.id !== +el.dataset.id); s.yard = s.yard.filter((x) => x.id !== +el.dataset.id); if (s.look && s.look.id === +el.dataset.id) s.look = null; toast(t("Put away: what was in it is in your pack")); },
		pack: () => { const s = shop(); act("Pack"); toast(tf("{shop} is packed away. Set it up again from the ledger.", { shop: s.name })); },
	};
	const HOLD_SOUND = { letGo: "itmnoteclose", letBardGo: "itmnoteclose", letCookGo: "itmnoteclose", removePiece: "itmclothingdownsd", pack: "itmbookclosesd" };

	// hover sounds, played here and not by Magelight's data-ml-sound-hover: the page is drawn again as the game sends
	// it (and after every click), which put a new element under a still mouse, and Magelight played the hover sound
	// again for it, a second sound on each click. Once per thing hovered, known by what it does, not by the element
	let hoverKey = null;
	document.addEventListener("mouseover", (e) => {
		const el = e.target.closest && e.target.closest("[data-hover]");
		const key = el ? (el.dataset.act || "") + ":" + (el.dataset.v || el.dataset.id || "") : null;
		if (key && key !== hoverKey) sound("focus");
		hoverKey = key;
	});
	document.addEventListener("click", (e) => {
		if (U.editName && !e.target.closest(".rename")) commitName();
		const el = e.target.closest("[data-act]");
		if (!el) { if (e.target.id === "inspect") closeInspect(); if (e.target.id === "modal") H.modalNo(); return; }
		const f = H[el.dataset.act];
		if (f) { e.preventDefault(); f(el, e); }
	});
	// (capture: before anything else hears of it, and let go of wherever it's let go)
	document.addEventListener("mousedown", () => { U.pressing = true; U.pressAt = Date.now(); }, true);
	window.addEventListener("mouseup", () => {
		U.pressing = false;
		if (U.drawAfter) { U.drawAfter = false; setTimeout(() => { if (!U.pressing && S) render("keep"); }, 0); }  // (after the click's own)
	}, true);
	let holdT = null, holdEl = null;
	document.addEventListener("mousedown", (e) => {
		const el = e.target.closest("[data-hold]");
		if (!el) return;
		holdEl = el; el.classList.add("holding"); sound("uimenufocus");
		holdT = setTimeout(() => { el.classList.remove("holding"); sound(HOLD_SOUND[el.dataset.hold] || "ok"); HOLD[el.dataset.hold](el); holdEl = null; render("keep"); }, 1100);
	});
	document.addEventListener("mouseup", () => { if (holdEl) { holdEl.classList.remove("holding"); clearTimeout(holdT); holdEl = null; } });

	// sliders: shown as they move, sent when let go
	document.addEventListener("input", (e) => {
		const el = e.target;
		if (!el.classList.contains("range")) return;
		const lo = +el.min, hi = +el.max, v = +el.value;
		el.style.setProperty("--p", ((v - lo) / (hi - lo)) * 100 + "%");
		const s = shop();
		if (el.id === "markup") {
			const a = appeal(s, v / 100), vd = verdict(a);
			$("pctbig").innerHTML = v + "<small>%</small>";
			$("verdict").className = "verdict " + vd[1]; $("verdict").textContent = vd[0];
			$("needle").style.left = scaleAt(v) + "%";
		} else if (el.id === "ground") $("groundv").textContent = v < 0.05 ? t("Under it") : tf("{metres} m", { metres: v.toFixed(1) });
		else if (el.id === "modalIn") $("modalV").textContent = num(v);
		else if (el.dataset.cfg) el.nextElementSibling.textContent = fmtVal(el.dataset.fmt, v);
	});
	document.addEventListener("change", (e) => {
		const el = e.target, s = shop(), v = +el.value;
		if (el.id === "markup") { s.markup = v / 100; act("SetMarkup", { v }); sound("uimenufocus"); }
		else if (el.id === "ground") { s.ground.reach = v * 70; act("SetGround", { v: Math.round(v * 70) }); }
		else if (el.dataset && el.dataset.cfg) { S.cfg[el.dataset.cfg] = v; send("ui", { cfg: el.dataset.cfg, v }); if (el.dataset.cfg === "uiScale") fit(); }
		else if (el.id === "shopName") { const n = el.value.trim(); if (!n) { el.value = s.name; toast(t("A shop needs a name"), "warn"); return; } if (n !== s.name) { act("Rename", { t: n }); s.name = n; sound("itmnotepageturn"); toast(t("Renamed")); render("keep"); } }
	});
	function commitName() {
		const i = $("nameIn"), s = shop();
		U.editName = false;
		escCapture(!!(U.modal || U.inspect));
		if (i && s) { const v = i.value.trim(); if (v && v !== s.name) { act("Rename", { t: v }); s.name = v; sound("itmnotepageturn"); toast(t("Renamed")); } }
		render("keep");
	}
	// a live view turned by dragging
	let drag = null;
	document.addEventListener("mousedown", (e) => { if (e.target.closest("#turnView") && U.inspect && U.inspect.url) drag = { x: e.clientX, y: e.clientY }; });
	document.addEventListener("mousemove", (e) => { if (!drag) return; const k = scaleK(); send("ui", { orbit: 1, dx: (e.clientX - drag.x) / k * 0.6, dy: (e.clientY - drag.y) / k }); drag = { x: e.clientX, y: e.clientY }; });
	document.addEventListener("mouseup", () => { drag = null; });
	document.addEventListener("wheel", (e) => { if (e.target.closest("#turnView") && U.inspect && U.inspect.url) { send("ui", { zoom: e.deltaY }); e.preventDefault(); } }, { passive: false });

	// DirectInput scan codes (KeyboardEvent.code) for binding keys
	const DIK = { Escape: 1, Digit1: 2, Digit2: 3, Digit3: 4, Digit4: 5, Digit5: 6, Digit6: 7, Digit7: 8, Digit8: 9, Digit9: 10, Digit0: 11, Minus: 12, Equal: 13, Backspace: 14, Tab: 15, KeyQ: 16, KeyW: 17, KeyE: 18, KeyR: 19, KeyT: 20, KeyY: 21, KeyU: 22, KeyI: 23, KeyO: 24, KeyP: 25, BracketLeft: 26, BracketRight: 27, Enter: 28, ControlLeft: 29, KeyA: 30, KeyS: 31, KeyD: 32, KeyF: 33, KeyG: 34, KeyH: 35, KeyJ: 36, KeyK: 37, KeyL: 38, Semicolon: 39, Quote: 40, Backquote: 41, ShiftLeft: 42, Backslash: 43, KeyZ: 44, KeyX: 45, KeyC: 46, KeyV: 47, KeyB: 48, KeyN: 49, KeyM: 50, Comma: 51, Period: 52, Slash: 53, ShiftRight: 54, NumpadMultiply: 55, AltLeft: 56, Space: 57, CapsLock: 58, F1: 59, F2: 60, F3: 61, F4: 62, F5: 63, F6: 64, F7: 65, F8: 66, F9: 67, F10: 68, NumLock: 69, ScrollLock: 70, Numpad7: 71, Numpad8: 72, Numpad9: 73, NumpadSubtract: 74, Numpad4: 75, Numpad5: 76, Numpad6: 77, NumpadAdd: 78, Numpad1: 79, Numpad2: 80, Numpad3: 81, Numpad0: 82, NumpadDecimal: 83, F11: 87, F12: 88, NumpadEnter: 156, ControlRight: 157, NumpadDivide: 181, AltRight: 184, Home: 199, ArrowUp: 200, PageUp: 201, ArrowLeft: 203, ArrowRight: 205, End: 207, ArrowDown: 208, PageDown: 209, Insert: 210, Delete: 211 };
	const keyName = (e) => e.key.length === 1 ? e.key.toUpperCase() : e.code.replace(/^Key|^Digit/, "").replace(/^Arrow/, "").replace(/(Left|Right)$/, " $1").replace(/^Numpad/, "Num ");

	document.addEventListener("keydown", (e) => {
		if (U.capture) {
			e.preventDefault();
			const k = S.cfg.keys.find((x) => x.id === U.capture);
			U.capture = null; escCapture(!!(U.modal || U.inspect));
			if (e.code !== "Escape" && DIK[e.code] && k) { k.code = DIK[e.code]; k.name = keyName(e); send("ui", { key: k.id, v: k.code, name: k.name }); sound("ok"); toast(tf("{action}: {key}", { action: k.label, key: k.name })); }
			render("keep");
			return;
		}
		if (e.target.type === "range" && /^Arrow/.test(e.key)) return;
		const inField = /INPUT|TEXTAREA/.test(e.target.tagName) && e.target.type !== "range";
		if (e.key === "Escape") {
			if (U.modal) H.modalNo(); else if (U.inspect) closeInspect(); else if (U.editName) { U.editName = false; escCapture(false); renderHead(); } else return;
			e.preventDefault(); return;
		}
		if (e.key === "Enter") { if (U.editName) { commitName(); return; } if (U.modal) { H.modalOk(); return; } if (inField) { e.target.blur(); return; } }
		if (inField || U.modal) return;
		// (the ledger's key closes it: only a press since it opened. The press that opened it, still down, or come in late
		// with the page's focus (after trading with someone, each time), had shut it again the moment it opened)
		if (IN_GAME && !e.repeat && S) { const lk = S.cfg.keys.find((x) => x.id === "ledgerKey"); if (lk && lk.code && DIK[e.code] === lk.code) { if (U.keyArmed || Date.now() - (U.openedAt || 0) > 600) send("ui", { close: 1 }); return; } }
		if (e.code === "KeyQ" || e.code === "KeyE") {
			const order = S.shops.map((s) => s.id).concat(["buy", "guide", "settings"]);
			const i = Math.max(0, order.indexOf(U.where));
			goTo(order[(i + (e.code === "KeyE" ? 1 : order.length - 1)) % order.length]); sound("uijournaltabssd"); return;
		}
		if (/^Digit[1-5]$/.test(e.code) && shop()) { goTo(U.where, LEAVES[+e.code.slice(5) - 1][0]); sound("uijournaltabssd"); return; }
		if (/^Arrow/.test(e.key)) {
			const cards = Array.from(document.querySelectorAll(".item, .kind .btn.gold, .person .btn"));
			if (!cards.length) return;
			let i = cards.indexOf(document.activeElement);
			if (i < 0) { cards[0].focus(); e.preventDefault(); return; }
			const cols = Math.max(1, Math.round(cards[0].parentElement.clientWidth / (cards[0].offsetWidth + 14)));
			i += { ArrowRight: 1, ArrowLeft: -1, ArrowDown: cols, ArrowUp: -cols }[e.key];
			if (cards[i]) { cards[i].focus(); cards[i].scrollIntoView({ block: "nearest" }); sound("uimenufocus"); }
			e.preventDefault();
		}
	});

	// ------------------------------------------------------------ scale to the window
	// (the Interface size setting: the book drawn bigger or smaller, laid out on a stage that much smaller or bigger,
	// so it still fills the same part of the screen)
	function uiSize() { const u = S && S.cfg ? +S.cfg.uiScale || 1 : 1; return Math.min(1.3, Math.max(0.7, u)); }
	function scaleK() { return Math.min(window.innerWidth / 1920, window.innerHeight / 1080) * uiSize(); }
	let fitted = 0;
	function fit() {
		const u = uiSize(), k = scaleK(), st = $("stage");
		fitted = u;
		document.body.classList.toggle("big", u > 1.1);  // (a narrower stage: the till's coin stack would sit on its buttons)
		st.style.setProperty("--k", k);
		st.style.width = 1920 / u + "px";
		st.style.height = 1080 / u + "px";
		st.style.left = Math.max(0, (window.innerWidth - (1920 / u) * k) / 2) + "px";
		st.style.top = Math.max(0, (window.innerHeight - (1080 / u) * k) / 2) + "px";
		const cv = $("motes"); cv.width = window.innerWidth; cv.height = window.innerHeight;
	}
	window.addEventListener("resize", fit);

	// ------------------------------------------------------------ dust in the lamplight
	const MOTES = [];
	for (let i = 0; i < 38; i++) MOTES.push({ x: Math.random(), y: Math.random(), vx: (Math.random() - 0.5) * 0.00008, vy: -0.00002 - Math.random() * 0.00005, r: 0.5 + Math.random() * 1.4, ph: Math.random() * 6.3, a: 0.15 + Math.random() * 0.35 });
	let motT = 0;
	function motes(ts) {
		requestAnimationFrame(motes);
		if (!U.open || document.hidden) return;
		const cv = $("motes"), x = cv.getContext("2d"), W = cv.width, Hh = cv.height, dt = Math.min(50, ts - (motT || ts));
		motT = ts;
		x.clearRect(0, 0, W, Hh);
		for (const p of MOTES) {
			p.x += p.vx * dt; p.y += p.vy * dt; p.ph += dt * 0.001;
			if (p.y < -0.02) { p.y = 1.02; p.x = Math.random(); }
			if (p.x < -0.02) p.x = 1.02; if (p.x > 1.02) p.x = -0.02;
			const light = Math.max(0, 1 - Math.hypot(p.x - 0.7, p.y - 0.05) * 1.1);
			const al = p.a * (0.35 + light) * (0.7 + 0.3 * Math.sin(p.ph));
			x.fillStyle = "rgba(255,214,150," + al.toFixed(3) + ")";
			x.beginPath(); x.arc(p.x * W, p.y * Hh, p.r, 0, 6.3); x.fill();
		}
	}

	// ------------------------------------------------------------ from the plugin
	window.hsState = function (json) {
		let n;
		try { n = typeof json === "string" ? JSON.parse(json) : json; } catch (e) { console.error("hsState: " + e); return; }
		const first = !S;
		S = n;
		document.body.classList.toggle("calm", calm());
		look();
		if (uiSize() !== fitted) fit();
		if (S.focus && S.focus.shop) { U.where = S.focus.shop; if (S.focus.leaf) U.leaf = S.focus.leaf; S.focus = null; }
		if (typeof U.where === "number" && !shop()) U.where = S.shops.length ? S.shops[0].id : "buy";
		if (U.where == null) U.where = S.shops.length ? S.shops[0].id : "buy";
		if (U.editName || U.capture || U.modal || (document.activeElement && /INPUT/.test(document.activeElement.tagName) && document.activeElement.type !== "range")) { renderSpine(); return; }
		// A press under way: the page isn't drawn again under it (a click is down and up on the same button: the button
		// drawn anew between, and the click was lost). Drawn once it's let go
		if (!first && U.pressing && Date.now() - U.pressAt < 2000) { U.drawAfter = true; return; }  // (a let-go never heard: not held up for ever)
		render(first ? undefined : "keep");
	};
	window.hsLang = function (json) { try { LANG = JSON.parse(json) || {}; } catch (e) { LANG = {}; } if (S) render("keep"); };
	window.hsOpen = function (on) {
		U.open = on === "1" || on === 1 || on === true;
		U.openedAt = Date.now(); U.keyArmed = false;
		document.body.classList.toggle("open", U.open);
		if (U.open) { fit(); if (S) render(); }
		else { U.modal = null; U.capture = null; U.editName = false; if (U.inspect) closeInspect(); escCapture(false); }
	};
	window.hsView = function (json) { let v; try { v = JSON.parse(json); } catch (e) { return; } if (U.inspect && v.id === U.inspect.id) { U.inspect.url = v.url || ""; renderInspect(); } };
	window.hsToast = function (json) { let v; try { v = JSON.parse(json); } catch (e) { v = { text: json }; } toast(v.text, v.kind); if (v.sound) sound(v.sound); };

	fit();
	requestAnimationFrame(motes);
	// (the ledger's key let go since it opened: a press of it now is to close it)
	window.addEventListener("keyup", (e) => { if (!S || !IN_GAME) return; const lk = S.cfg.keys.find((x) => x.id === "ledgerKey"); if (lk && lk.code && DIK[e.code] === lk.code) U.keyArmed = true; });
	if (ML && ML.on) { ML.on("hsState", window.hsState); ML.on("hsLang", window.hsLang); ML.on("hsOpen", window.hsOpen); ML.on("hsView", window.hsView); ML.on("hsToast", window.hsToast); }
	if (IN_GAME) send("ui", { ready: 1 });
	else if (window.hsMockState) { window.hsState(window.hsMockState()); window.hsOpen("1"); }
	if (ML) ML.send("__prepaint", "1");
})();
