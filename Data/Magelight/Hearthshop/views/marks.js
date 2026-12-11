/* Hearthshop - the marks both pages draw when there's no picture (Magelight UI). GPL-3.0, see LICENSE.txt. */
(function () {
	"use strict";
	// goods by kind (sim::ItemCat), as a silhouette when Phantasm draws no picture: 64x64
	const MARK = [
		'<path d="M44 6l12 2 2 12-26 26-6-6zM20 34l10 10M14 38l12 12M10 54l8-8M8 46l10 10"/>',
		'<path d="M18 16q14-10 28 0l4 10-4 6v18q-14 8-28 0V32l-4-6zM32 14v40M22 30h20"/>',
		'<path d="M22 10h20l10 10-6 6v26H18V26l-6-6zM26 10q6 8 12 0M24 36h16"/>',
		'<circle cx="32" cy="38" r="14"/><circle cx="32" cy="38" r="8"/><path d="M26 14l6-6 6 6-6 8z"/>',
		'<path d="M26 8h12v6l-2 2v8q14 6 12 20-2 14-16 14T18 44q-2-14 12-20v-8l-2-2zM20 40h24"/>',
		'<path d="M28 8h8v10q10 4 10 18 0 14-14 18-14-4-14-18 0-14 10-18zM26 36h.01M38 36h.01M28 44q4 3 8 0"/>',
		'<path d="M32 56V30M32 30q-14-2-18-18 16 0 18 18zM32 38q12-2 18-14-16-2-18 14zM32 46q-10 0-14-10 12-2 14 10z"/>',
		'<path d="M10 40q0-16 22-18 22 2 22 18-4 10-22 10T10 40zM18 36q4-6 10-4M30 32q4-5 10-2M40 36q4-4 8 0"/>',
		'<path d="M28 6h8v12l4 6v32H24V24l4-6zM24 34h16"/>',
		'<path d="M12 12h18q2 0 2 2v38q0-2-2-2H12zM52 12H34q-2 0-2 2v38q0-2 2-2h18zM17 22h9M17 28h9M38 22h9M38 28h9"/>',
		'<path d="M16 14h30q4 0 4 4v30q0 4-4 4H20q-4 0-4-4V14zM16 14q-6 0-6 5t6 5M24 26h18M24 34h18M24 42h12"/>',
		'<path d="M32 6l16 14-16 38-16-38zM16 20h32M26 20l6 38M38 20l-6 38M24 6l-8 14M40 6l8 14"/>',
		'<path d="M8 40l10-14h28l10 14zM8 40v8h48v-8M18 26l4-8h20l4 8"/>',
		'<path d="M20 22q-6 8-6 18 0 14 18 14t18-14q0-10-6-18zM20 22h24M24 22q0-10 8-10t8 10M28 36h8"/>',
		'<path d="M14 10h28q4 0 4 4v40q0-4-4-4H14zM46 18h4v36h-32M24 26l6 6 6-6-6-6zM24 40h12"/>',
		'<path d="M14 18l14-8 8 8-14 10zM28 24l20 26-6 4-20-26M40 14l10 4-6 6"/>',
		'<path d="M12 16q10 4 20 0t20 0q-4 10 0 20t0 20q-10-4-20 0T12 56q4-10 0-20t0-20z"/>',
	];
	// the catalog's groups (EspIds::Cat: shelves, display, counters, tables, seats, storage, decor, lights, outdoors, staff only)
	const PIECE = [
		'<path d="M10 8h44v50H10zM10 22h44M10 36h44M10 50h44"/>', '<path d="M8 30h48v26H8zM12 30l6-18h28l6 18M8 42h48"/>',
		'<path d="M6 24h52v8H6zM10 32v24h44V32M24 32v24M40 32v24"/>', '<path d="M8 26h48v8H8zM14 34v22M50 34v22"/>',
		'<path d="M18 8v48M18 32h28v24M18 32V8h20v24M46 32v24"/>', '<path d="M8 26h48v28H8zM8 26q0-14 24-14t24 14M28 36h8v8h-8z"/>',
		'<path d="M22 56h20l4-20q-2-14-14-22-12 8-14 22zM32 14V6"/>', '<path d="M26 56h12V30H26zM32 30q-6-8 0-18 6 10 0 18zM20 56h24"/>',
		'<path d="M32 6l-14 20h8l-12 16h10L12 56h40L40 42h10L38 26h8zM32 56v4M8 60h48"/>',
		'<path d="M8 22v30M56 36v16M8 40h48M8 36h48v4M12 36v-8h14v8M8 52h48"/>',
	];
	// Goods (what's in storage), the workshop bar's first card
	const GOODS = '<path d="M10 24h44l-5 30H15zM20 24l6-12M44 24l-6-12M18 34h28M20 44h24"/>';
	window.HSMarks = { MARK, PIECE, GOODS };
})();
