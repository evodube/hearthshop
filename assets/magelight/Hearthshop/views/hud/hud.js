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

	// The bar's parts stay put between updates: the cards slide along as you go left and right (each kept by its
	// place in the row), new ones come in from the side, a new group's come up one after another
	let stripCtx = "", PICSEEN = new Set();
	const place = (off) => ({ x: off * 186 - 88, sc: off === 0 ? 1.08 : 0.94 - Math.abs(off) * 0.04, op: Math.abs(off) > 2 ? 0 : off === 0 ? 1 : 0.82 - Math.abs(off) * 0.18 });
	const setPlace = (el, off) => { const p = place(off); el.style.transform = "translateX(" + p.x + "px) scale(" + p.sc + ")"; el.style.opacity = String(p.op); };
	function render() {
		const bar = $("bar"), keys = $("keys");
		document.body.classList.toggle("calm", !!(B && B.motion === false));
		document.body.classList.toggle("dd", !!(B && B.style === 1));  // the ledger's look (Settings: Look)
		if (!B || !B.bar) { bar.className = ""; }
		else {
			bar.className = "on";
			if (!$("crumbs")) bar.innerHTML = '<div class="crumbs" id="crumbs"></div><div class="cost" id="cost"></div><div class="strip" id="strip"></div><div id="tgt"></div>';
			// what the picked piece costs to build (Settings: Materials): needed (you have), short ones marked
			const co = (B.cost || []).map(([n, need, have]) => '<span class="' + (have < need ? "short" : "") + '"><b>' + need + "</b> " + esc(n) + " <small>(" + have + ")</small></span>").join("");
			if ($("cost").innerHTML !== co) $("cost").innerHTML = co;
			const ch = (B.crumbs || []).map((c, i) => (i ? "<i></i>" : "") + (i ? "<span>" : "<b>") + esc(c) + (i ? "</span>" : "</b>")).join("") + (B.pos ? "<em>" + esc(B.pos) + "</em>" : "");
			if ($("crumbs").innerHTML !== ch) $("crumbs").innerHTML = ch;
			const strip = $("strip");
			const ctx = (B.crumbs || []).join("/") + "|" + B.level + "|" + ((B.cards || []).length);
			if (!B.cards || !B.cards.length) { strip.className = "strip"; strip.innerHTML = '<div class="empty">' + esc(B.empty || "") + "</div>"; stripCtx = ""; }
			else {
				const group = B.cards.every((c) => !c.pic && /^(piece|goods)/.test(c.mark || "") && B.level === 0);
				const fresh = ctx !== stripCtx;
				if (fresh) { strip.innerHTML = ""; stripCtx = ctx; }
				strip.className = "strip" + (group ? " groups" : "");
				const keep = new Set();
				B.cards.forEach((c, i) => {
					const off = i - B.sel;
					if (Math.abs(off) > 3) return;
					keep.add(String(i));
					let el = strip.querySelector('[data-i="' + i + '"]');
					const isNew = !el;
					if (isNew) { el = document.createElement("div"); el.dataset.i = i; strip.appendChild(el); }
					const newPic = c.pic && !PICSEEN.has(c.pic);
					if (c.pic) PICSEEN.add(c.pic);
					const html = (c.n > 1 ? '<span class="ct">×' + c.n + "</span>" : "") + '<div class="pic">' + (c.pic ? '<img src="' + esc(c.pic) + '" alt=""' + (newPic ? ' class="fresh"' : "") + ">" : markOf(c.mark)) + '</div><div class="nm">' + esc(c.name) + "</div>";
					if (el._h !== html) { el.innerHTML = html; el._h = html; }
					el.className = "card" + (group ? " group" : "") + (off === 0 ? " on" : "");
					if (isNew) {
						// (from the side it comes in on; a new group's rise from below, one after another)
						el.style.transition = "none";
						if (fresh) { const p = place(off); el.style.transform = "translateX(" + p.x + "px) translateY(40px) scale(" + p.sc * 0.9 + ")"; el.style.opacity = "0"; }
						else setPlace(el, off + (off < 0 ? -1 : 1));
						void el.offsetWidth;
						el.style.transition = "";
						el.style.transitionDelay = fresh ? Math.abs(off) * 0.05 + "s" : "";
					} else el.style.transitionDelay = "";
					setPlace(el, off);
				});
				for (const el of Array.from(strip.children)) if (!keep.has(el.dataset.i)) el.remove();
			}
			const tg = B.target ? '<div class="target"><b>' + esc(B.target.name) + "</b>" + B.target.keys.map(([k, w, warn]) => '<span class="' + (warn ? "warn" : "") + '">' + keyHtml(k) + esc(w) + "</span>").join("") + "</div>" : "";
			if ($("tgt").innerHTML !== tg) $("tgt").innerHTML = tg;
		}
		const rows = (B && B.keys) || [];
		const key = JSON.stringify(rows) + (B && B.keysTitle);
		if (key !== lastKey) {
			lastKey = key;
			keys.className = rows.length ? "on" : "";
			keys.innerHTML = rows.length ? (B.keysTitle ? "<h4>" + esc(B.keysTitle) + "</h4>" : "") + rows.map(([k, w]) => '<div class="r"><span class="k">' + keyHtml(k) + '</span><span class="w">' + esc(w) + "</span></div>").join("") : "";
		}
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
