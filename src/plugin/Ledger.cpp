// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
//
// The ledger in the Modern look shared with Hearthsworn and Hearthframe (Theme): a dark glass window with a gold Cinzel
// title, tabs along the top (each shop, Buy a Shop, Settings at the right), the page on a panel below, key hints at the
// foot.
#include "Ledger.h"
#include "Materials.h"

#include "Bard.h"
#include "Cook.h"
#include "WebUi.h"

#include "Config.h"
#include "Customers.h"
#include "Flyers.h"
#include "EspIds.h"
#include "Overlay.h"
#include "Placement.h"
#include "Display.h"
#include "Shops.h"
#include "Staff.h"
#include "Terrain.h"
#include "Theme.h"
#include "World.h"
#include "Workshop.h"
#include "Icons.h"
#include "Goods.h"

#include <imgui_internal.h>

namespace Ledger
{
	namespace
	{
		using Theme::S;

		constexpr const char* kMenuName = "HearthshopLedger";
		std::atomic<bool>     g_open{ false };
		int                   g_page = -1;          // a shop's id, -1 Buy a Shop, -2 Settings, -3 Controls (the keys)
		int                   g_sub = 0;            // a shop's pages: 0 its business, 1 furnishing it
		int*                  g_binding = nullptr;  // a key being changed on the Settings page: the next key pressed
		std::string           g_flash;              // a line under the page ("You need 2,500 gold")
		float                 g_flashFor = 0.0f;
		RE::FormID            g_confirmRemove = 0;  // "Sure?" on a piece's Remove
		std::atomic<bool>     g_openPending{ false };

		const char* kCatNames[] = { Lang::N("Shelves"), Lang::N("Displays"), Lang::N("Counters"), Lang::N("Tables"), Lang::N("Seats"), Lang::N("Storage"), Lang::N("Decorations"), Lang::N("Lighting"), Lang::N("Outdoors"), Lang::N("Staff only") };

		// ------------------------------------------------------------ colours and text (as Hearthsworn)
		ImU32 Accent() { return Theme::Gold(); }
		ImU32 Dim() { return Theme::InkSoft(); }
		const ImVec4 kRed{ 0.90f, 0.47f, 0.40f, 1.0f };
		const ImVec4 kGreen{ 0.60f, 0.80f, 0.52f, 1.0f };

		ImU32 Fade(ImU32 a_c, float a_alpha)
		{
			const float a = static_cast<float>((a_c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a_alpha, 0.0f, 1.0f);
			return (a_c & ~IM_COL32_A_MASK) | (static_cast<ImU32>(a) << IM_COL32_A_SHIFT);
		}

		void Strong(const std::string& a_text)
		{
			ImGui::PushFont(Theme::Label());
			ImGui::TextUnformatted(a_text.c_str());
			ImGui::PopFont();
		}
		void Soft(const std::string& a_text) { Theme::TextColoredWrapped(Dim(), a_text.c_str()); }

		std::string Gold(int a_n)
		{
			std::string s = std::to_string(std::abs(a_n));
			for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) {
				s.insert(static_cast<std::size_t>(i), ",");
			}
			return (a_n < 0 ? "-" : "") + s;
		}

		void Flash(std::string a_s)
		{
			g_flash = std::move(a_s);
			g_flashFor = 4.0f;
		}

		// Width of a button as Theme::Button draws it
		float ButtonW(const char* a_label) { return Theme::ButtonLabelWidth(a_label) + S(44.0f); }

		// a button at the right edge of the current row
		bool RightButton(const char* a_label, float a_h, bool a_primary = false, bool a_enabled = true, float a_rightPad = 0.0f)
		{
			const float w = ButtonW(a_label);
			// (SameLine's offset counts from a group's or a table column's start: the window's x set after it instead)
			const float x = ImGui::GetContentRegionMax().x - w - a_rightPad;
			ImGui::SameLine();
			ImGui::SetCursorPosX(x);
			if (!a_enabled) {
				ImGui::BeginDisabled();
			}
			const bool r = Theme::Button(a_label, ImVec2(w, a_h), a_primary);
			if (!a_enabled) {
				ImGui::EndDisabled();
			}
			return r && a_enabled;
		}

		void Bar(float a_pct, float a_width, ImU32 a_col)
		{
			auto*        dl = ImGui::GetWindowDrawList();
			const ImVec2 a = ImGui::GetCursorScreenPos() + ImVec2(0, S(4.0f));
			const ImVec2 b = a + ImVec2(a_width, S(8.0f));
			dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 18), S(4.0f));
			dl->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * std::clamp(a_pct, 0.0f, 1.0f), b.y), a_col, S(4.0f));
			ImGui::Dummy(ImVec2(a_width, S(16.0f)));
		}

		// A raised glass card (as Hearthsworn's): dark, a faint light along the top, a hairline (gold when it matters)
		void Glass(ImDrawList* a_dl, ImVec2 a_a, ImVec2 a_b, bool a_gold)
		{
			const float r = (std::min)(S(10.0f), (a_b.x - a_a.x) * 0.5f);
			for (int i = 3; i >= 1; --i) {
				const float o = S(3.0f) * static_cast<float>(i);
				a_dl->AddRectFilled(ImVec2(a_a.x - o * 0.3f, a_a.y + o * 0.6f), ImVec2(a_b.x + o * 0.3f, a_b.y + o), IM_COL32(0, 0, 0, 34), r + o);
			}
			a_dl->AddRectFilled(a_a, a_b, IM_COL32(30, 30, 34, 238), r);
			a_dl->AddRectFilledMultiColor(ImVec2(a_a.x + r * 0.3f, a_a.y + 1.0f), ImVec2(a_b.x - r * 0.3f, a_a.y + S(36.0f)), IM_COL32(255, 255, 255, 12),
				IM_COL32(255, 255, 255, 12), IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
			a_dl->AddRect(a_a, a_b, a_gold ? Fade(Accent(), 0.75f) : IM_COL32(255, 255, 255, 30), r, 0, S(a_gold ? 1.4f : 1.0f));
		}

		// ------------------------------------------------------------ settings rows (as Hearthsworn's)
		float       g_setColX = 0.0f, g_setColW = 0.0f, g_setRowTop = 0.0f, g_setLeftBottom = 0.0f;
		const char* g_pendingSection = nullptr;

		bool SetRow(const char* a_label, const char* a_help)
		{
			if (g_pendingSection) {
				ImGui::Dummy(ImVec2(0, S(14.0f)));
				ImGui::SetCursorPosX(g_setColX);
				ImGui::BeginChild(g_pendingSection, ImVec2(g_setColW, S(30.0f)), 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
				Theme::SectionLabel(g_pendingSection);
				ImGui::EndChild();
				g_pendingSection = nullptr;
			}
			const float ctlX = g_setColX + g_setColW * 0.58f;
			g_setRowTop = ImGui::GetCursorPosY() + S(6.0f);
			ImGui::SetCursorPos(ImVec2(g_setColX, g_setRowTop));
			ImGui::BeginGroup();
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (ctlX - g_setColX) - S(28.0f));
			ImGui::TextUnformatted(a_label);
			if (a_help && *a_help) {
				Soft(a_help);
			}
			ImGui::PopTextWrapPos();
			ImGui::EndGroup();
			g_setLeftBottom = ImGui::GetCursorPosY();
			ImGui::SetCursorPos(ImVec2(ctlX, g_setRowTop + S(4.0f)));
			ImGui::BeginGroup();
			return true;
		}

		void SetRowEnd()
		{
			ImGui::EndGroup();
			ImGui::SetCursorPos(ImVec2(g_setColX, (std::max)(g_setLeftBottom, ImGui::GetCursorPosY()) + S(6.0f)));
			const ImVec2 q = ImGui::GetCursorScreenPos();
			ImGui::GetWindowDrawList()->AddLine(q, q + ImVec2(g_setColW, 0), IM_COL32(255, 255, 255, 14), S(1.0f));
			ImGui::Dummy(ImVec2(g_setColW, S(1.0f)));
		}

		// ------------------------------------------------------------ the pages
		const char* KindBlurb(sim::ShopKind a_k)
		{
			switch (a_k) {
			case sim::ShopKind::GeneralGoods: return Lang::T("A little of everything: food, tools, ingredients. Steady trade all day.");
			case sim::ShopKind::Alchemy: return Lang::T("Potions, poisons and ingredients. Adventurers pay well for a good draught.");
			case sim::ShopKind::Jewelry: return Lang::T("Rings, necklaces and gems. Few customers, deep purses: nobles come here.");
			case sim::ShopKind::Clothing: return Lang::T("Fine clothes and shoes. The well-to-do of the town are your trade.");
			case sim::ShopKind::Blacksmith: return Lang::T("Arms and armour, ore and ingots. Guards, sellswords and adventurers.");
			case sim::ShopKind::Tavern: return Lang::T("Food and drink, from late morning to the small hours. The busiest of all.");
			default: return "";
			}
		}

		const char* RepWord(float a_r)
		{
			if (a_r < 15) return Lang::T("Unknown");
			if (a_r < 35) return Lang::T("Known in town");
			if (a_r < 55) return Lang::T("Well thought of");
			if (a_r < 75) return Lang::T("Respected");
			if (a_r < 90) return Lang::T("Renowned");
			return Lang::T("Famous across the hold");
		}

		void DrawBuy()
		{
			auto*     player = RE::PlayerCharacter::GetSingleton();
			const int purse = player ? player->GetGoldAmount() : 0;
			Soft(Lang::F("You carry {gold} gold. A shop is built outdoors, where you look.", fmt::arg("gold", Gold(purse))));
			ImGui::Dummy(ImVec2(0, S(8.0f)));
			if (!EspIds::kGenerated) {
				ImGui::TextColored(kRed, "%s", Lang::T("Hearthshop.esp hasn't been built into this version yet."));
				return;
			}
			// cards, two to a row
			const float gap = S(18.0f);
			const float avail = ImGui::GetContentRegionAvail().x;
			const float cw = (avail - gap) * 0.5f, ch = S(132.0f);
			auto*       dl = ImGui::GetWindowDrawList();
			for (int k = 0; k < sim::kShopKinds; ++k) {
				const auto  kind = static_cast<sim::ShopKind>(k);
				const auto& p = sim::Profile(kind);
				const bool  taken = Shops::InteriorTaken(kind);
				if (k == 0) {
					Theme::SectionLabel(Lang::T("Shops, with a room inside"));
					ImGui::Dummy(ImVec2(0, S(4.0f)));
				}
				const int    col = (k < 6 ? k : k - 6) % 2;
				const ImVec2 start = ImGui::GetCursorScreenPos();
				const ImVec2 a(start.x + static_cast<float>(col) * (cw + gap), start.y);
				const ImVec2 b = a + ImVec2(cw, ch);
				const bool   can = !taken && purse >= Shops::Price(kind);
				Glass(dl, a, b, can);
				ImGui::PushID(k);
				// the name and what it's like, at the left
				ImGui::SetCursorScreenPos(a + ImVec2(S(18.0f), S(14.0f)));
				ImGui::BeginGroup();
				ImGui::PushFont(Theme::Label());
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Accent()), "%s", Lang::T(sim::KindName(kind)));
				ImGui::PopFont();
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + cw - S(190.0f));
				Soft(KindBlurb(kind));
				ImGui::PopTextWrapPos();
				ImGui::EndGroup();
				// the price, and the button, at the right
				const std::string price = Lang::F("{gold} gold", fmt::arg("gold", Gold(Shops::Price(kind))));
				const std::string upkeep = Lang::F("{gold} a day", fmt::arg("gold", p.upkeepPerDay));
				ImFont*           lf = Theme::Label();
				ImFont*           itf = Theme::Italic();
				dl->AddText(lf, lf->FontSize, ImVec2(b.x - S(18.0f) - lf->CalcTextSizeA(lf->FontSize, FLT_MAX, 0, price.c_str()).x, a.y + S(16.0f)), Accent(),
					price.c_str());
				dl->AddText(itf, itf->FontSize, ImVec2(b.x - S(18.0f) - itf->CalcTextSizeA(itf->FontSize, FLT_MAX, 0, upkeep.c_str()).x, a.y + S(42.0f)), Dim(),
					upkeep.c_str());
				const float bw = ButtonW(Lang::T("Owned"));
				ImGui::SetCursorScreenPos(ImVec2(b.x - S(18.0f) - bw, b.y - S(54.0f)));
				if (!can) {
					ImGui::BeginDisabled();
				}
				if (Theme::Button(taken ? Lang::T("Owned") : Lang::T("Buy"), ImVec2(bw, S(38.0f)), true) && can) {
					std::string why;
					if (Shops::StartBuying(kind, why)) {
						Close();
					} else {
						Flash(why);
					}
				}
				if (!can) {
					ImGui::EndDisabled();
				}
				ImGui::PopID();
				// the next row after the right-hand card (or the last of a group)
				const bool endOfRow = col == 1 || k == 5 || k == sim::kShopKinds - 1;
				ImGui::SetCursorScreenPos(ImVec2(start.x, endOfRow ? b.y + gap : start.y));
				if (endOfRow) {
					ImGui::Dummy(ImVec2(avail, 0));
				}
			}
		}

		void DrawBusiness(Shops::Shop& s)
		{
			if (!ImGui::BeginTable("##biz", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
				return;
			}
			ImGui::TableNextColumn();
			// ---- its name
			Theme::SectionLabel(Lang::T("Name"));
			{
				static int  s_for = -1;
				static char s_buf[41]{};
				if (s_for != s.id) {
					s_for = s.id;
					std::snprintf(s_buf, sizeof s_buf, "%s", s.name.c_str());
				}
				ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ButtonW(Lang::T("Rename")) - S(12.0f));
				const bool enter = ImGui::InputTextWithHint("##name", Lang::T("The shop's name"), s_buf, sizeof s_buf, ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::SameLine();
				const bool changed = std::string(s_buf) != s.name;
				if (!changed) {
					ImGui::BeginDisabled();
				}
				const bool click = Theme::Button(Lang::T("Rename"), ImVec2(ButtonW(Lang::T("Rename")), 0), true);
				if (!changed) {
					ImGui::EndDisabled();
				}
				if ((enter || click) && changed) {
					std::string n = s_buf;
					while (!n.empty() && n.back() == ' ') {
						n.pop_back();
					}
					while (!n.empty() && n.front() == ' ') {
						n.erase(n.begin());
					}
					if (n.empty()) {
						Flash(Lang::T("A shop needs a name"));
						std::snprintf(s_buf, sizeof s_buf, "%s", s.name.c_str());
					} else {
						Shops::AddLog(s, Lang::F("Renamed from {name}", fmt::arg("name", s.name)), 0);
						s.name = n;
						Shops::NameDoor(s);
						std::snprintf(s_buf, sizeof s_buf, "%s", s.name.c_str());
					}
				}
				Soft(Lang::T("Shown in the ledger, on its doors and in the notes in the corner."));
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- prices
			Theme::SectionLabel(Lang::T("Prices"));
			{
				const float fair = sim::Profile(s.kind).suggestedMarkup;
				float       pct = s.state.markup * 100.0f;
				if (Theme::SliderFloat("##markup", &pct, 50.0f, 300.0f, Lang::T("%.0f%% of value"), ImGui::GetContentRegionAvail().x - ButtonW(Lang::T("Fair")) - S(12.0f))) {
					s.state.markup = std::round(pct) / 100.0f;
				}
				ImGui::SameLine();
				if (Theme::Button(Lang::T("Fair"), ImVec2(ButtonW(Lang::T("Fair")), 0))) {
					s.state.markup = fair;
				}
				const float appeal = sim::PriceAppeal(s.state);
				const char* word = appeal > 1.4f ? Lang::T("A bargain: crowds, thin profit") : appeal > 0.95f ? Lang::T("Fair: the town's price") :
				                   appeal > 0.5f ? Lang::T("Dear: fewer will buy") : Lang::T("Gouging: hardly anyone will buy");
				Soft(Lang::F("{verdict} (fair is {percent}%)", fmt::arg("verdict", word), fmt::arg("percent", static_cast<int>(std::round(fair * 100.0f)))));
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- customers at once (this shop's own)
			Theme::SectionLabel(Lang::T("Customers at Once"));
			s.maxAtOnce = (std::min)(s.maxAtOnce, Shops::MaxAtOnceCap(s.kind));
			Theme::SliderInt("##atonce", &s.maxAtOnce, 0, Shops::MaxAtOnceCap(s.kind), s.maxAtOnce == 0 ? Lang::T("Nobody comes in") : s.maxAtOnce == 1 ? Lang::T("1 at a time") : Lang::T("%d at a time"),
				ImGui::GetContentRegionAvail().x);
			Soft(Lang::T("How many people can be inside at the same time."));
			if (s.maxAtOnce > Shops::RecommendedAtOnce(s.kind)) {
				Soft(Lang::F("More than the {count} this shop takes well: customers may get in each other's way or stuck.", fmt::arg("count", Shops::RecommendedAtOnce(s.kind))));
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- at the counter (this shop's own)
			ImGui::Checkbox(Lang::T("Serve them yourself"), &s.serveYourself);
			Soft(Lang::T("With you here and no hand at work, customers wait at the counter for you to serve them."));
			ImGui::Checkbox(Lang::T("Take orders"), &s.takeOrders);
			Soft(Lang::T("Now and then a customer asks for something you don't have out: bring it from your pack within a week for a good price."));
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- the ground round it (this shop's own)
			if (Terrain::Active() && Config::Get().shapeGround) {
				Theme::SectionLabel(Lang::T("Ground Around It"));
				float m = s.groundReach / 70.0f;  // (70 units to a metre)
				if (Theme::SliderFloat("##groundreach", &m, 0.0f, Shops::kMaxGroundReach / 70.0f,
						m < 0.05f ? Lang::T("Only under the building") : Lang::T("Eased into the land over %.1f m"), ImGui::GetContentRegionAvail().x)) {
					s.groundReach = std::clamp(std::round(m * 10.0f) / 10.0f * 70.0f, 0.0f, Shops::kMaxGroundReach);
				}
				Soft(Lang::T("Level with the door under the shop and 2.5 m all round it, then sloped back into the land by this far past its walls, and no further. "
					 "Changes show the next time the area loads."));
				ImGui::Dummy(ImVec2(0, S(10.0f)));
			}
			// ---- reputation
			Theme::SectionLabel(Lang::T("Reputation"));
			Strong(RepWord(s.state.reputation));
			Bar(s.state.reputation / 100.0f, ImGui::GetContentRegionAvail().x, Fade(Accent(), 0.85f));
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- the till
			Theme::SectionLabel(Lang::T("The Till"));
			ImGui::AlignTextToFramePadding();
			ImGui::PushFont(Theme::Label());
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Accent()), Lang::T("%s gold"), Gold(s.till).c_str());
			ImGui::PopFont();
			// how much to take: all of it to start with, or less (some left to pay the rent and the hand from)
			static std::map<int, int> s_take;  // shop -> gold chosen (all of it till you move the slider)
			auto       it = s_take.find(s.id);
			int        take = it == s_take.end() ? s.till : (std::min)(it->second, s.till);
			const bool can = s.till > 0;  // (from anywhere)
			if (RightButton(Lang::T("Collect"), S(36.0f), true, can && take > 0)) {
				Shops::Collect(s, take);
				s_take.erase(s.id);  // (next time: all of it again)
			}
			if (can) {
				const float allW = ButtonW(Lang::T("All"));
				if (Theme::SliderInt("##take", &take, 0, s.till, Lang::T("%d gold"), ImGui::GetContentRegionAvail().x - allW - S(12.0f))) {
					s_take[s.id] = take;
				}
				ImGui::SameLine();
				if (Theme::Button(Lang::T("All"), ImVec2(allW, 0))) {
					s_take.erase(s.id);
				}
				Soft(Lang::T("Ctrl+click the slider to type an amount."));
			}
			// how much to put in, from your purse (for the rent and wages when trade is slow)
			{
				static std::map<int, int> s_put;  // shop -> gold chosen
				auto*      player = RE::PlayerCharacter::GetSingleton();
				const int  purse = player ? static_cast<int>(player->GetGoldAmount()) : 0;
				auto       pit = s_put.find(s.id);
				int        put = (std::min)(pit == s_put.end() ? 100 : pit->second, purse);
				if (purse > 0) {
					if (RightButton(Lang::T("Put in"), S(36.0f), false, put > 0)) {
						Shops::PutIn(s, put);
						s_put.erase(s.id);
					}
					if (Theme::SliderInt("##put", &put, 0, purse, Lang::T("%d gold"), ImGui::GetContentRegionAvail().x)) {
						s_put[s.id] = put;
					}
				}
			}
			Soft(Lang::F("Rent and taxes: {gold} gold a day it's open, taken from the till.", fmt::arg("gold", sim::Profile(s.kind).upkeepPerDay)));
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- trade
			Theme::SectionLabel(Lang::T("Trade"));
			Soft(Lang::F("Deals in {goods}.", fmt::arg("goods", Lang::T(sim::TradeName(s.kind)))));
			ImGui::TextUnformatted(Lang::F("Today: {count} sold for {gold} gold", fmt::arg("count", s.soldToday), fmt::arg("gold", Gold(s.goldToday))).c_str());
			ImGui::TextUnformatted(Lang::F("In all: {count} sold for {gold} gold", fmt::arg("count", s.soldTotal), fmt::arg("gold", Gold(s.goldTotal))).c_str());
			ImGui::TextUnformatted(Lang::F("Customers: {count}", fmt::arg("count", s.visitorsTotal)).c_str());
			if (Shops::Current() == &s) {
				ImGui::TextUnformatted(Lang::F("In the shop now: {count}", fmt::arg("count", Customers::InShop())).c_str());
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			// ---- hired hands
			Theme::SectionLabel(Lang::T("Hired Hands"));
			if (s.hires.empty()) {
				Soft(Lang::T("Nobody yet. A hand keeps the hours, serves while you're away (more trade) and, while you're in, stands the "
				     "Hired Counter and carries goods from storage (a chest, a barrel) to the shelves. Paid from the till for each day it's open."));
			}
			for (const auto& h : std::vector<Shops::Shop::Hire>(s.hires)) {
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted((h.owed > 0 ? Lang::F("{name}  (owed {gold})", fmt::arg("name", Staff::NameOf(h.actor)), fmt::arg("gold", h.owed)) :
				               Staff::NameOf(h.actor)).c_str());
				ImGui::SameLine();
				ImGui::PushID(static_cast<int>(h.actor));
				// (their day's pay: 100 to 500 gold, by tens)
				int wage = std::clamp(h.wage, Staff::kWageMin, Staff::kWageMax) / 10;
				ImGui::SetNextItemWidth(S(220.0f));
				if (ImGui::SliderInt("##wage", &wage, Staff::kWageMin / 10, Staff::kWageMax / 10, Lang::F("{gold} gold a day", fmt::arg("gold", wage * 10)).c_str())) {
					Staff::SetWage(s, h.actor, wage * 10);
				}
				ImGui::SameLine();
				if (h.owed > 0) {
					if (Theme::Button(Lang::F("Pay {gold} owed", fmt::arg("gold", h.owed)).c_str(), ImVec2(0, S(30.0f)))) {
						if (std::string why; !Staff::PayOwed(s, h.actor, why)) {
							World::Notify(why);
						}
					}
					ImGui::SameLine();
				}
				static RE::FormID s_confirmGo = 0;
				const bool        sure = s_confirmGo == h.actor;
				if (Theme::Button(sure ? Lang::T("Sure? Let go") : Lang::T("Let go"), ImVec2(0, S(30.0f)), sure)) {
					if (sure) {
						Staff::LetGo(s, h.actor);
						s_confirmGo = 0;
					} else {
						s_confirmGo = h.actor;
					}
				}
				ImGui::PopID();
			}
			std::string notReady;
			if (s.hires.empty() && !s.packed && !Staff::ReadyForHand(s, notReady)) {
				Soft(notReady.c_str());
			} else if (static_cast<int>(s.hires.size()) < Staff::kMaxHires && !s.packed) {
				static double s_listAt = -1.0;
				static int    s_listShop = 0;
				static std::vector<Staff::Candidate> s_list;
				if (s_listShop != s.id || ImGui::GetTime() - s_listAt > 2.0) {
					s_list = Staff::Candidates(s);
					s_listAt = ImGui::GetTime();
					s_listShop = s.id;
				}
				if (s_list.empty()) {
					Soft(Lang::T("Nobody near you to take on: hire someone where they are (not guards, not anyone with a trade of their own, not on a quest)."));
				} else {
					Soft(Lang::T("Near you:"));
					for (const auto& c : s_list) {
						ImGui::PushID(static_cast<int>(c.actor) + 7);
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(c.name.c_str());
						ImGui::SameLine();
						if (Theme::Button(Lang::T("Hire"), ImVec2(0, S(30.0f)), true)) {
							std::string why;
							if (!Staff::Hire(s, c.actor, why)) {
								Flash(why);
							}
							s_listAt = -1.0;
						}
						ImGui::PopID();
					}
				}
			}
			// ---- the tavern's bard
			if (s.kind == sim::ShopKind::Tavern) {
				ImGui::Dummy(ImVec2(0, S(10.0f)));
				Theme::SectionLabel(Lang::T("The bard"));
				Soft(Lang::F("{gold} gold a day it's open, from the till: they play and sing while you're in", fmt::arg("gold", Bard::kWage)).c_str());
				for (int i = 0; i < static_cast<int>(std::size(EspIds::kBards)); ++i) {
					const auto& b = EspIds::kBards[i];
					if (!b.npc) {
						continue;
					}
					ImGui::PushID(1000 + i);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(fmt::format("{}  -  {}, {}{}", b.name, Lang::T(b.people), b.female ? Lang::T("Female") : Lang::T("Male"),
						s.bard == i ? std::string("  (") + Lang::T("Playing here") + ")" : std::string())
											   .c_str());
					ImGui::SameLine();
					if (s.bard == i) {
						if (Theme::Button(Lang::T("Let go"), ImVec2(0, S(30.0f)))) {
							Bard::LetGo(s);
						}
					} else if (Theme::Button(Lang::T("Hire"), ImVec2(0, S(30.0f)), true)) {
						if (std::string why; !Bard::Hire(s, i, why)) {
							Flash(why);
						}
					}
					ImGui::PopID();
				}
				// ---- the tavern's cook
				ImGui::Dummy(ImVec2(0, S(10.0f)));
				Theme::SectionLabel(Lang::T("The cook"));
				Soft(Lang::F("{gold} gold a day it's open, from the till: they keep the kitchen, and sell you food and drink", fmt::arg("gold", Cook::kWage)).c_str());
				for (int i = 0; i < static_cast<int>(std::size(EspIds::kCooks)); ++i) {
					const auto& c = EspIds::kCooks[i];
					if (!c.npc) {
						continue;
					}
					ImGui::PushID(2000 + i);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(fmt::format("{}  -  {}, {}{}", c.name, Lang::T(c.people), c.female ? Lang::T("Female") : Lang::T("Male"),
						s.cook == i ? std::string("  (") + Lang::T("Cooking here") + ")" : std::string())
											   .c_str());
					ImGui::SameLine();
					if (s.cook == i) {
						if (Theme::Button(Lang::T("Let go"), ImVec2(0, S(30.0f)))) {
							Cook::LetGo(s);
						}
					} else if (Theme::Button(Lang::T("Hire"), ImVec2(0, S(30.0f)), true)) {
						if (std::string why; !Cook::Hire(s, i, why)) {
							Flash(why);
						}
					}
					ImGui::PopID();
				}
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			Theme::SectionLabel(Lang::T("The Building"));
			if (s.packed) {
				Soft(Lang::T("Packed away: no trade and no rent until it's set up again. Everything in it is kept."));
				if (Theme::Button(Lang::T("Set it up here"), ImVec2(0, S(38.0f)), true)) {
					if (Placement::MoveShop(s.id)) {
						Close();
					}
				}
			} else {
				Soft(Lang::T("Move it now, or pick it up to set up somewhere else later. The room inside stays as you left it."));
				if (Theme::Button(Lang::T("Move it"), ImVec2(0, S(38.0f)))) {
					if (Placement::MoveShop(s.id)) {
						Close();
					}
				}
				ImGui::SameLine();
				static int s_confirmPack = 0;
				const bool confirm = s_confirmPack == s.id;
				if (Theme::Button(confirm ? Lang::T("Sure? Pick it up") : Lang::T("Pick it up"), ImVec2(0, S(38.0f)), confirm)) {
					if (confirm) {
						std::string why;
						if (!Shops::Pack(s, why)) {
							Flash(why);
						}
						s_confirmPack = 0;
					} else {
						s_confirmPack = s.id;
					}
				}
			}

			ImGui::TableNextColumn();
			// ---- the shelves
			Theme::SectionLabel(Lang::T("On the Shelves"));
			{
				std::vector<Shops::Stack> stacks;
				const auto                stock = Shops::Stock(s, stacks);
				int                       byCat[sim::kItemCats]{};
				int                       total = 0;
				for (const auto& it : stock) {
					byCat[static_cast<int>(it.cat)] += it.count;
					total += it.count;
				}
				// goods put out that this shop doesn't deal in: not for sale here (a shop sells only its own trade)
				std::map<std::string, int> offTrade;
				int                        offCount = 0;
				for (const auto& g : s.goods) {
					auto* r = World::ByID(g.ref);
					auto* item = r && !r->IsDisabled() ? r->GetBaseObject() : nullptr;
					if (item && !sim::Sells(s.kind, Shops::CatOf(item))) {
						++offTrade[sim::CatName(Shops::CatOf(item))];
						++offCount;
					}
				}
				if (!Goods::HasShopChest(s)) {
					Soft(Lang::T("Place a Shop Chest (Furniture > Storage): your goods come from it, and other chests stay yours."));
				}
				if (total == 0) {
					ImGui::TextColored(kRed, offCount ? Lang::T("Nothing this shop sells!") : Lang::T("Nothing! Nobody stops at bare shelves."));
					if (!offCount) {
						Soft(Lang::T("Put goods out from the workshop bar's Goods: on shelves, tables and in cases."));
					}
				} else {
					for (int c = 0; c < sim::kItemCats; ++c) {
						if (byCat[c]) {
							ImGui::TextUnformatted(Lang::T(sim::CatName(static_cast<sim::ItemCat>(c))));
							const std::string n = std::to_string(byCat[c]);
							{
								const float rx = ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(n.c_str()).x;
								ImGui::SameLine();
								ImGui::SetCursorPosX(rx);
							}
							ImGui::TextUnformatted(n.c_str());
						}
					}
					Soft(Lang::F("What your customers came for: {percent}%", fmt::arg("percent", static_cast<int>(sim::Variety(s.kind, stock) * 100.0f))));
				}
				if (offCount) {
					std::string kinds;
					for (const auto& [k, n] : offTrade) {
						kinds += fmt::format("{}{} ({})", kinds.empty() ? "" : ", ", Lang::TS(k), n);
					}
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextColored(kRed, "%s", Lang::F("{things} on the shelves won't sell here. A {kind} only sells {goods}.", fmt::arg("things", kinds),
						fmt::arg("kind", Lang::T(sim::KindName(s.kind))), fmt::arg("goods", Lang::T(sim::TradeName(s.kind)))).c_str());
					ImGui::PopTextWrapPos();
				}
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			if (!s.orders.empty()) {
				// what customers asked for: brought from your pack
				Theme::SectionLabel(Lang::T("Orders"));
				const double now = World::Hours();
				for (const auto& o : s.orders) {
					auto*       item = RE::TESForm::LookupByID<RE::TESBoundObject>(o.item);
					const char* nm = item ? item->GetName() : "";
					const int   left = static_cast<int>(std::ceil((std::max)(0.0, o.due - now)));
					ImGui::PushID(o.id);
					ImGui::TextUnformatted(Lang::F("{what} for {name}: {gold} gold", fmt::arg("what", o.count > 1 ? fmt::format("{} x {}", o.count, nm) : std::string(nm)),
						fmt::arg("name", o.who), fmt::arg("gold", o.pay)).c_str());
					Soft(left >= 36 ? Lang::F("{count} days left", fmt::arg("count", (left + 12) / 24)) : Lang::F("{count} hours left", fmt::arg("count", left)));
					bool gone = false;
					if (Theme::Button(Lang::T("Hand it over"))) {
						std::string why;
						if (!Shops::FillOrder(s, o.id, why)) {
							World::Notify(why);
						} else {
							RE::PlaySound("ITMGoldUp");
						}
						gone = true;
					}
					ImGui::SameLine();
					if (!gone && Theme::Button(Lang::T("Turn it down"))) {
						Shops::DropOrder(s, o.id);
						gone = true;
					}
					ImGui::PopID();
					if (gone) {
						break;  // (the list changed)
					}
				}
				ImGui::Dummy(ImVec2(0, S(10.0f)));
			}
			if (Config::Get().flyers) {
				// flyers: printed here, handed to people round the land (talk to them: "Give a flyer")
				Theme::SectionLabel(Lang::T("Flyers"));
				Soft(Lang::F("{count} on you; {people} people have one. Trade +{percent}% from word of mouth.", fmt::arg("count", Flyers::InPack(s)),
					fmt::arg("people", s.known.size()), fmt::arg("percent", static_cast<int>(std::round((Shops::WordOfMouth(s) - 1.0f) * 100.0f)))));
				for (const auto& r : s.reach) {
					if (Shops::Reached(r)) {
						Soft(Lang::F("{place}: {count} handed out", fmt::arg("place", Shops::PlaceName(r.loc)), fmt::arg("count", r.given)));
					}
				}
				if (Theme::Button(Lang::F("Print 10 ({gold} gold)", fmt::arg("gold", 10 * Config::Get().flyerPrice)).c_str())) {
					if (std::string why; !Flyers::Print(s, 10, why)) {
						World::Notify(why);
					} else {
						RE::PlaySound("ITMBookPageTurnForwardSD");
					}
				}
				Soft(Lang::T("Talk to people and choose \"Give a flyer\": they take one, and the word goes round where they are."));
				ImGui::Dummy(ImVec2(0, S(10.0f)));
			}
			if (!s.bestSellers.empty()) {
				Theme::SectionLabel(Lang::T("Best Sellers"));
				std::vector<std::pair<std::string, int>> best(s.bestSellers.begin(), s.bestSellers.end());
				std::sort(best.begin(), best.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
				for (std::size_t i = 0; i < (std::min)(best.size(), static_cast<std::size_t>(5)); ++i) {
					ImGui::TextUnformatted(best[i].first.c_str());
					const std::string n = fmt::format("x{}", best[i].second);
					{
						const float rx = ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(n.c_str()).x;
						ImGui::SameLine();
						ImGui::SetCursorPosX(rx);
					}
					ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Accent()), "%s", n.c_str());
				}
				ImGui::Dummy(ImVec2(0, S(10.0f)));
			}
			ImGui::EndTable();
		}

		// a piece's name: the one you gave it, else the catalog's, else the game's
		std::string NameOf(RE::TESObjectREFR* a_r)
		{
			if (!a_r) {
				return Lang::T("Piece");
			}
			for (const auto& s : Shops::All()) {
				if (const auto it = s.names.find(a_r->GetFormID()); it != s.names.end() && !it->second.empty()) {
					return it->second;
				}
			}
			auto* b = a_r->GetBaseObject();
			if (b) {
				for (const auto& e : EspIds::kCatalog) {
					if (e.id && b->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id)) && e.name && *e.name) {
						return Lang::T(e.name);
					}
				}
			}
			const char* n = b ? b->GetName() : nullptr;
			return n && *n ? n : Lang::T("Piece");
		}

		RE::FormID g_renaming = 0;  // the piece being renamed on the Furnish page
		char       g_renameBuf[48]{};

		// a_canMove: false for a piece on the other side of the door (Move keeps it where it's filed: the room or the yard)
		void PieceRow(RE::FormID a_id, const std::string& a_label, const std::string& a_detail, bool a_canMove = true)
		{
			ImGui::PushID(static_cast<int>(a_id));
			const float h = S(34.0f);
			// the row's own right edge (in the page's column: the window's edge was off past it, the buttons unseen)
			const float rowX = ImGui::GetCursorPosX(), rowR = rowX + ImGui::GetContentRegionAvail().x;
			auto        rightButton = [&](const char* a_text, bool a_primary, float a_pad) {
                const float w = ButtonW(a_text);
                ImGui::SameLine();
                ImGui::SetCursorPosX(rowR - w - a_pad);
                return Theme::Button(a_text, ImVec2(w, h), a_primary);
			};
			ImGui::AlignTextToFramePadding();
			if (g_renaming == a_id) {
				// its name, typed: Enter or Save keeps it, empty gives it back its own
				ImGui::SetNextItemWidth(S(260.0f));
				const bool enter = ImGui::InputTextWithHint("##piece", Lang::T("Its name"), g_renameBuf, sizeof g_renameBuf, ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::SameLine();
				const bool save = Theme::Button(Lang::T("Save"), ImVec2(ButtonW(Lang::T("Save")), 0), true);
				ImGui::SameLine();
				const bool cancel = Theme::Button(Lang::T("Cancel"), ImVec2(ButtonW(Lang::T("Cancel")), 0));
				if (enter || save) {
					std::string n = g_renameBuf;
					while (!n.empty() && n.back() == ' ') {
						n.pop_back();
					}
					while (!n.empty() && n.front() == ' ') {
						n.erase(n.begin());
					}
					if (auto* s = Shops::Furnishing()) {  // (in the yard outside too)
						if (n.empty()) {
							s->names.erase(a_id);
						} else {
							s->names[a_id] = n;
						}
					}
					g_renaming = 0;
				} else if (cancel) {
					g_renaming = 0;
				}
				ImGui::PopID();
				return;
			}
			ImGui::TextUnformatted(a_label.c_str());
			if (!a_detail.empty()) {
				ImGui::SameLine();
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Dim()), "%s", a_detail.c_str());
			}
			const bool  confirm = g_confirmRemove == a_id;
			const float rw = ButtonW(confirm ? Lang::T("Sure?") : Lang::T("Remove"));
			if (rightButton(confirm ? Lang::T("Sure?") : Lang::T("Remove"), confirm, 0.0f)) {
				if (confirm) {
					Placement::RemovePiece(a_id);
					g_confirmRemove = 0;
				} else {
					g_confirmRemove = a_id;
				}
			}
			const float mw = ButtonW(Lang::T("Move"));
			if (!a_canMove) {
				ImGui::BeginDisabled();
			}
			if (rightButton(Lang::T("Move"), false, rw + S(8.0f)) && a_canMove) {
				if (Placement::MovePiece(a_id)) {
					Close();
				}
			}
			if (!a_canMove) {
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("%s", Shops::Current() ? Lang::T("Go outside, into the yard, to move it") : Lang::T("Go inside to move it"));
				}
				ImGui::EndDisabled();
			}
			if (rightButton(Lang::T("Rename"), false, rw + mw + S(16.0f))) {
				g_renaming = a_id;
				std::snprintf(g_renameBuf, sizeof g_renameBuf, "%s", a_label.c_str());
			}
			ImGui::PopID();
		}

		void DrawFurnish(Shops::Shop& s)
		{
			std::string why;
			bool        outside = false;
			if (Shops::Furnishing(&outside) != &s) {
				Soft(Lang::T("Go to the shop (inside it, or in its yard outside) to furnish it."));
				return;
			}
			if (!Placement::CanFurnish(&why)) {
				ImGui::TextColored(kRed, "%s", why.c_str());
				return;
			}
			if (!outside && Placement::LayoutBlocked()) {
				ImGui::TextColored(kRed, Lang::T("Customers may not reach the counter or every shelf from the door: they'll look from where they can."));
				ImGui::Dummy(ImVec2(0, S(6.0f)));
			}
			if (!ImGui::BeginTable("##furnish", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
				return;
			}
			ImGui::TableNextColumn();
			Theme::SectionLabel(Lang::T("Add"));
			{
				const auto& k = Config::Get();
				Soft(k.workshopKey > 0 ?
				         Lang::F("Press {key} in your shop for the workshop bar: cards along the bottom of the screen while you walk about. "
							 "Left / Right pick, Up opens a group or takes the piece out, click puts it down. Look at a piece and press your "
							 "activate key to pick it up, Delete to put it away.", fmt::arg("key", Config::KeyName(k.workshopKey))) :
				         std::string(Lang::T("The workshop bar: cards along the bottom of the screen while you walk about (give it a key in Settings).")));
				ImGui::Dummy(ImVec2(0, S(6.0f)));
				if (Theme::Button(Lang::T("Open the workshop bar"), ImVec2(ButtonW(Lang::T("Open the workshop bar")), 0), true)) {
					Close();
					Workshop::Open();
				}
			}

			ImGui::TableNextColumn();
			if (const auto looked = Placement::LookedAtWhenOpened(); looked && World::ByID(looked)) {
				Theme::SectionLabel(Lang::T("You were looking at"));
				PieceRow(looked, NameOf(World::ByID(looked)), "");
				ImGui::Dummy(ImVec2(0, S(10.0f)));
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			// one list: the pieces still there, nearest first, each with how far off it is
			auto list = [&](const std::vector<RE::FormID>& a_ids, const char* a_title, const char* a_none, bool a_canMove) {
				std::vector<RE::FormID> pieces;
				for (const auto id : a_ids) {
					if (World::ByID(id)) {
						pieces.push_back(id);
					}
				}
				Theme::SectionLabel(fmt::format("{} \xC2\xB7 {}", a_title, pieces.size()).c_str());
				if (player) {
					const auto pp = player->GetPosition();
					std::sort(pieces.begin(), pieces.end(), [&](RE::FormID a, RE::FormID b) {
						return World::ByID(a)->GetPosition().GetDistance(pp) < World::ByID(b)->GetPosition().GetDistance(pp);
					});
				}
				if (pieces.empty()) {
					Soft(a_none);
				}
				for (const auto id : pieces) {
					auto*       r = World::ByID(id);
					const float m = player ? r->GetPosition().GetDistance(player->GetPosition()) / 70.0f : 0.0f;  // ~70 units a metre
					PieceRow(id, NameOf(r), fmt::format("{:.0f} m", m), a_canMove);
				}
			};
			// where you stand first: the yard's pieces outside, the room's inside
			if (outside) {
				list(s.yard, Lang::T("Outside, in the Yard"), Lang::T("Nothing out here yet. Furniture, decor and lights can go anywhere inside the yard's edge."), true);
				ImGui::Dummy(ImVec2(0, S(10.0f)));
				list(s.furniture, Lang::T("Placed Furniture (inside)"), Lang::T("Nothing inside yet."), false);
			} else {
				list(s.furniture, Lang::T("Placed Furniture"), Lang::T("Nothing yet. Place a shelf and a counter to start."), true);
				if (!s.yard.empty()) {
					ImGui::Dummy(ImVec2(0, S(10.0f)));
					list(s.yard, Lang::T("Outside, in the Yard"), "", false);
				}
			}
			ImGui::EndTable();
		}

		void KeyRow(const char* a_label, const char* a_help, int& a_key)
		{
			if (!SetRow(a_label, a_help)) {
				return;
			}
			const bool waiting = g_binding == &a_key;
			ImGui::PushID(a_label);
			ImGui::AlignTextToFramePadding();
			const float x0 = ImGui::GetCursorPosX();
			if (waiting) {
				ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Accent()), Lang::T("Press a key..."));
			} else {
				ImGui::PushFont(Theme::Label());
				ImGui::TextUnformatted(Config::KeyName(a_key));
				ImGui::PopFont();
			}
			ImGui::SameLine();
			ImGui::SetCursorPosX(x0 + S(150.0f));  // (SameLine's offset counts from the row's group: it had gone off the page)
			if (Theme::Button(waiting ? Lang::T("Cancel") : Lang::T("Bind"), ImVec2(ButtonW(Lang::T("Cancel")), 0))) {
				g_binding = waiting ? nullptr : &a_key;
			}
			if (!waiting) {
				ImGui::SameLine();
				if (a_key <= 0) {
					ImGui::BeginDisabled();
				}
				if (Theme::Button(Lang::T("Unbind"), ImVec2(ButtonW(Lang::T("Unbind")), 0)) && a_key > 0) {
					a_key = 0;
					Config::Save();
				}
				if (a_key <= 0) {
					ImGui::EndDisabled();
				}
			}
			ImGui::PopID();
			SetRowEnd();
		}

		// the Controls tab: every key, rebindable
		void DrawControls()
		{
			auto&       v = Config::Edit();
			const float avail = ImGui::GetContentRegionAvail().x;
			g_setColW = (std::min)(avail, S(960.0f));
			g_setColX = ImGui::GetCursorPosX() + (std::max)(0.0f, (avail - g_setColW) * 0.5f);
			g_pendingSection = Lang::T("Keys");  // (its own tab: Controls)
			for (const auto& k : Ledger::Keys()) {
				KeyRow(Lang::T(k.label), Lang::T(k.help), v.*k.field);
			}
		}

		void DrawSettings()
		{
			auto&       v = Config::Edit();
			bool        c = false;
			const float avail = ImGui::GetContentRegionAvail().x;
			g_setColW = (std::min)(avail, S(960.0f));
			g_setColX = ImGui::GetCursorPosX() + (std::max)(0.0f, (avail - g_setColW) * 0.5f);
			const float ctlW = g_setColW * 0.40f;
			auto        sliderF = [&](const char* a_id, float* a_v, float a_min, float a_max, const char* a_fmt) {
                c |= Theme::SliderFloat(a_id, a_v, a_min, a_max, a_fmt, ctlW);
                SetRowEnd();
			};
			auto toggle = [&](const char* a_id, bool* a_v) {
				c |= Theme::Toggle(a_id, a_v);
				SetRowEnd();
			};

			g_pendingSection = Lang::T("Customers");  // (how many at once: each shop's own, on its Business page)
			if (SetRow(Lang::T("How often they come"), Lang::T("On top of the shop's own trade: its kind, reputation, prices and stock."))) {
				sliderF("##arr", &v.arrivalScale, 0.0f, 5.0f, "x%.2f");
			}
			if (SetRow(Lang::T("Time at each shelf"), Lang::T("How long a customer looks before deciding."))) {
				sliderF("##browse", &v.browseSeconds, 1.0f, 30.0f, "%.0f s");
			}
			if (SetRow(Lang::T("Chatter"), Lang::T("Customers and your hand talk, in their own voices and the game's own lines: the hand's greeting at the counter, a goodbye."))) {
				toggle("##chatter", &v.customerChatter);
			}
			if (SetRow(Lang::T("Town radius"), Lang::T("How far from the shop's door people are taken from."))) {
				sliderF("##radius", &v.searchRadius, 1000.0f, 200000.0f, "%.0f");
			}
			if (SetRow(Lang::T("Essential people shop too"), Lang::T("Anyone on a quest never does."))) {
				toggle("##ess", &v.allowEssential);
			}
			if (SetRow(Lang::T("Who comes in"), Lang::T("Everyone, only women, or only men (the trade while you're away is the same)."))) {
				const char* whoNames[] = { Lang::T("Everyone"), Lang::T("Women"), Lang::T("Men") };
				for (int i = 0; i < 3; ++i) {
					if (i) {
						ImGui::SameLine();
					}
					if (Theme::Chip(whoNames[i], v.customerSex == i)) {
						v.customerSex = i;
						c = true;
					}
				}
				SetRowEnd();
			}

			g_pendingSection = Lang::T("Trade");
			if (SetRow(Lang::T("Gold from each sale"), Lang::T("x the price each sale makes."))) {
				sliderF("##sell", &v.sellScale, 0.25f, 10.0f, "x%.2f");
			}
			if (SetRow(Lang::T("What shops cost"), Lang::T("To buy: the usual price, twice it, or three times."))) {
				const char* xNames[] = { "x1", "x2", "x3" };
				for (int i = 0; i < 3; ++i) {
					if (i) {
						ImGui::SameLine();
					}
					if (Theme::Chip(xNames[i], v.shopPrice == i + 1)) {
						v.shopPrice = i + 1;
						c = true;
					}
				}
				SetRowEnd();
			}
			if (SetRow(Lang::T("Daily rent and taxes"), Lang::T("Taken from the till for each day a shop was open (an hour's enough); short, and the shop's good name suffers. Shut all day: no rent, no wages."))) {
				toggle("##upkeep", &v.upkeep);
			}
			if (SetRow(Lang::T("A note for every sale"), Lang::T("\"Ysolda bought 2 Sweetrolls (6 gold)\" in the corner while you're there."))) {
				toggle("##toasts", &v.toasts);
			}

			g_pendingSection = Lang::T("Placing things");
			if (SetRow(Lang::T("Turn step"), Lang::T("Each click of the mouse wheel or the turn keys."))) {
				sliderF("##step", &v.rotateStep, 5.0f, 90.0f, Lang::T("%.0f degrees"));
			}
			if (SetRow(Lang::T("Furniture distance"), Lang::T("How far in front of you a piece appears."))) {
				sliderF("##fd", &v.placeDistance, 100.0f, 800.0f, "%.0f");
			}
			if (SetRow(Lang::T("Shop distance"), Lang::T("How far in front of you a shop appears (its near side; 700 is 10 m). The mouse wheel while placing, too."))) {
				sliderF("##bd", &v.buildDistance, 300.0f, 3000.0f, "%.0f");
			}
			if (SetRow(Lang::T("Snap furniture to a grid"), Lang::T("8 units and 15 degrees, so pieces line up."))) {
				toggle("##snap", &v.snap);
			}
			if (SetRow(Lang::T("Controller"), Lang::T("A controller works the workshop bar and placing things (its buttons: Guide > Keys). Back held a moment opens this ledger; a tap of it is still the game's Wait."))) {
				toggle("##pad", &v.pad);
			}
			if (SetRow(Lang::T("Furniture costs materials"), Lang::T("Furniture costs materials to build, as Hearthfire's does: sawn logs and nails, iron, stone, clay, glass, linen and leather, hinges and locks. From your pack; given back when a piece is put away. Natural things and small clutter are free."))) {
				toggle("##materials", &v.materials);
			}
			if (SetRow(Lang::T("Yard size"), Lang::T("Outside, round each shop: how far out each way from its middle you can furnish (900 is 12.5 m: 25 m across), and always 4 m past its walls. Right up to the building and on it."))) {
				sliderF("##yard", &v.yardSize, 600.0f, 5000.0f, "%.0f");
			}
			if (SetRow(Lang::T("Show the yard's edge"), Lang::T("While you furnish outside: a line on the ground round the square you can build in."))) {
				toggle("##showyard", &v.showYard);
			}
			if (SetRow(Lang::T("Shape the ground to shops"), Terrain::Active() ? Lang::T("Under a shop the ground is level with its door, and blends into the land around it (each shop's Business page: how far, up to 5 m): no floating, no hill through the floor.") :
			                                                             Lang::T("Off: this game version's ground loading wasn't recognised (see Hearthshop.log)."))) {
				toggle("##shape", &v.shapeGround);
			}
			if (SetRow(Lang::T("Settle the ground right away"), Lang::T("After placing, moving or packing a shop: two short loading screens and it's done. Off: it settles the next time the area loads."))) {
				toggle("##settle", &v.settleNow);
			}

			g_pendingSection = Lang::T("The ledger");
			if (SetRow(Lang::T("Interface size"), Lang::T("Takes effect when you let go of the slider. Ctrl + mouse wheel in the ledger, too."))) {
				// held while dragging and applied on letting go: changing it live rebuilt the fonts and the window under
				// the pointer mid-drag, and the slider chased its own value
				static float s_pending = -1.0f;
				if (s_pending < 0.0f) {
					s_pending = v.uiScale;
				}
				Theme::SliderFloat("##ui", &s_pending, 0.6f, 1.6f, "%.2f", ctlW);
				const bool active = ImGui::IsItemActive();
				if (ImGui::IsItemDeactivatedAfterEdit() && std::fabs(s_pending - v.uiScale) > 0.001f) {
					v.uiScale = s_pending;
					c = true;
				}
				if (!active) {
					s_pending = v.uiScale;  // (follows Ctrl + wheel and the other menu)
				}
				SetRowEnd();
			}
			if (SetRow(Lang::T("Pointer speed"), Lang::T("With the mouse in the ledger."))) {
				sliderF("##ms", &v.mouseSpeed, 0.2f, 3.0f, "%.2f");
			}
			if (SetRow(Lang::T("Log customers"), Lang::T("Every customer's comings and goings in Hearthshop.log, for reporting problems."))) {
				toggle("##logc", &v.logCustomers);
			}
			if (c) {
				Config::Save();
			}
			ImGui::Dummy(ImVec2(0, S(10.0f)));
			ImGui::SetCursorPosX(g_setColX);
			Soft(Lang::T("Saved to Hearthshop.ini as you change them. The same settings are in SKSE Menu Framework."));
		}

		void DrawBook()
		{
			auto&         io = ImGui::GetIO();
			static ImVec2 s_size(0, 0);
			const ImVec2  want((std::min)(S(1280.0f), io.DisplaySize.x * 0.96f), (std::min)(S(820.0f), io.DisplaySize.y * 0.94f));
			if (s_size.x != want.x || s_size.y != want.y) {
				s_size = want;
				ImGui::SetNextWindowSize(want, ImGuiCond_Always);
				ImGui::SetNextWindowPos(io.DisplaySize * 0.5f, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			}
			// Ctrl + wheel: the interface's size
			if (io.KeyCtrl && io.MouseWheel != 0.0f) {
				Config::Edit().uiScale = std::clamp(Config::Get().uiScale + io.MouseWheel * 0.05f, 0.6f, 1.6f);
				Config::Save();
			}
			auto& shops = Shops::All();
			if (g_page >= 0 && !Shops::ById(g_page)) {
				g_page = shops.empty() ? -1 : shops.front().id;
			}
			Theme::SetBackdrop();
			const bool visible = Theme::BeginWindow("Hearthshop", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
			if (visible) {
				auto*             player = RE::PlayerCharacter::GetSingleton();
				auto*             cur = Shops::ById(g_page);
				const std::string title = cur ? cur->name : g_page == -2 ? Lang::T("Settings") : g_page == -3 ? Lang::T("Controls") : Lang::T("Shop Ledger");
				const auto        carry = Gold(player ? player->GetGoldAmount() : 0);
				const std::string sub = cur ? (cur->state.open ? Lang::F("{kind} \xC2\xB7 open \xC2\xB7 {gold} gold in the till", fmt::arg("kind", Lang::T(sim::KindName(cur->kind))), fmt::arg("gold", Gold(cur->till))) :
				                                                 Lang::F("{kind} \xC2\xB7 closed \xC2\xB7 {gold} gold in the till", fmt::arg("kind", Lang::T(sim::KindName(cur->kind))), fmt::arg("gold", Gold(cur->till)))) :
				                        shops.size() == 1 ? Lang::F("1 shop \xC2\xB7 you carry {gold} gold", fmt::arg("gold", carry)) :
				                                            Lang::F("{count} shops \xC2\xB7 you carry {gold} gold", fmt::arg("count", shops.size()), fmt::arg("gold", carry));
				if (Theme::Header(title.c_str(), sub.c_str(), nullptr, 0, true)) {
					Close();
				}
				// tabs: the shops in a strip of their own (scrolled with the wheel or by dragging it), then Buy a Shop and
				// Settings fixed at the right
				{
					const float  tabH = S(44.0f);
					const float  gap = S(22.0f);
					const ImVec2 row = ImGui::GetCursorScreenPos();
					const float  rowW = ImGui::GetContentRegionAvail().x;
					const float  rightW = Theme::ButtonLabelWidth(Lang::T("Buy a Shop")) + Theme::ButtonLabelWidth(Lang::T("Controls")) + Theme::ButtonLabelWidth(Lang::T("Settings")) +
					                     S(24.0f) + gap * 3.0f;
					const float  stripW = (std::max)(S(120.0f), rowW - rightW);
					static bool  s_dragged = false;
					static int   s_shownPage = 0x7fffffff;  // (the selected shop is scrolled into view when it changes)
					auto&        io = ImGui::GetIO();
					if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
						s_dragged = false;
					}
					ImGui::SetCursorScreenPos(row);
					ImGui::BeginChild("##shoptabs", ImVec2(stripW, tabH + S(2.0f)), false,
						ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
					{
						float x = 0.0f;
						for (auto& sh : shops) {
							std::string n = sh.name.size() > 24 ? sh.name.substr(0, 22) + "..." : sh.name;
							if (sh.packed) {
								n += Lang::T("  packed");  // (a dim tag)
							}
							ImGui::SetCursorPos(ImVec2(x, 0.0f));
							ImGui::PushID(1000 + sh.id);
							if (Theme::Tab(n.c_str(), g_page == sh.id, tabH, -1) && !s_dragged) {
								g_page = sh.id;
								g_confirmRemove = 0;
							}
							if (g_page == sh.id && s_shownPage != g_page) {
								ImGui::SetScrollHereX(0.5f);
								s_shownPage = g_page;
							}
							ImGui::PopID();
							x = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX() + gap;
						}
						const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
						if (over && io.MouseWheel != 0.0f && !io.KeyCtrl) {
							ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseWheel * S(90.0f));
						}
						if (over && ImGui::IsMouseDragging(ImGuiMouseButton_Left, S(6.0f))) {
							s_dragged = true;
						}
						if (s_dragged && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
							ImGui::SetScrollX(ImGui::GetScrollX() - io.MouseDelta.x);
						}
						// more off to a side: a dim arrow there
						const ImVec2 wp = ImGui::GetWindowPos();
						auto*        dl = ImGui::GetWindowDrawList();
						const ImU32  dim = IM_COL32(220, 200, 160, 150);
						const float  my = wp.y + tabH * 0.5f;
						if (ImGui::GetScrollX() > 1.0f) {
							dl->AddTriangleFilled(ImVec2(wp.x + S(2.0f), my), ImVec2(wp.x + S(10.0f), my - S(6.0f)), ImVec2(wp.x + S(10.0f), my + S(6.0f)), dim);
						}
						if (ImGui::GetScrollX() < ImGui::GetScrollMaxX() - 1.0f) {
							const float rx = wp.x + stripW;
							dl->AddTriangleFilled(ImVec2(rx - S(2.0f), my), ImVec2(rx - S(10.0f), my - S(6.0f)), ImVec2(rx - S(10.0f), my + S(6.0f)), dim);
						}
					}
					ImGui::EndChild();
					if (g_page < 0) {
						s_shownPage = g_page;
					}
					float x = row.x + stripW + gap;
					auto  tab = [&](const char* a_label, int a_page, int a_id) {
                        ImGui::SetCursorScreenPos(ImVec2(x, row.y));
                        ImGui::PushID(a_id);
                        if (Theme::Tab(a_label, g_page == a_page, tabH, -1)) {
                            g_page = a_page;
                            g_confirmRemove = 0;
                        }
                        ImGui::PopID();
                        x = ImGui::GetItemRectMax().x + gap;
					};
					tab(Lang::T("Buy a Shop"), -1, 1);
					const float sw = Theme::ButtonLabelWidth(Lang::T("Controls")) + Theme::ButtonLabelWidth(Lang::T("Settings")) + S(16.0f) + gap;
					x = (std::max)(x, row.x + rowW - sw);
					tab(Lang::T("Controls"), -3, 3);
					tab(Lang::T("Settings"), -2, 2);
					ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + tabH));
					ImGui::Dummy(ImVec2(rowW, 0));
				}
				ImGui::Spacing();
				// a shop's two pages, and opening and closing it
				if (cur) {
					if (Theme::Chip(Lang::T("Business"), g_sub == 0)) {
						g_sub = 0;
					}
					ImGui::SameLine();
					if (Theme::Chip(Lang::T("Furnish"), g_sub == 1)) {
						g_sub = 1;
					}
					ImGui::SameLine();
					ImGui::AlignTextToFramePadding();
					ImGui::TextColored(cur->state.open ? kGreen : kRed, "   %s", cur->packed ? Lang::T("Packed away") : cur->state.open ? Lang::T("Open") : Lang::T("Closed"));
					if (!cur->packed && RightButton(cur->state.open ? Lang::T("Close up") : Lang::T("Open up"), 0.0f, !cur->state.open)) {
						const bool opening = !cur->state.open;
						Shops::SetOpen(*cur, opening);
						cur->heldShut = !cur->state.open;  // (shut by you: your hand leaves it shut, there all the same)
					}
					// its hours, under its name
					{
						const auto& pf = sim::Profile(cur->kind);
						auto        clock = [](int a_h) {
                            a_h %= 24;
                            return a_h == 0 ? std::string(Lang::T("midnight")) : a_h == 12 ? std::string(Lang::T("noon")) :
                                   a_h < 12  ? Lang::F("{hour} am", fmt::arg("hour", a_h % 12 == 0 ? 12 : a_h % 12)) :
                                               Lang::F("{hour} pm", fmt::arg("hour", a_h % 12 == 0 ? 12 : a_h % 12));
						};
						const bool now = sim::InHours(cur->kind, World::HourOfDay());
						ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Dim()), Lang::T("Hours: %s to %s   (%s)"), clock(pf.openHour).c_str(), clock(pf.closeHour).c_str(),
							now ? Lang::T("within its hours now") : Lang::T("outside its hours now: nobody comes"));
					}
					ImGui::Spacing();
				}
				{  // each page opens at its top
					static int s_seen = -99, s_seenSub = -1;
					if (s_seen != g_page || s_seenSub != g_sub) {
						s_seen = g_page;
						s_seenSub = g_sub;
						ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
					}
				}
				if (Theme::BeginParchment("##page", ImVec2(0, -Theme::FooterHeight() - (g_flashFor > 0.0f ? S(30.0f) : 0.0f)), true)) {
					if (g_page == -2) {
						DrawSettings();
					} else if (g_page == -3) {
						DrawControls();
					} else if (cur) {
						if (g_sub == 1) {
							DrawFurnish(*cur);
						} else {
							DrawBusiness(*cur);
						}
					} else {
						DrawBuy();
					}
				}
				Theme::EndParchment();
				if (g_flashFor > 0.0f) {
					g_flashFor -= io.DeltaTime;
					ImGui::TextColored(kRed, "%s", g_flash.c_str());
				}
				if (Theme::FooterHeight() > 0.0f) {
					static std::string key;
					key = Config::KeyName(Config::Get().ledgerKey);
					const char* keys[] = { key.c_str(), Lang::T("Esc"), Lang::T("Ctrl+Wheel") };
					const char* labels[] = { Lang::T("Close"), Lang::T("Close"), Lang::T("Interface size") };
					Theme::KeyHints(keys, labels, 3);
				}
			}
			Theme::EndWindow();
		}

		// while something is being placed: the keys, at the bottom of the screen
		// a panel of keys in the bottom right corner (as Fallout 4's): each key, and what it does
		void DrawKeysPanel(const std::vector<std::pair<std::string, std::string>>& a_rows)
		{
			if (a_rows.empty()) {
				return;
			}
			auto&       io = ImGui::GetIO();
			ImFont*     kf = Theme::Label();
			ImFont*     tf = Theme::Body();
			const float ks = kf->FontSize, ts = tf->FontSize;
			float       kw = 0.0f, tw = 0.0f;
			for (const auto& [k, t] : a_rows) {
				kw = (std::max)(kw, kf->CalcTextSizeA(ks, FLT_MAX, 0.0f, k.c_str()).x);
				tw = (std::max)(tw, tf->CalcTextSizeA(ts, FLT_MAX, 0.0f, t.c_str()).x);
			}
			const float  pad = S(14.0f), gap = S(16.0f), row = (std::max)(ks, ts) + S(7.0f);
			const float  w = pad * 2 + kw + gap + tw, h = pad * 2 + row * a_rows.size() - S(7.0f);
			const ImVec2 b(io.DisplaySize.x - S(28.0f), io.DisplaySize.y - S(28.0f)), a(b.x - w, b.y - h);
			auto*        dl = ImGui::GetForegroundDrawList();
			Glass(dl, a, b, true);
			float y = a.y + pad;
			for (const auto& [k, t] : a_rows) {
				const float kx = a.x + pad + kw - kf->CalcTextSizeA(ks, FLT_MAX, 0.0f, k.c_str()).x;  // (keys right-aligned)
				dl->AddText(kf, ks, ImVec2(kx, y), Theme::Gold(), k.c_str());
				dl->AddText(tf, ts, ImVec2(a.x + pad + kw + gap, y + (ks - ts) * 0.5f), Theme::Cream(), t.c_str());
				y += row;
			}
		}

		void DrawPlacingHud() { DrawKeysPanel(Ledger::Bar().keys); }

		// ---- the yard's edge, drawn on the ground while you furnish outside: a line round the square, on the ground.
		// Its heights are read by rays down on the game's own thread (YardTick), the line drawn here from that
		std::mutex                g_yardMx;
		std::vector<RE::NiPoint3> g_yardLine;  // (empty: none to draw)

		void YardTick()
		{
			bool  outside = false;
			auto* s = Config::Get().showYard && (Workshop::IsOpen() || Placement::Active()) ? Shops::Furnishing(&outside) : nullptr;
			static int          s_for = 0;
			static float        s_size = 0.0f;
			static RE::NiPoint3 s_at;
			if (!s || !outside) {
				std::scoped_lock l(g_yardMx);
				g_yardLine.clear();
				s_for = 0;
				return;
			}
			float x0, y0, x1, y1;
			Shops::YardBox(*s, x0, y0, x1, y1);
			const float half = x1 - x0 + (y1 - y0) * 3.0f;  // (its size, to see when it changes)
			if (s_for == s->id && s_size == half && s_at.GetDistance(s->pos) < 1.0f) {
				return;  // (read already)
			}
			s_for = s->id;
			s_size = half;
			s_at = s->pos;
			std::vector<RE::NiPoint3> line;
			auto*       tes = RE::TES::GetSingleton();
			const float c = std::cos(s->yaw), sn = std::sin(s->yaw);
			auto        world = [&](float lx, float ly) { return RE::NiPoint3(s->pos.x + lx * c + ly * sn, s->pos.y - lx * sn + ly * c, s->pos.z); };
			const float corners[5][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 }, { x0, y0 } };
			const int   steps = (std::max)(8, static_cast<int>((std::max)(x1 - x0, y1 - y0) / 60.0f));
			for (int e = 0; e < 4; ++e) {
				for (int k = 0; k < steps; ++k) {
					const float  t = static_cast<float>(k) / steps;
					RE::NiPoint3 p = world(corners[e][0] + (corners[e + 1][0] - corners[e][0]) * t, corners[e][1] + (corners[e + 1][1] - corners[e][1]) * t);
					// the ground itself (the land), not a tree, a rock or anything standing on it: the line had run up
					// each tree it met. A road or paving laid on the land (a little over it) is the ground there
					World::Hit h;
					float      land = 0.0f;
					const bool hasLand = tes && tes->GetLandHeight(p + RE::NiPoint3(0, 0, 1500.0f), land);
					if (World::Ray(p + RE::NiPoint3(0, 0, 1500.0f), p - RE::NiPoint3(0, 0, 1500.0f), h) && (!hasLand || h.point.z - land < 30.0f)) {
						p.z = hasLand ? (std::max)(h.point.z, land) : h.point.z;
					} else if (hasLand) {
						p.z = land;
					}
					p.z += 6.0f;  // (just over the ground)
					line.push_back(p);
				}
			}
			if (!line.empty()) {
				line.push_back(line.front());
			}
			std::scoped_lock l(g_yardMx);
			g_yardLine = std::move(line);
		}

		void DrawYard()
		{
			auto* cam = RE::Main::WorldRootCamera();
			std::vector<RE::NiPoint3> line;
			{
				std::scoped_lock l(g_yardMx);
				line = g_yardLine;
			}
			if (!cam || line.empty()) {
				return;
			}
			auto&      io = ImGui::GetIO();
			auto*      dl = ImGui::GetBackgroundDrawList();
			const auto col = Theme::Gold();
			bool       had = false;
			ImVec2     last;
			for (const auto& p : line) {
				float x = 0.0f, y = 0.0f, z = 0.0f;
				const bool ok = cam->WorldPtToScreenPt3(p, x, y, z, 1e-5f) && z > 0.0f;
				const ImVec2 at(x * io.DisplaySize.x, (1.0f - y) * io.DisplaySize.y);
				if (ok && had && std::fabs(at.x - last.x) < io.DisplaySize.x && std::fabs(at.y - last.y) < io.DisplaySize.y) {
					dl->AddLine(last, at, col, S(3.0f));
				}
				had = ok;
				last = at;
			}
		}

		// ---- the workshop bar: a strip of cards along the bottom of the screen, the picked one in the middle (what it
		// shows: Ledger::Bar, which the Magelight page draws too)
		void DrawWorkshopBar()
		{
			if (auto* ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) {
				return;  // (a menu's up over it)
			}
			const auto  m = Ledger::Bar();
			auto&       io = ImGui::GetIO();
			auto*       dl = ImGui::GetForegroundDrawList();
			ImFont*     lf = Theme::Label();
			ImFont*     bf = Theme::Body();
			const float lfs = lf->FontSize, bfs = bf->FontSize;
			const float cw = S(176.0f), ch = m.level >= 1 ? S(196.0f) : S(74.0f), gap = S(10.0f);
			const float cy = io.DisplaySize.y - S(84.0f) - ch;
			const float mid = io.DisplaySize.x * 0.5f;
			auto centred = [&](ImFont* a_f, float a_fs, float a_y, ImU32 a_col, const std::string& a_t) {
				const float w = a_f->CalcTextSizeA(a_fs, FLT_MAX, 0.0f, a_t.c_str()).x;
				dl->AddText(a_f, a_fs, ImVec2(mid - w * 0.5f, a_y), a_col, a_t.c_str());
			};
			if (m.bar) {
				// the title above the cards
				std::string title;
				for (const auto& c : m.crumbs) {
					title += (title.empty() ? "" : "  \xC2\xB7  ") + c;
				}
				if (!m.pos.empty()) {
					title += "    " + m.pos;
				}
				centred(lf, lfs, cy - lfs - S(14.0f), Theme::Gold(), title);
				// what the picked piece costs to build: what it needs (you have), short ones in red
				if (!m.cost.empty()) {
					float tw = 0.0f;
					std::vector<std::pair<std::string, bool>> parts;
					for (const auto& c : m.cost) {
						parts.push_back({ fmt::format("{} {} ({})", c.need, c.name, c.have), c.have < c.need });
						tw += bf->CalcTextSizeA(bfs, FLT_MAX, 0.0f, parts.back().first.c_str()).x + S(18.0f);
					}
					float x = mid - tw * 0.5f;
					const float y = cy - lfs - bfs - S(24.0f);
					for (const auto& [t, short_] : parts) {
						dl->AddText(bf, bfs, ImVec2(x, y), short_ ? IM_COL32(232, 120, 100, 255) : IM_COL32(236, 222, 190, 255), t.c_str());
						x += bf->CalcTextSizeA(bfs, FLT_MAX, 0.0f, t.c_str()).x + S(18.0f);
					}
				}
				// the cards: the picked one and two either side
				for (int k = -2; k <= 2; ++k) {
					const int i = m.sel + k;
					if (i < 0 || i >= static_cast<int>(m.cards.size())) {
						continue;
					}
					const auto&       card = m.cards[i];
					const std::string name = card.n > 1 ? fmt::format("{}  \xC3\x97{}", card.name, card.n) : card.name;
					const float       x = mid + k * (cw + gap) - cw * 0.5f;
					const ImVec2      a(x, cy), b(x + cw, cy + ch);
					const bool        on = k == 0;
					Glass(dl, a, b, on);
					if (!on) {
						dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 70), S(10.0f));
					}
					// a piece: its picture (the model itself, as Fallout 4's workshop), its name under it
					const float wrap = cw - S(20.0f);
					if (m.level >= 1) {
						if (card.base) {
							Icons::Want(card.base);
						}
						const float  pic = ch - bfs * 2.0f - S(16.0f);
						const ImVec2 pa(x + (cw - pic) * 0.5f, cy + S(6.0f));
						if (void* tex = card.base ? Icons::Get(card.base) : nullptr) {
							dl->AddImage(reinterpret_cast<ImTextureID>(tex), pa, ImVec2(pa.x + pic, pa.y + pic), ImVec2(0, 0), ImVec2(1, 1),
								on ? IM_COL32_WHITE : IM_COL32(190, 190, 190, 200));
						}
						const ImVec2 ts = bf->CalcTextSizeA(bfs, FLT_MAX, wrap, name.c_str());
						const float  ty = cy + ch - (std::min)(ts.y, bfs * 2.0f) - S(8.0f);
						dl->PushClipRect(a, b, true);
						dl->AddText(bf, bfs, ImVec2(x + (cw - (std::min)(ts.x, wrap)) * 0.5f, ty), on ? Theme::Cream() : Theme::InkSoft(), name.c_str(), nullptr, wrap);
						dl->PopClipRect();
						continue;
					}
					const ImVec2 ts = bf->CalcTextSizeA(bfs, FLT_MAX, wrap, name.c_str());
					const float  ty = cy + (std::max)(S(8.0f), (ch - ts.y) * 0.5f);
					dl->AddText(bf, bfs, ImVec2(x + (cw - (std::min)(ts.x, wrap)) * 0.5f, ty), on ? Theme::Cream() : Theme::InkSoft(), name.c_str(), nullptr, wrap);
				}
				if (m.cards.empty()) {
					centred(bf, bfs, cy + S(24.0f), Theme::Cream(), m.empty);
				}
				// what you're looking at
				if (m.hasTarget) {
					std::string t = m.target + ":";
					for (const auto& [key, what, warn] : m.targetKeys) {
						t += "    " + key + " " + what;
					}
					centred(lf, lfs, cy + ch + S(14.0f), Theme::Gold(), t);
				}
			}
			DrawKeysPanel(m.keys);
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

	// ------------------------------------------------------------ shared with the Magelight page (WebUi)
	const std::vector<KeyInfo>& Keys()
	{
		using V = Config::Values;
		static const std::vector<KeyInfo> k = {
			{ "ledgerKey", Lang::N("Open the ledger"), Lang::N("Anywhere: buying, business, furnishing, settings. While placing something, it cancels. Unbound: open it from SKSE Menu Framework (Hearthshop > Settings)."), &V::ledgerKey, 0 },
			{ "placeKey", Lang::N("Put it down"), Lang::N("While placing something: put it down there. A click does it too."), &V::placeKey, 0 },
			{ "cancelKey", Lang::N("Cancel"), Lang::N("While placing something: never mind. Right-click, Esc and the ledger key do it too."), &V::cancelKey, 0 },
			{ "rotateLeftKey", Lang::N("Turn left"), Lang::N("While placing something (hold the fine-turn key: a degree at a time). The mouse wheel turns things too."), &V::rotateLeftKey, 0 },
			{ "rotateRightKey", Lang::N("Turn right"), Lang::N("While placing something."), &V::rotateRightKey, 0 },
			{ "raiseKey", Lang::N("Raise"), Lang::N("While placing something, held: up. A shop can go up or down to sit right on a slope."), &V::raiseKey, 0 },
			{ "lowerKey", Lang::N("Lower"), Lang::N("While placing something, held: down."), &V::lowerKey, 0 },
			{ "nearerKey", Lang::N("Nearer"), Lang::N("While placing something: bring it nearer you."), &V::nearerKey, 0 },
			{ "furtherKey", Lang::N("Further"), Lang::N("While placing something: push it further off."), &V::furtherKey, 0 },
			{ "fineKey", Lang::N("Fine turn (hold)"), Lang::N("Held while turning (the turn keys or the wheel): a degree at a time. With Bigger / Smaller: 1% at a time."), &V::fineKey, 0 },
			{ "scaleUpKey", Lang::N("Bigger"), Lang::N("While placing furniture or a decoration: 5% bigger (up to three times its size). Remembered for the next of it."), &V::scaleUpKey, 0 },
			{ "scaleDownKey", Lang::N("Smaller"), Lang::N("While placing furniture or a decoration: 5% smaller (down to a quarter)."), &V::scaleDownKey, 0 },
			{ "wheelMoveKey", Lang::N("Wheel moves it (hold)"), Lang::N("Held with the mouse wheel: it moves nearer or further instead of turning."), &V::wheelMoveKey, 0 },
			{ "freeKey", Lang::N("Free placement (hold)"), Lang::N("Held while placing: no snapping to the grid or to 15 degrees, goods go just where you aim on a shelf (no rows, not pulled in beside the next), and a wall piece aimed off the wall goes where you aim instead of onto the wall ahead. Shelves, walls and ceilings still catch things."), &V::freeKey, 0 },
			{ "flipKey", Lang::N("Flip"), Lang::N("While placing a good, furniture or a decoration: a quarter turn end over end (press twice to turn it upside down). On a wall: a quarter turn round on the wall, clockwise."), &V::flipKey, 0 },
			{ "sideFlipKey", Lang::N("Flip on its side"), Lang::N("While placing a good, furniture or a decoration: a quarter turn over on its side (press twice to turn it upside down that way). On a wall: a quarter turn round on the wall, the other way."), &V::sideFlipKey, 0 },
			{ "lookKey", Lang::N("Look around"), Lang::N("While placing: the preview stays put and the camera's free, to check it from every side or from above. Middle-click does it too."), &V::lookKey, 0 },
			{ "workshopKey", Lang::N("Workshop bar"), Lang::N("In your shop: furnish it from the cards along the bottom of the screen while you walk about. Left / Right pick, Up opens or takes the piece out, Down goes back."), &V::workshopKey, 1 },
			{ "barLeftKey", Lang::N("Bar: left"), Lang::N("The workshop bar: the card to the left."), &V::barLeftKey, 1 },
			{ "barRightKey", Lang::N("Bar: right"), Lang::N("The workshop bar: the card to the right."), &V::barRightKey, 1 },
			{ "barOpenKey", Lang::N("Bar: open / take out"), Lang::N("The workshop bar: open the group picked, or take the piece picked out to place it. A click does it too."), &V::barOpenKey, 1 },
			{ "barBackKey", Lang::N("Bar: back"), Lang::N("The workshop bar: from the pieces back to the groups. Backspace and right-click do it too."), &V::barBackKey, 1 },
			{ "barPickUpKey", Lang::N("Bar: pick up"), Lang::N("The workshop bar: pick up the piece you're looking at, to put it somewhere else. Unbound: your activate key."), &V::barPickUpKey, 1 },
			{ "barRemoveKey", Lang::N("Bar: put away"), Lang::N("The workshop bar: put the piece you're looking at away (press twice). What's in it goes to your pack."), &V::barRemoveKey, 1 },
			{ "barDressKey", Lang::N("Bar: dress"), Lang::N("The workshop bar: open the inventory of the mannequin you're looking at, to dress it."), &V::barDressKey, 1 },
			{ "barPoseKey", Lang::N("Bar: pose"), Lang::N("The workshop bar: pick a pose for the mannequin you're looking at (with Living Mannequins' pose patch installed)."), &V::barPoseKey, 1 },
		};
		return k;
	}

	const char* Blurb(sim::ShopKind a_kind) { return KindBlurb(a_kind); }
	std::string PieceName(RE::TESObjectREFR* a_ref) { return NameOf(a_ref); }

	BarView Bar()
	{
		BarView m;
		const auto& k = Config::Get();
		if (Workshop::IsOpen()) {
			const auto& v = Workshop::Get();
			m.bar = true;
			m.level = v.level;
			auto groupName = [&](int c) -> std::string {
				return c == Workshop::kGoods ? Lang::T("Goods") : (c >= 0 && c < static_cast<int>(std::size(kCatNames)) ? Lang::T(kCatNames[c]) : Lang::T("Other"));
			};
			auto groupMark = [&](int c) { return c == Workshop::kGoods ? std::string("goods") : fmt::format("piece:{}", c); };
			const bool inGoods = v.group < static_cast<int>(v.groups.size()) && v.groups[v.group] == Workshop::kGoods;
			const int  pieceGroup = v.group < static_cast<int>(v.groups.size()) ? v.groups[v.group] : 6;
			if (v.level == 0) {
				for (const int c : v.groups) {
					m.cards.push_back({ groupName(c), 0, 0, groupMark(c) });
				}
				m.sel = v.group;
			} else if (v.subbed && v.level == 1) {
				for (std::size_t i = 0; i < v.kinds.size(); ++i) {
					std::string kn = inGoods ? std::string(Lang::T(sim::CatName(static_cast<sim::ItemCat>(v.kinds[i])))) :
					                 v.kinds[i] < static_cast<int>(v.subNames.size()) ? Lang::TS(v.subNames[v.kinds[i]]) : std::string(Lang::T("Other"));
					m.cards.push_back({ std::move(kn), v.kindCounts[i], v.kindPics[i] ? v.kindPics[i]->GetFormID() : 0u,
						inGoods ? fmt::format("cat:{}", v.kinds[i]) : fmt::format("piece:{}", pieceGroup) });
				}
				m.sel = v.kind;
			} else if (inGoods) {
				for (const auto& [item, n] : v.goods) {
					const char* nm = item->GetName();
					m.cards.push_back({ nm && *nm ? nm : Lang::T("Something"), n, item->GetFormID(), fmt::format("cat:{}", static_cast<int>(Shops::CatOf(item))) });
				}
				m.sel = v.piece;
			} else {
				for (const int i : v.pieces) {
					auto* base = Placement::CatalogBase(i);
					m.cards.push_back({ Lang::T(EspIds::kCatalog[i].name), 0, base ? base->GetFormID() : 0u, fmt::format("piece:{}", pieceGroup) });
				}
				m.sel = v.piece;
				// what the picked one costs to build, and what you have (Settings: Materials)
				if (v.piece >= 0 && v.piece < static_cast<int>(v.pieces.size())) {
					for (const auto& c : Materials::CostOf(v.pieces[v.piece])) {
						const char* nm = c.item ? c.item->GetName() : nullptr;
						m.cost.push_back({ nm && *nm ? nm : "?", c.count, Materials::Have(c.item) });
					}
				}
			}
			m.crumbs.push_back(Lang::T("Workshop"));
			if (v.level >= 1 && v.group < static_cast<int>(v.groups.size())) {
				m.crumbs.push_back(groupName(v.groups[v.group]));
			}
			if (v.level == 2 && v.kind < static_cast<int>(v.kinds.size())) {
				m.crumbs.push_back(inGoods ? std::string(Lang::T(sim::CatName(static_cast<sim::ItemCat>(v.kinds[v.kind])))) :
				                   v.kinds[v.kind] < static_cast<int>(v.subNames.size()) ? Lang::TS(v.subNames[v.kinds[v.kind]]) : std::string());
			}
			if (!m.cards.empty()) {
				m.pos = fmt::format("{} / {}", m.sel + 1, m.cards.size());
			}
			m.empty = Lang::T("Nothing to put in this shop");
			// what you're looking at, and its keys
			auto*     cm = RE::ControlMap::GetSingleton();
			const int act = k.barPickUpKey > 0 ? k.barPickUpKey : cm ? static_cast<int>(cm->GetMappedKey("Activate", RE::INPUT_DEVICE::kKeyboard)) : 0x12;
			if (v.target && !Placement::Active()) {
				auto* r = World::ByID(v.target);
				m.hasTarget = true;
				m.target = r ? NameOf(r) : std::string(Lang::T("This"));
				m.targetKeys.push_back({ Config::KeyName(act), Lang::T("pick up"), false });
				m.targetKeys.push_back({ Config::KeyName(k.barRemoveKey),
					Goods::IsGood(r) ? Lang::T("back into storage") : v.confirmRemove ? Lang::T("again: put it away (what's in it to your pack)") : Lang::T("put away"),
					v.confirmRemove && !Goods::IsGood(r) });
				if (v.mannequin) {
					m.targetKeys.push_back({ Config::KeyName(k.barDressKey), Lang::T("dress"), false });
					if (k.barPoseKey > 0 && Workshop::CanPose()) {
						m.targetKeys.push_back({ Config::KeyName(k.barPoseKey), Lang::T("pose"), false });
					}
				}
			}
			if (Placement::Active()) {
				// something in hand from the bar: placing's keys, with left and right picking another, right-click back
				const std::string turnKeys = fmt::format("{} / {}", Config::KeyName(k.rotateLeftKey), Config::KeyName(k.rotateRightKey));
				for (auto& r : Placement::Keys()) {
					if (r.first == turnKeys) {
						continue;  // (the arrows pick, while the bar's up)
					}
					if (const std::string rc = std::string(Lang::T("Right-click")) + " / "; r.first.rfind(rc, 0) == 0) {
						r.first = r.first.substr(rc.size());  // (right-click goes back)
					}
					m.keys.push_back(r);
				}
				m.keys.push_back({ fmt::format("{} / {}", Config::KeyName(k.barLeftKey), Config::KeyName(k.barRightKey)), Lang::T("Pick another") });
				m.keys.push_back({ Lang::T("Right-click"), Lang::T("Back") });
				m.keys.push_back({ Config::KeyName(k.workshopKey), Lang::T("Close") });
				m.keysTitle = Lang::T("Placing");
				return m;
			}
			m.keys.push_back({ fmt::format("{} / {}", Config::KeyName(k.barLeftKey), Config::KeyName(k.barRightKey)), Lang::T("Pick") });
			const bool kindsUp = v.level == 1 && v.subbed;
			m.keys.push_back({ Lang::F("{key} / Click", fmt::arg("key", Config::KeyName(k.barOpenKey))), v.level == 0 || kindsUp ? Lang::T("Open") : Lang::T("Take it out") });
			if (v.level >= 1) {
				m.keys.push_back({ Lang::F("{key} / Right-click", fmt::arg("key", Config::KeyName(k.barBackKey))), Lang::T("Back") });
			}
			m.keys.push_back({ Config::KeyName(k.workshopKey), Lang::T("Close") });
			return m;
		}
		if (Placement::Active()) {
			m.keys = Placement::Keys();
			m.keysTitle = Lang::T("Placing");
		}
		return m;
	}

	void Register()
	{
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->Register(kMenuName, LedgerMenu::Create);
			spdlog::info("Ledger menu registered");
		}
	}

	bool IsOpen() { return g_open.load() || WebUi::IsOpen(); }

	namespace
	{
		std::atomic<bool> g_keyOn{ true };  // false while Hearthhub's launcher has the ledger key
	}

	bool KeyEnabled() { return g_keyOn; }

	void SetKeyEnabled(bool a_on)
	{
		if (g_keyOn.exchange(a_on) != a_on) {
			spdlog::info("Ledger key {}", a_on ? "opens the ledger again" : "handed to Hearthhub (it still cancels placing and closes the ledger)");
		}
	}

	void Open()
	{
		if (IsOpen() || Placement::Active()) {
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
		g_confirmRemove = 0;
		if (auto* cur = Shops::Furnishing()) {  // (in its yard outside too)
			g_page = cur->id;
			if (Placement::LookedAtWhenOpened()) {
				g_sub = 1;  // looking at a piece of furniture: straight to furnishing
			}
		} else if (g_page >= 0 && !Shops::ById(g_page)) {
			g_page = Shops::All().empty() ? -1 : Shops::All().front().id;
		} else if (g_page == -1 && !Shops::All().empty()) {
			g_page = Shops::All().front().id;
		}
		if (WebUi::Available()) {
			// the Magelight page: opened at the shop you're in (its Furnish page when you were looking at a piece)
			auto* cur = Shops::Furnishing();
			WebUi::Open(cur ? cur->id : 0, cur && Placement::LookedAtWhenOpened() ? "furnish" : "");
			return;
		}
		g_open = true;
		Overlay::SetOpen(true);
		if (auto* q = RE::UIMessageQueue::GetSingleton()) {
			q->AddMessage(kMenuName, RE::UI_MESSAGE_TYPE::kShow, nullptr);
		}
	}

	void Close()
	{
		if (WebUi::IsOpen()) {
			WebUi::Close();
		}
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
		if (WebUi::Available()) {
			if (auto* s = Shops::Furnishing(); s && !IsOpen() && !Placement::Active()) {
				Placement::NoteLookedAt();
				WebUi::Open(s->id, "furnish");
				return;
			}
		}
		Open();
		if (auto* s = g_open ? Shops::Furnishing() : nullptr) {
			g_page = s->id;
			g_sub = 1;
		}
	}

	void OpenWhenPlaying() { g_openPending = true; }

	void Tick()
	{
		if (g_openPending.exchange(false)) {
			Open();
		}
		YardTick();
	}

	void Toggle()
	{
		// (a second press within a moment of opening it is the same press come round again: after trading with
		// someone, the ledger opened and shut at once on each press)
		static auto s_openedAt = std::chrono::steady_clock::time_point{};
		const auto  now = std::chrono::steady_clock::now();
		if (IsOpen()) {
			if (now - s_openedAt < std::chrono::milliseconds(400)) {
				spdlog::info("Ledger: its key again {} ms after it opened: the same press, left open",
					std::chrono::duration_cast<std::chrono::milliseconds>(now - s_openedAt).count());
				return;
			}
			spdlog::info("Ledger: its key: closed");
			Close();
		} else {
			s_openedAt = now;
			Open();
			spdlog::info("Ledger: its key: {}", IsOpen() ? "opened" : Placement::Active() ? "not opened (placing something)" : "not opened (another menu up, or the game paused)");
		}
	}

	void SetupUi(float a_screenH)
	{
		// the Modern look, as Hearthsworn and Hearthframe: Cinzel titles, Inter text (bundled), Georgia if they're missing
		for (int i = 0; i < Theme::StyleCount(); ++i) {
			if (std::strcmp(Theme::StyleName(i), "Modern") == 0) {
				Theme::SetStyle(i);
			}
		}
		Theme::SetTextureFactory([](int a_w, int a_h, const unsigned char* a_px) -> ImTextureID {
			return reinterpret_cast<ImTextureID>(Overlay::CreateTexture(a_w, a_h, a_px));
		});
		char windir[MAX_PATH]{};
		::GetWindowsDirectoryA(windir, MAX_PATH);
		const std::string fonts = std::string(windir) + "\\Fonts\\";
		const std::string regular = fonts + "georgia.ttf", bold = fonts + "georgiab.ttf", italic = fonts + "georgiai.ttf";
		std::error_code   ec;
		const std::string own = std::filesystem::absolute("Data\\SKSE\\Plugins\\Hearthshop\\Fonts", ec).string() + "\\";
		std::string display = own + "Cinzel-SemiBold.ttf", uiReg = own + "Inter-Regular.ttf", uiSemi = own + "Inter-SemiBold.ttf",
					uiItal = own + "Inter-Italic.ttf";
		// The language's letters: past Latin and Greek, titles in Inter (Cinzel hasn't Cyrillic); with its own font, all
		// of it in that
		std::string reg2 = regular, bold2 = bold, ital2 = italic;
		if (const auto& own2 = Lang::FontFile(); !own2.empty()) {
			reg2 = bold2 = ital2 = display = uiReg = uiSemi = uiItal = own2;
		} else if (Lang::NeedsWideFont()) {
			display = uiSemi;
		}
		Theme::FontFiles files{ reg2.c_str(), bold2.c_str(), ital2.c_str() };
		files.display = display.c_str();
		files.uiRegular = uiReg.c_str();
		files.uiSemiBold = uiSemi.c_str();
		files.uiItalic = uiItal.c_str();
		const float scale = (std::max)(1.0f, a_screenH / 1080.0f) * Config::Get().uiScale;
		Theme::Setup(scale, 18.0f, files);
		spdlog::info("Interface: look {}, scale {:.2f} ({})", Theme::StyleName(Theme::CurrentStyle()), scale,
			std::filesystem::exists(uiReg, ec) ? "Inter + Cinzel" : "Georgia - Fonts folder missing");
	}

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
			const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
			for (const int k : Overlay::TakeKeys()) {
				if (typing && !g_binding) {
					continue;  // typing a name: Esc and the ledger key are the text field's (Esc leaves it)
				}
				if (g_binding) {
					// the Settings page waits for a key: Esc gives up, anything else is the new key
					if (k != 0x01 && k < 0x100) {
						*g_binding = k;
						Config::Save();
					}
					g_binding = nullptr;
					continue;
				}
				if (k == 0x01 || k == Config::Get().ledgerKey) {  // Esc, or the ledger key
					Close();
				}
			}
			Overlay::TakePresses();
			if (g_open) {
				DrawBook();
			}
			return;
		}
		if (Workshop::IsOpen() || Placement::Active()) {
			DrawYard();  // (outside, in a shop's yard)
		}
		if (WebUi::HudShown()) {
			return;  // (the Magelight page draws the bar and the keys)
		}
		if (Workshop::IsOpen()) {
			DrawWorkshopBar();  // (with what's in your hand from it, if anything: the placing keys in its panel)
		} else if (Placement::Active()) {
			DrawPlacingHud();
		}
	}
}
