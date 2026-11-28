/* Hearthshop - the workshop bar and the placing keys (Magelight UI HUD page). GPL-3.0, see LICENSE.txt.
   Hearthshop.dll calls window.hsBar(json) whenever what it shows changes: {bar, crumbs, pos, cards:[{name, n, pic,
   mark}], sel, empty, target:{name, keys:[[key, what, warn]]}, keysTitle, keys:[[key, what]]}. All of its text comes
   already in the player's language. The page takes no input: the game's keys and mouse work the bar. */
(function () {
	"use strict";
	const ML = window.magelight || null;
	const IN_GAME = !!window.__MAGELIGHT__;
	const M = window.HSMarks;
	const $ = (id) => document.getElementById(id);
	const esc = (s) => String(s == null ? "" : s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
	let B = null, lastSel = -1, lastKey = "";

	// a card's mark when there's no picture: "cat:7" (goods of a kind), "piece:3" (a catalog group), "goods"
	function markOf(m) {
		const [k, v] = String(m || "").split(":");
		const body = k === "cat" ? M.MARK[+v] : k === "piece" ? M.PIECE[+v] : k === "goods" ? M.GOODS : M.PIECE[6];
		return '<svg viewBox="0 0 64 64">' + (body || M.PIECE[6]) + "</svg>";
	}
	const keyHtml = (k) => String(k).split(" / ").map((x) => "<kbd>" + esc(x) + "</kbd>").join("");

	function render() {
		const bar = $("bar"), keys = $("keys");
		if (!B || !B.bar) { bar.className = ""; }
		else {
			bar.className = "on";
			let h = '<div class="crumbs">' + (B.crumbs || []).map((c, i) => (i ? "<i></i>" : "") + (i ? "<span>" : "<b>") + esc(c) + (i ? "</span>" : "</b>")).join("") + (B.pos ? "<em>" + esc(B.pos) + "</em>" : "") + "</div>";
			if (!B.cards || !B.cards.length) h += '<div class="empty">' + esc(B.empty || "") + "</div>";
			else {
				const group = B.cards.every((c) => !c.pic && /^(piece|goods)/.test(c.mark || "") && B.level === 0);
				h += '<div class="strip' + (group ? " groups" : "") + '">';
				B.cards.forEach((c, i) => {
					const off = i - B.sel;
					if (Math.abs(off) > 2) return;
					const x = off * 186 - 88, sc = off === 0 ? 1.08 : 0.94 - Math.abs(off) * 0.04, op = off === 0 ? 1 : 0.82 - Math.abs(off) * 0.18;
					h += '<div class="card' + (group ? " group" : "") + (off === 0 ? " on" : "") + '" style="transform:translateX(' + x + "px) scale(" + sc + ");opacity:" + op + ';transform-origin:50% 100%">' + (c.n > 1 ? '<span class="ct">×' + c.n + "</span>" : "") +
						'<div class="pic">' + (c.pic ? '<img src="' + esc(c.pic) + '" alt="">' : markOf(c.mark)) + '</div><div class="nm">' + esc(c.name) + "</div></div>";
				});
				h += "</div>";
			}
			if (B.target) h += '<div class="target"><b>' + esc(B.target.name) + "</b>" + B.target.keys.map(([k, w, warn]) => '<span class="' + (warn ? "warn" : "") + '">' + keyHtml(k) + esc(w) + "</span>").join("") + "</div>";
			bar.innerHTML = h;
		}
		const rows = (B && B.keys) || [];
		const key = JSON.stringify(rows) + (B && B.keysTitle);
		if (key !== lastKey) {
			lastKey = key;
			keys.className = rows.length ? "on" : "";
			keys.innerHTML = rows.length ? (B.keysTitle ? "<h4>" + esc(B.keysTitle) + "</h4>" : "") + rows.map(([k, w]) => '<div class="r"><span class="k">' + keyHtml(k) + '</span><span class="w">' + esc(w) + "</span></div>").join("") : "";
		}
		if (B && B.bar && B.sel !== lastSel && lastSel >= 0 && ML && ML.sound) ML.sound("uimenufocus");
		lastSel = B && B.bar ? B.sel : -1;
	}

	// (the Interface size setting: drawn bigger or smaller on a stage that much smaller or bigger, still along the bottom)
	let fitted = 0;
	function fit() {
		const u = Math.min(1.3, Math.max(0.7, B && B.ui ? +B.ui : 1)), k = Math.min(window.innerWidth / 1920, window.innerHeight / 1080) * u, st = $("stage");
		fitted = u;
		st.style.setProperty("--k", k);
		st.style.width = 1920 / u + "px";
		st.style.height = 1080 / u + "px";
		st.style.left = Math.max(0, (window.innerWidth - (1920 / u) * k) / 2) + "px";
		st.style.top = Math.max(0, (window.innerHeight - (1080 / u) * k) / 2) + "px";
	}
	window.addEventListener("resize", fit);
	window.hsBar = function (json) { try { B = typeof json === "string" ? JSON.parse(json) : json; } catch (e) { return; } if (Math.min(1.3, Math.max(0.7, +B.ui || 1)) !== fitted) fit(); render(); };
	fit();
	if (ML && ML.on) ML.on("hsBar", window.hsBar);
	if (IN_GAME) { if (ML) ML.send("ui", JSON.stringify({ ready: 1 })); }
	else if (window.hsMockBar) window.hsMockBar();
})();
