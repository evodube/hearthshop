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
		int                   g_page = -1;  // a shop's id, or -1 for "buy a shop"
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
			y += F.bookSC->FontSize + S(4);
			Rule(dl, x, x + w, y);
			y += S(10);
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
			if (here && !Placement::Editing()) {
				Text(dl, F.bookIt, ImVec2(x, bottom - F.bookIt->FontSize), kInkSoft,
					fmt::format("Press {} (with the ledger shut) to arrange the furniture.", Config::KeyName(Config::Get().editKey)));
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
			if (g_page != -1 && !Shops::ById(g_page)) {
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
			}
			dl->AddLine(ImVec2(mx + mw + S(18), my), ImVec2(mx + mw + S(18), pos.y + size.y - pad), Alpha(kInkSoft, 0.3f), S(1));
			// the page
			const float px = mx + mw + S(42), pw = pos.x + size.x - pad - px;
			const float bottom = pos.y + size.y - pad - S(24);
			if (auto* s = Shops::ById(g_page)) {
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

		void DrawEditPanel()
		{
			using namespace Ui;
			auto&       io = ImGui::GetIO();
			const float W = io.DisplaySize.x, H = io.DisplaySize.y;
			if (!BeginArea("##edit", ImVec2(0, 0), ImVec2(W, H), ImGuiWindowFlags_NoInputs)) {
				ImGui::End();
				return;
			}
			auto*       dl = ImGui::GetWindowDrawList();
			const float x = S(40), y0 = S(120), w = S(360);
			const int   cat = Placement::Category();
			const auto  list = Placement::InCategory(cat);
			const int   rows = (std::min)(static_cast<int>(list.size()), 12);
			const float h = S(110) + rows * (F.sans->FontSize + S(4));
			MsgBox(dl, ImVec2(x - S(16), y0 - S(16)), ImVec2(x + w, y0 + h));
			float y = y0;
			Text(dl, F.menu, ImVec2(x, y), kWhite, Upper("Arranging the shop"), 0.12f);
			y += F.menu->FontSize + S(6);
			FadeRule(dl, x, x + w - S(20), y);
			y += S(8);
			Text(dl, F.sans, ImVec2(x, y), kGold, fmt::format("< {} >", kCatNames[std::clamp(cat, 0, 6)]));
			y += F.sans->FontSize + S(6);
			if (list.empty()) {
				Text(dl, F.sans, ImVec2(x, y), kDim, "(nothing of this kind)");
				y += F.sans->FontSize + S(4);
			}
			const int choice = list.empty() ? 0 : std::clamp(Placement::Choice(), 0, static_cast<int>(list.size()) - 1);
			const int first = std::clamp(choice - rows / 2, 0, (std::max)(0, static_cast<int>(list.size()) - rows));
			for (int i = first; i < first + rows && i < static_cast<int>(list.size()); ++i) {
				const bool sel = i == choice;
				Text(dl, F.sans, ImVec2(x + S(12), y), sel ? kWhite : kGrey, std::string(sel ? "> " : "  ") + EspIds::kCatalog[list[i]].name);
				y += F.sans->FontSize + S(4);
			}
			// the bottom of the screen: the keys, and a warning if the layout traps people
			const std::string hint = Placement::Hint();
			TextC(dl, F.sans, W * 0.5f, H - S(110), kWhite, hint, 0.02f, 0.8f);
			if (Placement::LayoutBlocked()) {
				TextC(dl, F.sans, W * 0.5f, H - S(140), IM_COL32(236, 140, 120, 255), "Customers can't reach the counter or the shelves from the door", 0.02f, 0.8f);
			}
			if (auto* r = Placement::LookedAt(); r && !Placement::Active()) {
				auto* b = r->GetBaseObject();
				TextC(dl, F.sans, W * 0.5f, H * 0.5f + S(40), kGold, b && b->GetName() ? b->GetName() : "", 0.02f, 0.8f);
			}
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
		if (auto* cur = Shops::Current()) {
			g_page = cur->id;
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
		if (Placement::Editing()) {
			DrawEditPanel();
		}
	}
}
