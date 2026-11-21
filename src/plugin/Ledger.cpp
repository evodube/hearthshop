// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Ledger.h"

#include "Config.h"
#include "Customers.h"
#include "EspIds.h"
#include "Overlay.h"
#include "Placement.h"
#include "Shops.h"
#include "Ui.h"
#include "World.h"

namespace Ledger
{
	namespace
	{
		constexpr const char* kMenuName = "HearthshopLedger";
		std::atomic<bool>     g_open{ false };
		int                   g_page = -1;  // a shop's id, -1 "buy a shop", -2 the settings
		int                   g_sub = 0;    // a shop's pages: 0 its business, 1 furnishing it
		int                   g_cat = 0;    // the Furnish page's kind of furniture
		int                   g_catPage = 0, g_placedPage = 0;
		int*                  g_binding = nullptr;  // a key being changed on the Settings page: the next key pressed
		std::string           g_flash;      // a line at the foot of the page ("You need 2500 gold")
		float                 g_flashFor = 0.0f;

		const char* kCatNames[] = { "Shelves", "Displays", "Counters", "Tables", "Seats", "Storage", "Decor" };

		const char* KindBlurb(sim::ShopKind a_k)
		{
			switch (a_k) {
			case sim::ShopKind::GeneralGoods: return "A little of everything: food, tools, ingredients. Steady trade all day.";
			case sim::ShopKind::Alchemy: return "Potions, poisons and ingredients. Adventurers pay well for a good draught.";
			case sim::ShopKind::Jewelry: return "Rings, necklaces and gems. Few customers, deep purses: nobles come here.";
			case sim::ShopKind::Clothing: return "Fine clothes and shoes. The well-to-do of the town are your trade.";
			case sim::ShopKind::Blacksmith: return "Arms and armour, ore and ingots. Guards, sellswords and adventurers.";
			case sim::ShopKind::Tavern: return "Food and drink, from late morning to the small hours. The busiest of all.";
			case sim::ShopKind::StallWhiterun: return "An open plains-market stall. Cheap to set up, busy in daylight.";
			case sim::ShopKind::StallRiften: return "A canal-market stall under a canopy. Locals and Khajiit traders.";
			case sim::ShopKind::StallWinterhold: return "A cold-country stall. Few passers-by, but they need what you sell.";
			default: return "";
			}
		}

		std::string When(double a_hours)
		{
			const int   day = static_cast<int>(a_hours / 24.0) + 1;
			const float h = static_cast<float>(std::fmod(a_hours, 24.0));
			const int   hh = static_cast<int>(h), mm = static_cast<int>((h - hh) * 60.0f);
			return fmt::format("Day {}, {:02}:{:02}", day, hh, mm);
		}

		const char* RepWord(float a_r)
		{
			if (a_r < 15) return "Unknown";
			if (a_r < 35) return "Known in town";
			if (a_r < 55) return "Well thought of";
			if (a_r < 75) return "Respected";
			if (a_r < 90) return "Renowned";
			return "Famous across the hold";
		}

		void Flash(std::string a_s)
		{
			g_flash = std::move(a_s);
			g_flashFor = 4.0f;
		}

		// a small inked button: returns true when clicked
		bool InkButton(const char* a_id, const std::string& a_label, ImVec2 a_pos, bool a_enabled = true, bool a_danger = false)
		{
			using namespace Ui;
			auto*       dl = ImGui::GetWindowDrawList();
			const float w = Measure(F.bookSCsm, a_label, 0.04f) + S(26);
			const float h = F.bookSCsm->FontSize + S(10);
			bool        hov = false;
			const bool  r = Clicked(a_id, a_pos, ImVec2(a_pos.x + w, a_pos.y + h), &hov, a_enabled);
			const ImU32 ink = !a_enabled ? Alpha(kInkSoft, 0.45f) : a_danger ? kRubric : hov ? kRubric : kInk;
			dl->AddRect(a_pos, ImVec2(a_pos.x + w, a_pos.y + h), Alpha(ink, hov ? 0.9f : 0.55f), S(3), 0, S(1.2f));
			if (hov) {
				dl->AddRectFilled(a_pos, ImVec2(a_pos.x + w, a_pos.y + h), Alpha(kInk, 0.06f), S(3));
			}
			Text(dl, F.bookSCsm, ImVec2(a_pos.x + S(13), a_pos.y + S(5)), ink, a_label, 0.04f);
			return r;
		}

		float Line(ImDrawList* a_dl, ImFont* a_f, float a_x, float a_y, ImU32 a_col, const std::string& a_s)
		{
			Ui::Text(a_dl, a_f, ImVec2(a_x, a_y), a_col, a_s);
			return a_y + a_f->FontSize + Ui::S(4);
		}

		void Rule(ImDrawList* a_dl, float a_x0, float a_x1, float a_y)
		{
			a_dl->AddLine(ImVec2(a_x0, a_y), ImVec2(a_x1, a_y), Ui::Alpha(Ui::kInkSoft, 0.35f), Ui::S(1));
		}

		void DrawBuyPage(ImDrawList* dl, float x, float y, float w)
		{
			using namespace Ui;
			y = Line(dl, F.bookSC, x, y, kInk, "Buy a Shop");
			Rule(dl, x, x + w, y + S(2));
			y += S(10);
			auto* player = RE::PlayerCharacter::GetSingleton();
			const int purse = player ? player->GetGoldAmount() : 0;
			Text(dl, F.bookIt, ImVec2(x, y), kInkSoft, fmt::format("You carry {} gold. A shop is built outdoors, where you look; stalls go anywhere in the open.", purse));
			y += F.bookIt->FontSize + S(14);
			if (!EspIds::kGenerated) {
				Para(dl, F.book, x, y, w, kRubric,
					"Hearthshop.esp hasn't been built into this version yet, so there is nothing to buy. (Tools: make_esp.py, see the README.)");
				return;
			}
			for (int k = 0; k < sim::kShopKinds; ++k) {
				const auto  kind = static_cast<sim::ShopKind>(k);
				const auto& p = sim::Profile(kind);
				const bool  taken = Shops::InteriorTaken(kind);
				ImGui::PushID(k);
				Text(dl, F.hand, ImVec2(x, y), taken ? kInkSoft : kInk, sim::KindName(kind));
				Text(dl, F.book, ImVec2(x + w - S(330), y + S(2)), kInkSoft, fmt::format("{} gold, {} a day", p.price, p.upkeepPerDay));
				const bool can = !taken && purse >= p.price;
				if (InkButton("buy", taken ? "Owned" : "Buy", ImVec2(x + w - S(90), y), can)) {
					std::string why;
					if (Shops::StartBuying(kind, why)) {
						Close();
					} else {
						Flash(why);
					}
				}
				y += F.hand->FontSize + S(2);
				Text(dl, F.bookIt, ImVec2(x + S(14), y), kInkSoft, KindBlurb(kind));
				y += F.bookIt->FontSize + S(10);
				ImGui::PopID();
			}
		}

		void DrawFurnishPage(ImDrawList* dl, Shops::Shop& s, float x, float y, float w, float bottom);

		void DrawSettingsPage(ImDrawList* dl, float x, float y, float w, float bottom);

		void DrawShopPage(ImDrawList* dl, Shops::Shop& s, float x, float y, float w, float bottom)
		{
			using namespace Ui;
			const bool here = Shops::Current() == &s;
			Text(dl, F.bookSC, ImVec2(x, y), kInk, s.name);
			const std::string status = s.state.open ? "Open" : "Closed";
			Text(dl, F.hand, ImVec2(x + w - S(210), y + S(4)), s.state.open ? kGreenInk : kRubric, status);
			if (InkButton("openclose", s.state.open ? "Close up" : "Open", ImVec2(x + w - S(110), y + S(2)))) {
				Shops::SetOpen(s, !s.state.open);
			}
			y += F.bookSC->FontSize + S(6);
			// its two pages
			{
				const char* names[2] = { "Business", "Furnish" };
				float       tx = x;
				for (int k = 0; k < 2; ++k) {
					ImGui::PushID(k + 900);
					bool        hov = false;
					const float tw = Measure(F.hand, names[k], 0) + S(20);
					if (Clicked("sub", ImVec2(tx, y), ImVec2(tx + tw, y + F.hand->FontSize + S(4)), &hov)) {
						g_sub = k;
					}
					Text(dl, F.hand, ImVec2(tx + S(10), y), g_sub == k ? kRubric : (hov ? kInk : kInkSoft), names[k]);
					if (g_sub == k) {
						dl->AddLine(ImVec2(tx + S(8), y + F.hand->FontSize + S(3)), ImVec2(tx + tw - S(8), y + F.hand->FontSize + S(3)), Alpha(kRubric, 0.7f), S(1.5f));
					}
					tx += tw + S(8);
					ImGui::PopID();
				}
				y += F.hand->FontSize + S(8);
			}
			Rule(dl, x, x + w, y);
			y += S(10);
			if (g_sub == 1) {
				DrawFurnishPage(dl, s, x, y, w, bottom);
				return;
			}
			const float col2 = x + w * 0.52f;
			float       yl = y, yr = y;

			// ---- left: prices, reputation, the till
			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "Prices");
			{
				const float fair = sim::Profile(s.kind).suggestedMarkup;
				const int   pct = static_cast<int>(std::round(s.state.markup * 100.0f));
				Text(dl, F.hand, ImVec2(x, yl), kInk, fmt::format("{}% of value", pct));
				if (InkButton("down", "-", ImVec2(x + S(180), yl))) {
					s.state.markup = (std::max)(0.5f, s.state.markup - 0.05f);
				}
				if (InkButton("up", "+", ImVec2(x + S(222), yl))) {
					s.state.markup = (std::min)(3.0f, s.state.markup + 0.05f);
				}
				if (InkButton("fair", "Fair", ImVec2(x + S(264), yl))) {
					s.state.markup = fair;
				}
				yl += F.hand->FontSize + S(4);
				const float appeal = sim::PriceAppeal(s.state);
				const char* word = appeal > 1.4f ? "A bargain: crowds, thin profit" : appeal > 0.95f ? "Fair: the town's price" :
				                   appeal > 0.5f ? "Dear: fewer will buy" : "Gouging: hardly anyone will buy";
				yl = Line(dl, F.bookIt, x, yl, kInkSoft, fmt::format("{} (fair is {}%)", word, static_cast<int>(std::round(fair * 100.0f))));
			}
			yl += S(8);
			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "Reputation");
			{
				const float r = s.state.reputation;
				const float bw = S(260), bh = S(8);
				dl->AddRect(ImVec2(x, yl + S(6)), ImVec2(x + bw, yl + S(6) + bh), Alpha(kInk, 0.5f), S(2));
				dl->AddRectFilled(ImVec2(x + S(1), yl + S(7)), ImVec2(x + S(1) + (bw - S(2)) * r / 100.0f, yl + S(5) + bh), Alpha(kInk, 0.55f), S(2));
				Text(dl, F.book, ImVec2(x + bw + S(12), yl), kInk, RepWord(r));
				yl += F.book->FontSize + S(8);
			}
			yl += S(6);
			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "The Till");
			Text(dl, F.hand, ImVec2(x, yl), kInk, fmt::format("{} gold", s.till));
			if (InkButton("collect", "Collect", ImVec2(x + S(180), yl), here && s.till > 0)) {
				Shops::Collect(s);
			}
			yl += F.hand->FontSize + S(2);
			if (!here) {
				yl = Line(dl, F.bookIt, x, yl, kInkSoft, "Go to the shop to empty the till.");
			}
			yl += S(8);
			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "Trade");
			yl = Line(dl, F.book, x, yl, kInk, fmt::format("Today: {} sold for {} gold", s.soldToday, s.goldToday));
			yl = Line(dl, F.book, x, yl, kInk, fmt::format("In all: {} sold for {} gold, {} customers", s.soldTotal, s.goldTotal, s.visitorsTotal));
			if (here) {
				yl = Line(dl, F.book, x, yl, kInk, fmt::format("In the shop now: {}", Customers::InShop()));
			}
			yl = Line(dl, F.bookIt, x, yl, kInkSoft, fmt::format("Upkeep: {} gold a day, taken from the till", sim::Profile(s.kind).upkeepPerDay));

			// ---- right: the stock, best sellers, the day book
			yr = Line(dl, F.bookSCsm, col2, yr, kInkSoft, "On the Shelves");
			{
				std::vector<Shops::Stack> stacks;
				const auto                stock = Shops::Stock(s, stacks);
				int                       byCat[sim::kItemCats]{};
				int                       total = 0;
				for (const auto& it : stock) {
					byCat[static_cast<int>(it.cat)] += it.count;
					total += it.count;
				}
				if (total == 0) {
					yr = Line(dl, F.bookIt, col2, yr, kRubric, "Nothing! Put goods on the shelves: nobody comes to bare ones.");
				} else {
					std::string line;
					for (int c = 0; c < sim::kItemCats; ++c) {
						if (byCat[c]) {
							line += fmt::format("{}{} {}", line.empty() ? "" : ",  ", byCat[c], sim::CatName(static_cast<sim::ItemCat>(c)));
						}
					}
					yr = Para(dl, F.book, col2, yr, w - (col2 - x), kInk, line) + S(2);
					yr = Line(dl, F.bookIt, col2, yr, kInkSoft,
						fmt::format("What your customers came for: {}%", static_cast<int>(sim::Variety(s.kind, stock) * 100.0f)));
				}
			}
			yr += S(8);
			if (!s.bestSellers.empty()) {
				yr = Line(dl, F.bookSCsm, col2, yr, kInkSoft, "Best Sellers");
				std::vector<std::pair<std::string, int>> best(s.bestSellers.begin(), s.bestSellers.end());
				std::sort(best.begin(), best.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
				for (std::size_t i = 0; i < (std::min)(best.size(), static_cast<std::size_t>(4)); ++i) {
					yr = Line(dl, F.book, col2, yr, kInk, fmt::format("{}  x{}", best[i].first, best[i].second));
				}
				yr += S(8);
			}
			yr = Line(dl, F.bookSCsm, col2, yr, kInkSoft, "Day Book");
			for (const auto& l : s.log) {
				if (yr + F.book->FontSize > bottom) {
					break;
				}
				Text(dl, F.bookIt, ImVec2(col2, yr + S(1)), kInkSoft, When(l.hours));
				const std::string g = l.gold > 0 ? fmt::format("  +{}", l.gold) : l.gold < 0 ? fmt::format("  {}", l.gold) : "";
				Text(dl, F.book, ImVec2(col2 + S(118), yr), kInk, l.text + g);
				yr += F.book->FontSize + S(2);
			}
		}

		void DrawBook()
		{
			using namespace Ui;
			Ui::LoadArt();
			auto&       io = ImGui::GetIO();
			const float W = io.DisplaySize.x, H = io.DisplaySize.y;
			const ImVec2 size(S(1180), S(780));
			const ImVec2 pos((W - size.x) * 0.5f, (H - size.y) * 0.5f);
			if (!BeginArea("##ledger", ImVec2(0, 0), ImVec2(W, H))) {
				ImGui::End();
				return;
			}
			auto* dl = ImGui::GetWindowDrawList();
			Vignette(dl, W, H);
			Sheet(dl, pos, size, 0);
			const float pad = S(46);
			// the margin: your shops, then buying one
			const float mx = pos.x + pad, my = pos.y + pad, mw = S(230);
			float       y = my;
			Text(dl, F.bookSC, ImVec2(mx, y), kInk, "Ledger");
			y += F.bookSC->FontSize + S(10);
			auto& shops = Shops::All();
			if (g_page >= 0 && !Shops::ById(g_page)) {
				g_page = shops.empty() ? -1 : shops.front().id;
			}
			for (auto& s : shops) {
				ImGui::PushID(s.id);
				bool hov = false;
				const bool sel = g_page == s.id;
				if (Clicked("tab", ImVec2(mx - S(8), y - S(2)), ImVec2(mx + mw, y + F.hand->FontSize + S(4)), &hov)) {
					g_page = s.id;
				}
				if (sel || hov) {
					dl->AddRectFilled(ImVec2(mx - S(8), y - S(2)), ImVec2(mx + mw, y + F.hand->FontSize + S(4)), Alpha(kInk, sel ? 0.09f : 0.05f), S(3));
				}
				std::string label = s.name;
				if (Measure(F.hand, label, 0) > mw - S(16)) {
					label = sim::KindName(s.kind);
				}
				Text(dl, F.hand, ImVec2(mx, y), sel ? kRubric : kInk, label);
				y += F.hand->FontSize + S(2);
				Text(dl, F.bookIt, ImVec2(mx + S(10), y), kInkSoft, fmt::format("{}  {} gold in the till", s.state.open ? "open" : "closed", s.till));
				y += F.bookIt->FontSize + S(8);
				ImGui::PopID();
			}
			{
				bool       hov = false;
				const bool sel = g_page == -1;
				if (Clicked("buytab", ImVec2(mx - S(8), y - S(2)), ImVec2(mx + mw, y + F.hand->FontSize + S(4)), &hov)) {
					g_page = -1;
				}
				Text(dl, F.hand, ImVec2(mx, y), sel ? kRubric : (hov ? kRubric : kInkSoft), "Buy a shop...");
				y += F.hand->FontSize + S(10);
			}
			{
				bool       hov = false;
				const bool sel = g_page == -2;
				if (Clicked("settab", ImVec2(mx - S(8), y - S(2)), ImVec2(mx + mw, y + F.hand->FontSize + S(4)), &hov)) {
					g_page = -2;
				}
				Text(dl, F.hand, ImVec2(mx, y), sel ? kRubric : (hov ? kRubric : kInkSoft), "Settings");
			}
			dl->AddLine(ImVec2(mx + mw + S(18), my), ImVec2(mx + mw + S(18), pos.y + size.y - pad), Alpha(kInkSoft, 0.3f), S(1));
			// the page
			const float px = mx + mw + S(42), pw = pos.x + size.x - pad - px;
			const float bottom = pos.y + size.y - pad - S(24);
			if (g_page == -2) {
				DrawSettingsPage(dl, px, my, pw, bottom);
			} else if (auto* s = Shops::ById(g_page)) {
				DrawShopPage(dl, *s, px, my, pw, bottom);
			} else {
				DrawBuyPage(dl, px, my, pw);
			}
			if (g_flashFor > 0.0f) {
				g_flashFor -= io.DeltaTime;
				TextC(dl, F.hand, pos.x + size.x * 0.5f, pos.y + size.y - pad, kRubric, g_flash);
			}
			if (InkButton("close", "Close", ImVec2(pos.x + size.x - pad - S(70), pos.y + size.y - pad + S(4)))) {
				Close();
			}
			ImGui::End();
		}

		// a row of the settings: label, value, and - / + (or a toggle)
		bool Stepper(ImDrawList* dl, const char* a_id, float x, float& y, float w, const char* a_label, const std::string& a_value, int& a_dir)
		{
			using namespace Ui;
			ImGui::PushID(a_id);
			Text(dl, F.book, ImVec2(x, y + S(3)), kInk, a_label);
			Text(dl, F.hand, ImVec2(x + w - S(250), y), kInk, a_value);
			a_dir = 0;
			if (InkButton("m", "-", ImVec2(x + w - S(90), y))) {
				a_dir = -1;
			}
			if (InkButton("p", "+", ImVec2(x + w - S(46), y))) {
				a_dir = 1;
			}
			ImGui::PopID();
			y += F.hand->FontSize + S(8);
			return a_dir != 0;
		}

		bool Toggle(ImDrawList* dl, const char* a_id, float x, float& y, float w, const char* a_label, bool& a_v)
		{
			using namespace Ui;
			ImGui::PushID(a_id);
			Text(dl, F.book, ImVec2(x, y + S(3)), kInk, a_label);
			Text(dl, F.hand, ImVec2(x + w - S(250), y), a_v ? kGreenInk : kInkSoft, a_v ? "On" : "Off");
			const bool r = InkButton("t", a_v ? "Turn off" : "Turn on", ImVec2(x + w - S(110), y));
			if (r) {
				a_v = !a_v;
			}
			ImGui::PopID();
			y += F.hand->FontSize + S(8);
			return r;
		}

		void KeyRow(ImDrawList* dl, const char* a_id, float x, float& y, float w, const char* a_label, int& a_key)
		{
			using namespace Ui;
			ImGui::PushID(a_id);
			Text(dl, F.book, ImVec2(x, y + S(3)), kInk, a_label);
			const bool waiting = g_binding == &a_key;
			Text(dl, F.hand, ImVec2(x + w - S(250), y), waiting ? kRubric : kInk, waiting ? "Press a key..." : Config::KeyName(a_key));
			if (InkButton("k", waiting ? "Cancel" : "Change", ImVec2(x + w - S(110), y))) {
				g_binding = waiting ? nullptr : &a_key;
			}
			ImGui::PopID();
			y += F.hand->FontSize + S(8);
		}

		void DrawSettingsPage(ImDrawList* dl, float x, float y, float w, float bottom)
		{
			using namespace Ui;
			auto& v = Config::Edit();
			bool  changed = false;
			int   d = 0;
			y = Line(dl, F.bookSC, x, y, kInk, "Settings");
			Rule(dl, x, x + w, y + S(2));
			y += S(10);
			const float half = (w - S(40)) * 0.5f;
			const float x2 = x + half + S(40);
			float       yl = y, yr = y;

			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "Keys");
			KeyRow(dl, "kl", x, yl, half, "Open the ledger", v.ledgerKey);
			KeyRow(dl, "kt1", x, yl, half, "Turn left (placing)", v.rotateLeftKey);
			KeyRow(dl, "kt2", x, yl, half, "Turn right (placing)", v.rotateRightKey);
			yl = Line(dl, F.bookIt, x, yl, kInkSoft, "The mouse wheel turns things too; Esc can't be used.");
			yl += S(10);
			yl = Line(dl, F.bookSCsm, x, yl, kInkSoft, "Customers");
			if (Stepper(dl, "mc", x, yl, half, "In the shop at once", std::to_string(v.maxCustomers), d)) {
				v.maxCustomers = std::clamp(v.maxCustomers + d, 0, 12);
				changed = true;
			}
			if (Stepper(dl, "ar", x, yl, half, "How often they come", fmt::format("x{:.2f}", v.arrivalScale), d)) {
				v.arrivalScale = std::clamp(v.arrivalScale + d * 0.25f, 0.0f, 5.0f);
				changed = true;
			}
			if (Stepper(dl, "br", x, yl, half, "Time at each shelf", fmt::format("{:.0f} s", v.browseSeconds), d)) {
				v.browseSeconds = std::clamp(v.browseSeconds + d * 1.0f, 1.0f, 30.0f);
				changed = true;
			}
			if (Stepper(dl, "sr", x, yl, half, "Town radius", fmt::format("{:.0f}", v.searchRadius), d)) {
				v.searchRadius = std::clamp(v.searchRadius + d * 1000.0f, 1000.0f, 30000.0f);
				changed = true;
			}
			changed |= Toggle(dl, "es", x, yl, half, "Essential people shop too", v.allowEssential);
			changed |= Toggle(dl, "sw", x, yl, half, "People walk up to stalls", v.stallWalkers);

			yr = Line(dl, F.bookSCsm, x2, yr, kInkSoft, "Trade");
			if (Stepper(dl, "sg", x2, yr, half, "Gold from each sale", fmt::format("x{:.2f}", v.sellScale), d)) {
				v.sellScale = std::clamp(v.sellScale + d * 0.25f, 0.25f, 10.0f);
				changed = true;
			}
			changed |= Toggle(dl, "up", x2, yr, half, "Daily rent and taxes", v.upkeep);
			changed |= Toggle(dl, "to", x2, yr, half, "A note for every sale", v.toasts);
			yr += S(10);
			yr = Line(dl, F.bookSCsm, x2, yr, kInkSoft, "Placing things");
			if (Stepper(dl, "ts", x2, yr, half, "Turn step", fmt::format("{:.0f} degrees", v.rotateStep), d)) {
				v.rotateStep = std::clamp(v.rotateStep + d * 5.0f, 5.0f, 90.0f);
				changed = true;
			}
			if (Stepper(dl, "fd", x2, yr, half, "Furniture distance", fmt::format("{:.0f}", v.placeDistance), d)) {
				v.placeDistance = std::clamp(v.placeDistance + d * 20.0f, 100.0f, 800.0f);
				changed = true;
			}
			if (Stepper(dl, "bd", x2, yr, half, "Shop distance", fmt::format("{:.0f}", v.buildDistance), d)) {
				v.buildDistance = std::clamp(v.buildDistance + d * 100.0f, 300.0f, 3000.0f);
				changed = true;
			}
			changed |= Toggle(dl, "sn", x2, yr, half, "Snap furniture to a grid", v.snap);
			yr += S(10);
			yr = Line(dl, F.bookSCsm, x2, yr, kInkSoft, "The ledger");
			if (Stepper(dl, "ui", x2, yr, half, "Ledger size", fmt::format("{:.2f}", v.uiScale), d)) {
				v.uiScale = std::clamp(v.uiScale + d * 0.05f, 0.6f, 1.6f);
				changed = true;
			}
			if (Stepper(dl, "ms", x2, yr, half, "Pointer speed", fmt::format("{:.2f}", v.mouseSpeed), d)) {
				v.mouseSpeed = std::clamp(v.mouseSpeed + d * 0.1f, 0.2f, 3.0f);
				changed = true;
			}
			changed |= Toggle(dl, "lc", x2, yr, half, "Log customers (Hearthshop.log)", v.logCustomers);
			if (changed) {
				Config::Save();
			}
			Text(dl, F.bookIt, ImVec2(x, bottom - F.bookIt->FontSize), kInkSoft, "Changes are saved to Hearthshop.ini as you make them.");
		}

		void DrawFurnishPage(ImDrawList* dl, Shops::Shop& s, float x, float y, float w, float bottom)
		{
			using namespace Ui;
			std::string why;
			if (Shops::Current() != &s) {
				Para(dl, F.book, x, y, w, kInkSoft, "Go to the shop (inside it, or at your stall) to furnish it.");
				return;
			}
			if (!Placement::CanFurnish(&why)) {
				Para(dl, F.book, x, y, w, kRubric, why);
				return;
			}
			const float half = (w - S(40)) * 0.5f;
			const float x2 = x + half + S(40);
			// ---- left: the catalog, by kind
			{
				float tx = x, ty = y;
				for (int c = 0; c < static_cast<int>(EspIds::Cat::Count); ++c) {
					ImGui::PushID(c + 700);
					bool        hov = false;
					const float tw = Measure(F.bookSCsm, kCatNames[c], 0.04f) + S(16);
					if (tx + tw > x + half) {
						tx = x;
						ty += F.bookSCsm->FontSize + S(8);
					}
					if (Clicked("cat", ImVec2(tx, ty), ImVec2(tx + tw, ty + F.bookSCsm->FontSize + S(4)), &hov)) {
						g_cat = c;
						g_catPage = 0;
					}
					Text(dl, F.bookSCsm, ImVec2(tx + S(8), ty), g_cat == c ? kRubric : (hov ? kInk : kInkSoft), kCatNames[c], 0.04f);
					tx += tw;
					ImGui::PopID();
				}
				y = ty + F.bookSCsm->FontSize + S(12);
			}
			const auto  list = Placement::InCategory(g_cat);
			const float rowH = F.book->FontSize + S(12);
			const int   perPage = (std::max)(4, static_cast<int>((bottom - y - S(40)) / rowH));
			const int   pages = (std::max)(1, (static_cast<int>(list.size()) + perPage - 1) / perPage);
			g_catPage = std::clamp(g_catPage, 0, pages - 1);
			float ly = y;
			for (int i = g_catPage * perPage; i < static_cast<int>(list.size()) && i < (g_catPage + 1) * perPage; ++i) {
				ImGui::PushID(i + 2000);
				Text(dl, F.book, ImVec2(x, ly + S(3)), kInk, EspIds::kCatalog[list[i]].name);
				if (InkButton("place", "Place", ImVec2(x + half - S(70), ly))) {
					if (Placement::PlaceNew(list[i])) {
						Close();
					}
				}
				ImGui::PopID();
				ly += rowH;
			}
			if (list.empty()) {
				Text(dl, F.bookIt, ImVec2(x, ly), kInkSoft, "Nothing of this kind.");
			}
			if (pages > 1) {
				const float py = bottom - S(30);
				if (InkButton("cprev", "<", ImVec2(x, py), g_catPage > 0)) {
					--g_catPage;
				}
				Text(dl, F.bookIt, ImVec2(x + S(50), py + S(4)), kInkSoft, fmt::format("{} of {}", g_catPage + 1, pages));
				if (InkButton("cnext", ">", ImVec2(x + S(130), py), g_catPage + 1 < pages)) {
					++g_catPage;
				}
			}
			dl->AddLine(ImVec2(x + half + S(20), y - S(30)), ImVec2(x + half + S(20), bottom), Alpha(kInkSoft, 0.25f), S(1));

			// ---- right: what's placed
			float ry = y - F.bookSCsm->FontSize - S(20);
			auto  pieceRow = [&](RE::FormID a_id, const std::string& a_label, float a_y) {
				ImGui::PushID(static_cast<int>(a_id));
				Text(dl, F.book, ImVec2(x2, a_y + S(3)), kInk, a_label);
				if (InkButton("move", "Move", ImVec2(x2 + half - S(160), a_y))) {
					if (Placement::MovePiece(a_id)) {
						Close();
					}
				}
				if (InkButton("rm", "Remove", ImVec2(x2 + half - S(86), a_y), true, true)) {
					Placement::RemovePiece(a_id);
				}
				ImGui::PopID();
			};
			auto nameOf = [](RE::TESObjectREFR* a_r) {
				auto*       b = a_r ? a_r->GetBaseObject() : nullptr;
				const char* n = b ? b->GetName() : nullptr;
				return std::string(n && *n ? n : "Piece");
			};
			if (const auto looked = Placement::LookedAtWhenOpened(); looked && World::ByID(looked)) {
				ry = Line(dl, F.bookSCsm, x2, ry, kInkSoft, "You were looking at");
				pieceRow(looked, nameOf(World::ByID(looked)), ry);
				ry += rowH + S(6);
			}
			ry = Line(dl, F.bookSCsm, x2, ry, kInkSoft, fmt::format("In the shop ({})", s.furniture.size()));
			auto* player = RE::PlayerCharacter::GetSingleton();
			std::vector<RE::FormID> pieces;
			for (const auto id : s.furniture) {
				if (World::ByID(id)) {
					pieces.push_back(id);
				}
			}
			// nearest first
			if (player) {
				const auto pp = player->GetPosition();
				std::sort(pieces.begin(), pieces.end(), [&](RE::FormID a, RE::FormID b) {
					return World::ByID(a)->GetPosition().GetDistance(pp) < World::ByID(b)->GetPosition().GetDistance(pp);
				});
			}
			const int perPage2 = (std::max)(3, static_cast<int>((bottom - ry - S(40)) / rowH));
			const int pages2 = (std::max)(1, (static_cast<int>(pieces.size()) + perPage2 - 1) / perPage2);
			g_placedPage = std::clamp(g_placedPage, 0, pages2 - 1);
			for (int i = g_placedPage * perPage2; i < static_cast<int>(pieces.size()) && i < (g_placedPage + 1) * perPage2; ++i) {
				auto*       r = World::ByID(pieces[i]);
				const float dist = player ? r->GetPosition().GetDistance(player->GetPosition()) / 70.0f : 0.0f;  // ~70 units a metre
				pieceRow(pieces[i], fmt::format("{}  ({:.0f} m)", nameOf(r), dist), ry);
				ry += rowH;
			}
			if (pieces.empty()) {
				Text(dl, F.bookIt, ImVec2(x2, ry), kInkSoft, "Nothing yet. Place a shelf and a counter to start.");
			}
			if (pages2 > 1) {
				const float py = bottom - S(30);
				if (InkButton("pprev", "<", ImVec2(x2, py), g_placedPage > 0)) {
					--g_placedPage;
				}
				Text(dl, F.bookIt, ImVec2(x2 + S(50), py + S(4)), kInkSoft, fmt::format("{} of {}", g_placedPage + 1, pages2));
				if (InkButton("pnext", ">", ImVec2(x2 + S(130), py), g_placedPage + 1 < pages2)) {
					++g_placedPage;
				}
			}
			if (Placement::LayoutBlocked()) {
				Text(dl, F.hand, ImVec2(x2, bottom - S(60)), kRubric, "Customers can't reach the counter or shelves from the door.");
			}
		}

		// while something is being placed: the keys, at the bottom of the screen
		void DrawPlacingHud()
		{
			using namespace Ui;
			auto&       io = ImGui::GetIO();
			const float W = io.DisplaySize.x, H = io.DisplaySize.y;
			if (!BeginArea("##placing", ImVec2(0, 0), ImVec2(W, H), ImGuiWindowFlags_NoInputs)) {
				ImGui::End();
				return;
			}
			auto* dl = ImGui::GetWindowDrawList();
			TextC(dl, F.sans, W * 0.5f, H - S(110), kWhite, Placement::Hint(), 0.02f, 0.8f);
			ImGui::End();
		}

		// ---- the menu: pauses the game while the ledger is open
		class LedgerMenu : public RE::IMenu
		{
		public:
			static RE::IMenu* Create()
			{
				using Flag = RE::UI_MENU_FLAGS;
				auto* m = new LedgerMenu();
				m->menuFlags.set(Flag::kPausesGame, Flag::kDisablePauseMenu, Flag::kUsesMenuContext, Flag::kCustomRendering, Flag::kRequiresUpdate);
				m->depthPriority = 10;
				return m;
			}

			RE::UI_MESSAGE_RESULTS ProcessMessage(RE::UIMessage& a_message) override
			{
				switch (a_message.type.get()) {
				case RE::UI_MESSAGE_TYPE::kShow:
					RE::PlaySound("UIJournalOpen");
					break;
				case RE::UI_MESSAGE_TYPE::kHide:
				case RE::UI_MESSAGE_TYPE::kForceHide:
					if (g_open) {
						g_open = false;
						Overlay::SetOpen(false);
					}
					break;
				default:
					break;
				}
				return RE::IMenu::ProcessMessage(a_message);
			}

			void PostDisplay() override
			{
				RE::IMenu::PostDisplay();
				__try {
					Overlay::OnMenuDisplay();
				} __except (Overlay::SehFilter(GetExceptionInformation(), "MenuDisplay")) {
				}
			}
		};
	}

	void Register()
	{
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->Register(kMenuName, LedgerMenu::Create);
			spdlog::info("Ledger menu registered");
		}
	}

	bool IsOpen() { return g_open.load(); }

	void Open()
	{
		if (g_open || Placement::Active()) {
			return;
		}
		auto* ui = RE::UI::GetSingleton();
		if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))) {
			return;  // another menu is up
		}
		for (auto& s : Shops::All()) {
			Shops::CatchUp(s, false);
		}
		Placement::NoteLookedAt();
		g_binding = nullptr;
		if (auto* cur = Shops::Current()) {
			g_page = cur->id;
			if (Placement::LookedAtWhenOpened()) {
				g_sub = 1;  // looking at a piece of furniture: straight to furnishing
			}
		} else if (g_page != -1 && !Shops::ById(g_page)) {
			g_page = Shops::All().empty() ? -1 : Shops::All().front().id;
		} else if (g_page == -1 && !Shops::All().empty()) {
			g_page = Shops::All().front().id;
		}
		g_open = true;
		Overlay::SetOpen(true);
		if (auto* q = RE::UIMessageQueue::GetSingleton()) {
			q->AddMessage(kMenuName, RE::UI_MESSAGE_TYPE::kShow, nullptr);
		}
	}

	void Close()
	{
		if (!g_open) {
			return;
		}
		g_open = false;
		Overlay::SetOpen(false);
		RE::PlaySound("UIJournalClose");
		if (auto* q = RE::UIMessageQueue::GetSingleton()) {
			q->AddMessage(kMenuName, RE::UI_MESSAGE_TYPE::kHide, nullptr);
		}
	}

	void OpenFurnish()
	{
		Open();
		if (g_open && Shops::Current()) {
			g_page = Shops::Current()->id;
			g_sub = 1;
		}
	}

	void Toggle()
	{
		if (g_open) {
			Close();
		} else {
			Open();
		}
	}

	void SetupUi(float a_screenH) { Ui::Setup(a_screenH); }

	std::vector<std::string> AllNames()
	{
		std::vector<std::string> out;
		for (const auto& e : EspIds::kCatalog) {
			if (e.name && *e.name) {
				out.emplace_back(e.name);
			}
		}
		for (const auto& s : Shops::All()) {
			out.push_back(s.name);
		}
		return out;
	}

	void DrawUi()
	{
		if (g_open) {
			for (const int k : Overlay::TakeKeys()) {
				if (g_binding) {
					// the Settings page waits for a key: Esc gives up, anything else is the new key
					if (k != 0x01 && k < 0x100) {
						*g_binding = k;
						Config::Save();
					}
					g_binding = nullptr;
					continue;
				}
				if (k == 0x01 || k == Config::Get().ledgerKey || k == 0x0F) {  // Esc, the ledger key, Tab
					Close();
				}
			}
			Overlay::TakePresses();
			if (g_open) {
				DrawBook();
			}
			return;
		}
		if (Placement::Active()) {
			DrawPlacingHud();
		}
	}
}
