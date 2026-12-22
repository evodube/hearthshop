// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "WebUi.h"

#include "Bard.h"
#include "Cook.h"

#include "Config.h"
#include "Customers.h"
#include "Flyers.h"
#include "GameCursor.h"
#include "EspIds.h"
#include "Goods.h"
#include "Icons.h"
#include "Ledger.h"
#include "Pictures.h"
#include "Placement.h"
#include "Shops.h"
#include "Staff.h"
#include "Terrain.h"
#include "Workshop.h"
#include "World.h"

#include "magelight/MagelightUI_API.h"  // Magelight UI's public API (MIT, src/magelight/LICENSE-MagelightUI.txt)

namespace WebUi
{
	namespace
	{
		namespace ML = MAGELIGHT_API;
		using Flat = std::unordered_map<std::string, std::string>;

		const ML::MagelightApi4* g_api = nullptr;
		ML::ModId                g_mod = 0;
		ML::ViewId               g_view = 0;  // the ledger
		ML::ViewId               g_hud = 0;   // the workshop bar and the placing keys
		std::atomic<bool>        g_dead{ false };
		std::atomic<bool>        g_open{ false };
		std::atomic<bool>        g_wantOpen{ false };
		std::atomic<bool>        g_needState{ true };
		std::atomic<bool>        g_needLang{ true };
		std::atomic<bool>        g_hudReady{ false };
		bool                     g_hudOn = false;
		std::string              g_hudLast;
		std::uint32_t            g_hudStamp = 0;
		std::size_t              g_lastHash = 0;
		std::uint32_t            g_lastStamp = 0;
		std::chrono::steady_clock::time_point g_lastBuild{};
		int                      g_focusShop = 0;
		std::string              g_focusLeaf;
		std::map<int, double>    g_seen;  // a shop's account read up to (game hours): newer lines are marked

		std::mutex        g_qMx;
		std::vector<Flat> g_acts;  // the page's actions, done on the main thread
		std::vector<Flat> g_uis;
		std::string       g_pendingView;  // a live view's picture, for the page (from Phantasm's event)

		bool Host(std::uint32_t a_version) { return g_api && g_api->hostVersionNumber >= a_version; }

		void Call(ML::ViewId a_v, const char* a_fn, const std::string& a_arg)
		{
			if (g_api && a_v) {
				g_api->InteropCall(a_v, a_fn, a_arg.c_str());
			}
		}

		// ---------------------------------------------------------------- JSON out
		class Json
		{
		public:
			std::string out;

			Json& Obj() { return Open('{'); }
			Json& EndObj() { return Close('}'); }
			Json& Arr() { return Open('['); }
			Json& EndArr() { return Close(']'); }
			Json& K(std::string_view a_k)
			{
				Sep();
				Str(a_k);
				out += ':';
				m_afterKey = true;
				return *this;
			}
			Json& S(std::string_view a_s)
			{
				Sep();
				Str(a_s);
				return *this;
			}
			Json& I(long long a_i)
			{
				Sep();
				out += std::to_string(a_i);
				return *this;
			}
			Json& F(double a_f)
			{
				Sep();
				out += std::isfinite(a_f) ? fmt::format("{:.3f}", a_f) : std::string("0");
				return *this;
			}
			Json& B(bool a_b)
			{
				Sep();
				out += a_b ? "true" : "false";
				return *this;
			}
			Json& Null()
			{
				Sep();
				out += "null";
				return *this;
			}
			Json& KS(std::string_view a_k, std::string_view a_v) { return K(a_k).S(a_v); }
			Json& KI(std::string_view a_k, long long a_v) { return K(a_k).I(a_v); }
			Json& KF(std::string_view a_k, double a_v) { return K(a_k).F(a_v); }
			Json& KB(std::string_view a_k, bool a_v) { return K(a_k).B(a_v); }

		private:
			std::vector<bool> m_first;
			bool              m_afterKey = false;

			Json& Open(char a_c)
			{
				Sep();
				out += a_c;
				m_first.push_back(true);
				return *this;
			}
			Json& Close(char a_c)
			{
				out += a_c;
				m_first.pop_back();
				return *this;
			}
			void Sep()
			{
				if (m_afterKey) {
					m_afterKey = false;
					return;
				}
				if (!m_first.empty()) {
					if (!m_first.back()) {
						out += ',';
					}
					m_first.back() = false;
				}
			}
			void Str(std::string_view a_s)
			{
				out += '"';
				for (const char ch : a_s) {
					const auto c = static_cast<unsigned char>(ch);
					switch (c) {
					case '"': out += "\\\""; break;
					case '\\': out += "\\\\"; break;
					case '\n': out += "\\n"; break;
					case '\r': out += "\\r"; break;
					case '\t': out += "\\t"; break;
					default:
						if (c < 0x20) {
							out += fmt::format("\\u{:04x}", c);
						} else {
							out += ch;
						}
					}
				}
				out += '"';
			}
		};

		// ---------------------------------------------------------------- JSON in (the page's flat objects)
		Flat ParseFlat(std::string_view a_s)
		{
			Flat        out;
			std::size_t i = 0;
			auto        ws = [&] {
                while (i < a_s.size() && std::isspace(static_cast<unsigned char>(a_s[i]))) {
                    ++i;
                }
			};
			auto str = [&](std::string& a_out) -> bool {
				if (i >= a_s.size() || a_s[i] != '"') {
					return false;
				}
				++i;
				while (i < a_s.size() && a_s[i] != '"') {
					char c = a_s[i++];
					if (c != '\\' || i >= a_s.size()) {
						a_out += c;
						continue;
					}
					const char e = a_s[i++];
					if (e == 'u' && i + 4 <= a_s.size()) {
						unsigned cp = 0;
						std::from_chars(a_s.data() + i, a_s.data() + i + 4, cp, 16);
						i += 4;
						if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= a_s.size() && a_s[i] == '\\' && a_s[i + 1] == 'u') {
							unsigned lo = 0;
							std::from_chars(a_s.data() + i + 2, a_s.data() + i + 6, lo, 16);
							i += 6;
							cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
						}
						if (cp < 0x80) {
							a_out += static_cast<char>(cp);
						} else if (cp < 0x800) {
							a_out += static_cast<char>(0xC0 | (cp >> 6));
							a_out += static_cast<char>(0x80 | (cp & 0x3F));
						} else if (cp < 0x10000) {
							a_out += static_cast<char>(0xE0 | (cp >> 12));
							a_out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
							a_out += static_cast<char>(0x80 | (cp & 0x3F));
						} else {
							a_out += static_cast<char>(0xF0 | (cp >> 18));
							a_out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
							a_out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
							a_out += static_cast<char>(0x80 | (cp & 0x3F));
						}
					} else {
						a_out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
					}
				}
				++i;
				return true;
			};
			ws();
			if (i >= a_s.size() || a_s[i] != '{') {
				return out;
			}
			++i;
			while (true) {
				ws();
				std::string key, val;
				if (!str(key)) {
					break;
				}
				ws();
				if (i >= a_s.size() || a_s[i] != ':') {
					break;
				}
				++i;
				ws();
				if (i < a_s.size() && a_s[i] == '"') {
					str(val);
				} else {
					while (i < a_s.size() && a_s[i] != ',' && a_s[i] != '}') {
						val += a_s[i++];
					}
					while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back()))) {
						val.pop_back();
					}
					if (val == "true") {
						val = "1";
					} else if (val == "false" || val == "null") {
						val = "0";
					}
				}
				out[key] = std::move(val);
				ws();
				if (i < a_s.size() && a_s[i] == ',') {
					++i;
					continue;
				}
				break;
			}
			return out;
		}

		double Num(const Flat& a_m, const char* a_k)
		{
			const auto it = a_m.find(a_k);
			if (it == a_m.end() || it->second.empty()) {
				return 0.0;
			}
			try {
				return std::stod(it->second);
			} catch (...) {
				return 0.0;
			}
		}
		std::string Txt(const Flat& a_m, const char* a_k)
		{
			const auto it = a_m.find(a_k);
			return it == a_m.end() ? std::string() : it->second.substr(0, 200);
		}
		std::string Trim(std::string a_s)
		{
			while (!a_s.empty() && std::isspace(static_cast<unsigned char>(a_s.back()))) {
				a_s.pop_back();
			}
			while (!a_s.empty() && std::isspace(static_cast<unsigned char>(a_s.front()))) {
				a_s.erase(a_s.begin());
			}
			return a_s;
		}

		// ---------------------------------------------------------------- the shops, for the page
		bool Female(RE::FormID a_actor)
		{
			auto* a = RE::TESForm::LookupByID<RE::Actor>(a_actor);
			auto* npc = a ? a->GetActorBase() : nullptr;
			return npc && npc->GetSex() == RE::SEX::kFemale;
		}

		// a catalog entry by a placed piece's base (the piece's group, its name in the catalog)
		const EspIds::CatalogEntry* CatalogOf(RE::TESObjectREFR* a_r)
		{
			auto* b = a_r ? a_r->GetBaseObject() : nullptr;
			if (!b) {
				return nullptr;
			}
			for (const auto& e : EspIds::kCatalog) {
				if (e.id && b->GetFormID() == (e.vanilla ? e.id : World::Ours(e.id))) {
					return &e;
				}
			}
			return nullptr;
		}

		std::map<RE::FormID, bool>* g_picsOut = nullptr;  // (Serialize's: the pieces' pictures sent too)

		void Piece(Json& j, const Shops::Shop& a_s, RE::FormID a_id, bool a_move, const RE::NiPoint3* a_from)
		{
			auto* r = World::ByID(a_id);
			if (!r) {
				return;
			}
			const auto* e = CatalogOf(r);
			const auto  it = a_s.names.find(a_id);
			const char* gameName = r->GetBaseObject() ? r->GetBaseObject()->GetName() : nullptr;
			const std::string name = e && e->name && *e->name ? std::string(Lang::T(e->name)) : gameName && *gameName ? std::string(gameName) : std::string(Lang::T("Piece"));
			j.Obj().KI("id", a_id).KS("name", name).KS("custom", it != a_s.names.end() ? it->second : std::string());
			const RE::FormID base = r->GetBaseObject() ? r->GetBaseObject()->GetFormID() : 0;
			j.KI("cat", e ? static_cast<int>(e->cat) : 6).KB("move", a_move).KI("base", base);
			if (g_picsOut && base) {
				(*g_picsOut)[base] = true;
			}
			if (a_from) {
				j.KI("m", std::lround(r->GetPosition().GetDistance(*a_from) / 70.0f));  // (about 70 units a metre; whole ones, as shown: the page not sent again for every step)
			}
			j.EndObj();
		}

		std::vector<Staff::Candidate> g_cands;
		std::chrono::steady_clock::time_point g_candsAt{};

		// a thing to sell, by its name (best sellers are kept by name): the first of the game's goods called so, looked
		// for once a name and remembered
		RE::FormID ItemNamed(const std::string& a_name)
		{
			static std::unordered_map<std::string, RE::FormID> s_found;
			if (const auto it = s_found.find(a_name); it != s_found.end()) {
				return it->second;
			}
			RE::FormID id = 0;
			if (auto* dh = RE::TESDataHandler::GetSingleton(); dh && !a_name.empty()) {
				auto look = [&](auto& a_arr) {
					for (auto* f : a_arr) {
						if (!id && f && f->GetPlayable()) {
							if (const char* n = f->GetName(); n && a_name == n) {
								id = f->GetFormID();
							}
						}
					}
				};
				look(dh->GetFormArray<RE::AlchemyItem>());
				look(dh->GetFormArray<RE::IngredientItem>());
				look(dh->GetFormArray<RE::TESObjectMISC>());
				look(dh->GetFormArray<RE::TESObjectWEAP>());
				look(dh->GetFormArray<RE::TESObjectARMO>());
				look(dh->GetFormArray<RE::TESObjectBOOK>());
				look(dh->GetFormArray<RE::TESSoulGem>());
				look(dh->GetFormArray<RE::TESAmmo>());
			}
			s_found[a_name] = id;
			return id;
		}

		std::string Serialize()
		{
			auto*       player = RE::PlayerCharacter::GetSingleton();
			const auto  pp = player ? player->GetPosition() : RE::NiPoint3{};
			const auto& c = Config::Get();
			const double now = World::Hours();
			std::map<RE::FormID, bool> pics;   // item bases shown (their pictures sent too)
			std::map<RE::FormID, bool> people;
			g_picsOut = &pics;
			Json j;
			j.Obj();
			j.KI("gold", player ? player->GetGoldAmount() : 0);
			j.KB("phantasm", Pictures::Phantasm()).KB("views", Pictures::Views());

			// the kinds of shop, to buy
			j.K("kinds").Arr();
			for (int k = 0; k < sim::kShopKinds; ++k) {
				const auto  kind = static_cast<sim::ShopKind>(k);
				const auto& p = sim::Profile(kind);
				j.Obj().KI("kind", k).KS("name", Lang::T(sim::KindName(kind))).KS("blurb", Ledger::Blurb(kind)).KI("price", Shops::Price(kind));
				j.KI("upkeep", p.upkeepPerDay).KB("taken", Shops::InteriorTaken(kind)).EndObj();
			}
			j.EndArr();

			// people near you who'd take the work (looked for every 2 s while the ledger's open)
			if (std::chrono::steady_clock::now() - g_candsAt > std::chrono::seconds(2)) {
				g_candsAt = std::chrono::steady_clock::now();
				g_cands.clear();
				if (auto* s = Shops::Furnishing(); s) {
					g_cands = Staff::Candidates(*s);
				} else if (!Shops::All().empty()) {
					g_cands = Staff::Candidates(Shops::All().front());
				}
			}

			bool outside = false;
			auto* furnishing = Shops::Furnishing(&outside);
			j.K("shops").Arr();
			for (auto& s : Shops::All()) {
				const auto& pf = sim::Profile(s.kind);
				const bool  here = Shops::Current() == &s;
				std::string why;
				const bool  canFurnish = furnishing == &s && Placement::CanFurnish(&why);
				if (furnishing != &s) {
					why = Lang::T("Go to the shop (inside it, or in its yard outside) to furnish it.");
				}
				j.Obj().KI("id", s.id).KS("name", s.name).KI("kind", static_cast<int>(s.kind)).KS("kindName", Lang::T(sim::KindName(s.kind)));
				j.KS("trade", Lang::T(sim::TradeName(s.kind))).KB("packed", s.packed).KB("open", s.state.open);
				j.KB("here", here).KB("canFurnish", canFurnish).KB("outside", furnishing == &s && outside).KS("why", why);
				j.K("hours").Arr().I(pf.openHour).I(pf.closeHour).EndArr().KB("inHours", sim::InHours(s.kind, World::HourOfDay()));
				j.KI("till", s.till).KB("unknown", Config::Get().flyers && s.state.reputation < sim::kKnownRep).KI("upkeep", pf.upkeepPerDay).KF("markup", s.state.markup).KF("fair", pf.suggestedMarkup).KI("maxAtOnce", (std::min)(s.maxAtOnce, Shops::MaxAtOnceCap(s.kind))).KI("maxAtOnceCap", Shops::MaxAtOnceCap(s.kind)).KI("maxAtOnceRec", Shops::RecommendedAtOnce(s.kind)).KB("fromChest", Shops::ServesFromChest(s)).KB("serveYourself", s.serveYourself).KB("takeOrders", s.takeOrders).KB("needsHand", Shops::NeedsHand(s));
				j.K("ground").Obj().KB("on", Terrain::Active() && c.shapeGround).KF("reach", s.groundReach).KF("max", Shops::kMaxGroundReach).EndObj();
				j.KF("reputation", s.state.reputation).KI("soldToday", s.soldToday).KI("goldToday", s.goldToday).KI("soldTotal", s.soldTotal);
				j.KI("goldTotal", s.goldTotal).KI("visitors", s.visitorsTotal).KI("inNow", here ? Customers::InShop() : 0);
				j.KB("hasChest", Goods::HasShopChest(s));

				// what's out on the shelves: by kind, and each thing
				std::vector<Shops::Stack> stacks;
				const auto                stock = Shops::Stock(s, stacks);
				int                       byCat[sim::kItemCats]{};
				for (const auto& it : stock) {
					byCat[static_cast<int>(it.cat)] += it.count;
				}
				j.K("stock").Arr();
				for (int k = 0; k < sim::kItemCats; ++k) {
					if (byCat[k]) {
						j.Obj().KI("cat", k).KI("n", byCat[k]).EndObj();
					}
				}
				j.EndArr().KF("variety", stock.empty() ? 0.0f : sim::Variety(s.kind, stock));
				std::map<RE::FormID, std::pair<RE::TESBoundObject*, int>> items;
				for (const auto& st : stacks) {
					if (st.item) {
						auto& e = items[st.item->GetFormID()];
						e.first = st.item;
						e.second += st.count;
					}
				}
				j.K("items").Arr();
				for (const auto& [id, e] : items) {
					const char* nm = e.first->GetName();
					j.Obj().KI("id", id).KS("name", nm && *nm ? nm : Lang::T("Something")).KI("n", e.second).KI("cat", static_cast<int>(Shops::CatOf(e.first))).EndObj();
					pics[id] = true;
				}
				j.EndArr();
				std::map<int, int> off;
				for (const auto& g : s.goods) {
					auto* r = World::ByID(g.ref);
					auto* item = r && !r->IsDisabled() ? r->GetBaseObject() : nullptr;
					if (item && !sim::Sells(s.kind, Shops::CatOf(item))) {
						++off[static_cast<int>(Shops::CatOf(item))];
					}
				}
				j.K("off").Arr();
				for (const auto& [cat, n] : off) {
					j.Obj().KI("cat", cat).KI("n", n).EndObj();
				}
				j.EndArr();
				// best sellers (by name: their picture when one of them is out now)
				std::vector<std::pair<std::string, int>> best(s.bestSellers.begin(), s.bestSellers.end());
				std::sort(best.begin(), best.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
				j.K("best").Arr();
				for (std::size_t i = 0; i < (std::min)(best.size(), static_cast<std::size_t>(5)); ++i) {
					RE::FormID id = 0;
					for (const auto& [fid, e] : items) {
						if (const char* nm = e.first->GetName(); nm && best[i].first == nm) {
							id = fid;
						}
					}
					if (!id) {
						id = ItemNamed(best[i].first);  // (none of it out now: the game's own of that name)
					}
					j.Obj().KS("name", best[i].first).KI("n", best[i].second).KI("id", id).EndObj();
					if (id) {
						pics[id] = true;
					}
				}
				j.EndArr();

				// the account: newest first; lines since you last closed the ledger marked
				const double seen = g_seen.try_emplace(s.id, now).first->second;
				j.K("log").Arr();
				for (const auto& l : s.log) {
					const int ago = static_cast<int>(std::floor(now / 24.0) - std::floor(l.hours / 24.0));
					j.Obj().KI("ago", (std::max)(0, ago)).KI("hour", static_cast<int>(std::fmod(l.hours, 24.0))).KS("text", l.text).KI("gold", l.gold);
					j.KB("fresh", l.hours > seen).EndObj();
				}
				j.EndArr();

				// customers' orders: what, for whom, how long left, how many of them you have on you
				j.K("orders").Arr();
				for (const auto& o : s.orders) {
					auto*       item = RE::TESForm::LookupByID<RE::TESBoundObject>(o.item);
					const char* nm = item ? item->GetName() : nullptr;
					int         have = 0;
					if (auto* player = RE::PlayerCharacter::GetSingleton(); player && item) {
						for (const auto& [obj, data] : player->GetInventory([&](RE::TESBoundObject& a_o) { return &a_o == item; })) {
							have += data.first;
						}
					}
					j.Obj().KI("id", o.id).KI("item", o.item).KS("name", nm ? nm : "").KI("n", o.count).KI("gold", o.pay).KS("who", o.who);
					j.KI("hours", static_cast<int>(std::ceil((std::max)(0.0, o.due - now)))).KI("have", have).EndObj();
					if (item) {
						pics[o.item] = true;
					}
				}
				j.EndArr();

				// flyers: on you, where the word's gone, how many have one
				j.KI("flyers", Flyers::InPack(s)).KI("knownBy", static_cast<long long>(s.known.size()));
				j.KI("word", static_cast<int>(std::round((Shops::WordOfMouth(s) - 1.0f) * 100.0f)));
				j.K("reach").Arr();
				for (const auto& r : s.reach) {
					if (Shops::Reached(r)) {
						const double left = Shops::kReachDays * 24.0 - (now - r.last);
						j.Obj().KS("name", Shops::PlaceName(r.loc)).KI("given", r.given).KI("days", static_cast<int>(std::ceil((std::max)(0.0, left) / 24.0))).EndObj();
					}
				}
				j.EndArr();

				// the hand, and who'd take the work
				j.K("hires").Arr();
				for (const auto& h : s.hires) {
					j.Obj().KI("id", h.actor).KS("name", Staff::NameOf(h.actor)).KI("wage", std::clamp(h.wage, Staff::kWageMin, Staff::kWageMax)).KI("wageMin", Staff::kWageMin).KI("wageMax", Staff::kWageMax).KI("unpaid", h.owed > 0 ? h.unpaid : 0).KI("owed", h.owed).KB("female", Female(h.actor)).EndObj();
					people[h.actor] = true;
				}
				j.EndArr();
				// the tavern's bard: who's playing, and the four to choose from
				if (s.kind == sim::ShopKind::Tavern) {
					j.KI("bard", s.bard).KI("bardWage", Bard::kWage).KI("bardUnpaid", s.bardOwed > 0 ? s.bardUnpaid : 0).KI("bardOwed", s.bardOwed);
					j.K("bards").Arr();
					for (int i = 0; i < static_cast<int>(std::size(EspIds::kBards)); ++i) {
						const auto& b = EspIds::kBards[i];
						if (!b.npc || (Config::Get().customerSex != 0 && (Config::Get().customerSex == 1) != b.female && s.bard != i)) {
							continue;  // (Who comes in: only the women, or only the men, to hire; one playing already stays listed)
						}
						j.Obj().KI("i", i).KS("name", b.name).KS("people", Lang::T(b.people)).KS("voice", Bard::VoiceOf(i)).KB("female", b.female);
						// (the one playing here: their portrait, drawn in the studio once they're in the room)
						if (s.bard == i && s.bardRef) {
							j.KI("id", s.bardRef);
							people[s.bardRef] = true;
						}
						j.K("songs").Arr();
						for (const auto& song : Bard::SongsOf(i)) {
							j.S(song);
						}
						j.EndArr().EndObj();
					}
					j.EndArr();
					// the cook: who's in the kitchen, and the four to choose from
					j.KI("cook", s.cook).KI("cookWage", Cook::kWage).KI("cookUnpaid", s.cookOwed > 0 ? s.cookUnpaid : 0).KI("cookOwed", s.cookOwed);
					j.K("cooks").Arr();
					for (int i = 0; i < static_cast<int>(std::size(EspIds::kCooks)); ++i) {
						const auto& c = EspIds::kCooks[i];
						if (!c.npc || (Config::Get().customerSex != 0 && (Config::Get().customerSex == 1) != c.female && s.cook != i)) {
							continue;
						}
						j.Obj().KI("i", i).KS("name", c.name).KS("people", Lang::T(c.people)).KS("voice", Cook::VoiceOf(i)).KB("female", c.female);
						if (s.cook == i && s.cookRef) {
							j.KI("id", s.cookRef);
							people[s.cookRef] = true;
						}
						j.EndObj();
					}
					j.EndArr();
				}
				std::string notReady;
				const bool  ready = s.hires.empty() && !s.packed ? Staff::ReadyForHand(s, notReady) : true;
				j.KS("handWhy", ready ? "" : notReady);
				j.K("candidates").Arr();
				if (s.hires.empty() && ready && !s.packed) {
					for (const auto& cd : g_cands) {
						j.Obj().KI("id", cd.actor).KS("name", cd.name).KI("wage", cd.wage).KB("female", Female(cd.actor)).EndObj();
						people[cd.actor] = true;
					}
				}
				j.EndArr();

				// furnishing: the pieces, inside and out, and the one you were looking at
				const bool atIt = furnishing == &s;
				j.K("furniture").Arr();
				for (const auto id : s.furniture) {
					Piece(j, s, id, atIt && !outside, player ? &pp : nullptr);
				}
				j.EndArr().K("yard").Arr();
				for (const auto id : s.yard) {
					Piece(j, s, id, atIt && outside, player ? &pp : nullptr);
				}
				j.EndArr();
				if (const auto look = atIt ? Placement::LookedAtWhenOpened() : 0; look && World::ByID(look)) {
					j.K("look");
					Piece(j, s, look, true, nullptr);
				} else {
					j.K("look").Null();
				}
				j.KB("blocked", atIt && !outside && Placement::LayoutBlocked());
				j.EndObj();
			}
			j.EndArr();

			// pictures (Phantasm's, or Hearthshop's own drawing), by form id
			g_picsOut = nullptr;
			j.K("pics").Obj();
			for (const auto& [id, _] : pics) {
				if (auto url = Pictures::ItemUrl(id); !url.empty()) {
					j.KS(std::to_string(id), url);
				}
			}
			j.EndObj().K("portraits").Obj();
			for (const auto& [id, _] : people) {
				if (auto url = Pictures::PortraitUrl(id); !url.empty()) {
					j.KS(std::to_string(id), url);
				}
			}
			j.EndObj();

			// settings and keys
			j.K("cfg").Obj();
			j.KB("webLedger", c.webLedger).KB("pictures", c.pictures).KF("uiScale", c.uiScale).KF("barScale", c.barScale).KB("motion", c.motion).KI("webStyle", c.webStyle).KF("arrivalScale", c.arrivalScale).KF("browseSeconds", c.browseSeconds);
			j.KB("chatter", c.customerChatter).KB("serveYourself", c.serveYourself).KB("orders", c.orders).KB("flyers", c.flyers).KI("flyerPrice", c.flyerPrice).KF("searchRadius", c.searchRadius).KB("allowEssential", c.allowEssential);
			j.KI("customerSex", c.customerSex).KF("sellScale", c.sellScale).KI("shopPrice", std::clamp(c.shopPrice, 1, 3) - 1).KB("upkeep", c.upkeep).KB("toasts", c.toasts).KF("rotateStep", c.rotateStep);
			j.KF("placeDistance", c.placeDistance).KF("buildDistance", c.buildDistance).KB("snap", c.snap).KB("materials", c.materials).KB("pad", c.pad).KF("yardSize", c.yardSize).KB("showYard", c.showYard);
			j.KB("shapeGround", c.shapeGround).KB("groundOk", Terrain::Active()).KB("settleNow", c.settleNow).KB("logCustomers", c.logCustomers);
			j.K("keys").Arr();
			for (const auto& k : Ledger::Keys()) {
				const int code = c.*k.field;
				j.Obj().KS("id", k.id).KS("label", Lang::T(k.label)).KS("help", Lang::T(k.help)).KI("code", code).KS("name", code > 0 ? Config::KeyName(code) : "");
				j.KI("group", k.group).EndObj();
			}
			j.EndArr().EndObj();
			if (g_focusShop || !g_focusLeaf.empty()) {
				j.K("focus").Obj().KI("shop", g_focusShop).KS("leaf", g_focusLeaf.empty() ? "overview" : g_focusLeaf).EndObj();
			}
			j.EndObj();
			return std::move(j.out);
		}

		void PushLang()
		{
			Json j;
			j.Obj();
			for (const auto& [en, tr] : Lang::All()) {
				j.KS(en, tr);
			}
			j.EndObj();
			Call(g_view, "hsLang", j.out);
		}

		// ---------------------------------------------------------------- the workshop bar, for its page
		std::string SerializeBar(const Ledger::BarView& m)
		{
			const bool pics = Config::Get().pictures;
			Json       j;
			j.Obj().KB("bar", m.bar).KF("ui", Config::Get().barScale).KB("motion", Config::Get().motion).KI("style", Config::Get().webStyle).KI("level", m.level).KS("pos", m.pos).KI("sel", m.sel).KS("empty", m.empty).KS("keysTitle", m.keysTitle);
			j.K("crumbs").Arr();
			for (const auto& c : m.crumbs) {
				j.S(c);
			}
			j.EndArr().K("cards").Arr();
			std::vector<RE::FormID> sight;
			for (std::size_t i = 0; i < m.cards.size(); ++i) {
				const auto& c = m.cards[i];
				// (pictures only for the cards in sight: five across)
				const bool inSight = std::abs(static_cast<int>(i) - m.sel) <= 3;
				j.Obj().KS("name", c.name).KI("n", c.n).KS("mark", c.mark).KS("pic", pics && inSight && c.base ? Pictures::ItemUrl(c.base) : std::string()).EndObj();
				if (pics && inSight && c.base) {
					sight.push_back(c.base);
				}
			}
			j.EndArr();
			// the chosen card's picture first, then out from it
			std::stable_sort(sight.begin(), sight.end(), [&](RE::FormID a, RE::FormID b) {
				auto at = [&](RE::FormID x) {
					for (std::size_t i = 0; i < m.cards.size(); ++i) {
						if (m.cards[i].base == x) {
							return std::abs(static_cast<int>(i) - m.sel);
						}
					}
					return 99;
				};
				return at(a) < at(b);
			});
			static std::vector<RE::FormID> s_lastSight;
			if (sight != s_lastSight) {
				s_lastSight = sight;
				Pictures::Hurry(sight);
			}
			j.K("cost").Arr();
			for (const auto& c : m.cost) {
				j.Arr().S(c.name).I(c.need).I(c.have).EndArr();
			}
			j.EndArr();
			if (m.hasTarget) {
				j.K("target").Obj().KS("name", m.target).K("keys").Arr();
				for (const auto& k : m.targetKeys) {
					j.Arr().S(k.key).S(k.what).B(k.warn).EndArr();
				}
				j.EndArr().EndObj();
			} else {
				j.K("target").Null();
			}
			j.K("keys").Arr();
			for (const auto& [k, w] : m.keys) {
				j.Arr().S(k).S(w).EndArr();
			}
			j.EndArr().EndObj();
			return std::move(j.out);
		}

		void HudTick()
		{
			if (!g_hud || !g_hudReady || g_dead) {
				return;
			}
			auto*      ui = RE::UI::GetSingleton();
			const bool want = Config::Get().webLedger && (Workshop::IsOpen() || Placement::Active()) && !g_open && !g_wantOpen && ui && !ui->GameIsPaused();
			if (want != g_hudOn) {
				g_hudOn = want;
				g_api->ShowView(g_hud, want);
				if (!want) {
					Call(g_hud, "hsBar", "{\"bar\":false,\"keys\":[]}");
					g_hudLast.clear();
				}
			}
			if (!want) {
				return;
			}
			const std::string json = SerializeBar(Ledger::Bar());
			if (json != g_hudLast || Pictures::Stamp() != g_hudStamp) {
				g_hudLast = json;
				g_hudStamp = Pictures::Stamp();
				Call(g_hud, "hsBar", json);
			}
		}

		// ---------------------------------------------------------------- from the pages (their thread: copied, done in Tick)
		void OnAct(ML::ViewId, const char* a_arg, void*)
		{
			std::scoped_lock lk(g_qMx);
			g_acts.push_back(ParseFlat(a_arg ? a_arg : ""));
		}
		void OnUi(ML::ViewId a_v, const char* a_arg, void*)
		{
			auto m = ParseFlat(a_arg ? a_arg : "");
			if (a_v == g_hud) {
				if (m.count("ready")) {
					g_hudReady = true;
					g_hudLast.clear();
				}
				return;
			}
			std::scoped_lock lk(g_qMx);
			g_uis.push_back(std::move(m));
		}

		void Done(bool a_closeLedger)
		{
			if (a_closeLedger) {
				Close();
			}
			g_needState = true;
		}

		void DoAct(const Flat& m)
		{
			const std::string k = Txt(m, "k");
			auto*             s = Shops::ById(static_cast<int>(Num(m, "shop")));
			const auto        id = static_cast<RE::FormID>(Num(m, "id"));
			const int         v = static_cast<int>(std::lround(Num(m, "v")));
			std::string       why;
			if (k == "Buy") {
				if (Shops::StartBuying(static_cast<sim::ShopKind>(std::clamp(v, 0, sim::kShopKinds - 1)), why)) {
					Done(true);
				} else {
					Toast(why, "warn");
				}
				return;
			}
			if (k == "OpenWorkshop") {
				Close();
				Workshop::Open();
				return;
			}
			if (k == "MovePiece") {
				if (Placement::MovePiece(id)) {
					Done(true);
				}
				return;
			}
			if (k == "RemovePiece") {
				Placement::RemovePiece(id);
				Done(false);
				return;
			}
			if (!s) {
				spdlog::warn("Ledger page: {} for a shop that isn't there (shop {})", k, Num(m, "shop"));
				return;
			}
			if (k == "SetOpen") {
				Shops::SetOpen(*s, v != 0);
				s->heldShut = !s->state.open;  // (shut by you: your hand leaves it shut)
			} else if (k == "Collect") {
				if (s->till > 0) {  // (from anywhere: the ledger's the shop's books, and the takings yours)
					Shops::Collect(*s, std::clamp(v, 0, s->till), false);  // (the page has its own toast and coins, and their sound: the corner's note was a second)
				}
			} else if (k == "PutIn") {
				if (Shops::PutIn(*s, (std::max)(v, 0)) <= 0) {
					Toast(Lang::T("You've no gold on you"), "warn");
				}
			} else if (k == "Rename") {
				const std::string n = Trim(Txt(m, "t")).substr(0, 40);
				if (n.empty()) {
					Toast(Lang::T("A shop needs a name"), "warn");
				} else if (n != s->name) {
					Shops::AddLog(*s, Lang::F("Renamed from {name}", fmt::arg("name", s->name)), 0);
					s->name = n;
					Shops::NameDoor(*s);
				}
			} else if (k == "SetMarkup") {
				s->state.markup = std::clamp(v, 50, 300) / 100.0f;
			} else if (k == "SetAtOnce") {
				s->maxAtOnce = std::clamp(v, 0, Shops::MaxAtOnceCap(s->kind));
			} else if (k == "SetServeYourself") {
				s->serveYourself = v != 0;
			} else if (k == "SetTakeOrders") {
				s->takeOrders = v != 0;
			} else if (k == "SetGround") {
				s->groundReach = std::clamp(static_cast<float>(v), 0.0f, Shops::kMaxGroundReach);
			} else if (k == "Hire") {
				if (!Staff::Hire(*s, id, why)) {
					Toast(why, "warn");
				}
				g_candsAt = {};
			} else if (k == "FillOrder") {
				if (!Shops::FillOrder(*s, static_cast<int>(v), why)) {
					Toast(why, "warn");  // (done: the page's own sound and toast)
				}
			} else if (k == "PickUp") {
				// a good off the shelves, into your pack (one, or all of them)
				if (Shops::Current() != s) {
					Toast(Lang::T("Go to the shop to take things off its shelves."), "warn");
				} else if (auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(id); !item || Goods::PickUp(*s, item, (std::max)(1, v)) <= 0) {
					Toast(Lang::T("It isn't on the shelves now"), "warn");
				}
			} else if (k == "PrintFlyers") {
				spdlog::info("Ledger page: print {} flyers for {}", static_cast<int>(v), s->name);
				if (!Flyers::Print(*s, v, why)) {
					Toast(why, "warn");
				}
			} else if (k == "DropOrder") {
				Shops::DropOrder(*s, static_cast<int>(v));
			} else if (k == "SetWage") {
				Staff::SetWage(*s, id, v);
			} else if (k == "HireBard") {
				if (!Bard::Hire(*s, v, why)) {
					Toast(why, "warn");
				}
			} else if (k == "LetBardGo") {
				Bard::LetGo(*s);
			} else if (k == "HireCook") {
				if (!Cook::Hire(*s, v, why)) {
					Toast(why, "warn");
				}
			} else if (k == "LetCookGo") {
				Cook::LetGo(*s);
			} else if (k == "PayHand") {
				spdlog::info("Ledger page: pay {:08X} what's owed, at {} (you {})", id, s->name, Shops::Current() == s ? "there" : "away");
				if (!Staff::PayOwed(*s, id, why)) {
					spdlog::info("Ledger page: not paid: {}", why);
					Toast(why, "warn");
				}
			} else if (k == "LetGo") {
				Staff::LetGo(*s, id);
				g_candsAt = {};
			} else if (k == "MoveShop") {
				if (Placement::MoveShop(s->id)) {
					Done(true);
					return;
				}
			} else if (k == "Pack") {
				if (!Shops::Pack(*s, why)) {
					Toast(why, "warn");
				}
			} else if (k == "RenamePiece") {
				const std::string n = Trim(Txt(m, "t")).substr(0, 46);
				if (n.empty()) {
					s->names.erase(id);
				} else {
					s->names[id] = n;
				}
			} else {
				spdlog::warn("Ledger page: unknown action {}", k);
			}
			g_needState = true;
		}

		void SetCfg(const std::string& a_key, double a_v)
		{
			auto&      c = Config::Edit();
			const bool on = a_v != 0.0;
			const auto f = static_cast<float>(a_v);
			if (a_key == "webLedger") {
				c.webLedger = on;
				if (!on) {
					Close();
				}
			} else if (a_key == "pictures") c.pictures = on;
			else if (a_key == "arrivalScale") c.arrivalScale = std::clamp(f, 0.0f, 5.0f);
			else if (a_key == "browseSeconds") c.browseSeconds = std::clamp(f, 1.0f, 30.0f);
			else if (a_key == "chatter") c.customerChatter = on;
			else if (a_key == "serveYourself") c.serveYourself = on;
			else if (a_key == "orders") c.orders = on;
			else if (a_key == "flyers") c.flyers = on;
			else if (a_key == "searchRadius") c.searchRadius = std::clamp(f, 1000.0f, 200000.0f);
			else if (a_key == "allowEssential") c.allowEssential = on;
			else if (a_key == "customerSex") c.customerSex = std::clamp(static_cast<int>(a_v), 0, 2);
			else if (a_key == "sellScale") c.sellScale = std::clamp(f, 0.25f, 10.0f);
			else if (a_key == "shopPrice") c.shopPrice = std::clamp(static_cast<int>(a_v), 0, 2) + 1;  // (the page's: 0 x1, 1 x2, 2 x3)
			else if (a_key == "upkeep") c.upkeep = on;
			else if (a_key == "toasts") c.toasts = on;
			else if (a_key == "rotateStep") c.rotateStep = std::clamp(f, 5.0f, 90.0f);
			else if (a_key == "placeDistance") c.placeDistance = std::clamp(f, 100.0f, 800.0f);
			else if (a_key == "buildDistance") c.buildDistance = std::clamp(f, 300.0f, 3000.0f);
			else if (a_key == "snap") c.snap = on;
			else if (a_key == "materials") c.materials = on;
			else if (a_key == "pad") c.pad = on;
			else if (a_key == "yardSize") c.yardSize = std::clamp(f, 600.0f, 5000.0f);
			else if (a_key == "showYard") c.showYard = on;
			else if (a_key == "shapeGround") c.shapeGround = on;
			else if (a_key == "settleNow") c.settleNow = on;
			else if (a_key == "logCustomers") c.logCustomers = on;
			else if (a_key == "uiScale") c.uiScale = std::clamp(f, 0.6f, 1.6f);
			else if (a_key == "barScale") c.barScale = std::clamp(f, 0.6f, 1.6f);
			else if (a_key == "motion") c.motion = on;
			else if (a_key == "webStyle") c.webStyle = std::clamp(static_cast<int>(a_v), 0, 1);
			else {
				spdlog::warn("Ledger page: unknown setting {}", a_key);
				return;
			}
			Config::Save();
		}

		void ViewSink(RE::FormID a_base, const std::string& a_url)
		{
			Json j;
			j.Obj().KI("id", a_base).KS("url", a_url).EndObj();
			Call(g_view, "hsView", j.out);
		}

		std::chrono::steady_clock::time_point g_openAskedAt{};  // (when it was last asked open: Open)

		void DoUi(const Flat& m)
		{
			if (m.count("close")) {
				// (its key, heard by the page. Within a moment of opening, that's the press that opened it, come to the
				// page too (as UI mode came on, before the page knew it was open): left open. It had shut at once, and
				// the next press opened it, the one after shut it, ...)
				const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_openAskedAt).count();
				if (ms < 700) {
					spdlog::info("Ledger page: its key heard {} ms after it was opened: the opening press, left open", ms);
				} else {
					Close();
				}
			}
			if (m.count("ready")) {
				g_needLang = true;
				g_needState = true;
			}
			if (const auto w = m.find("want"); w != m.end()) {
				// the pictures on the page now, top first: drawn ahead of the rest
				std::vector<RE::FormID> ids;
				for (std::size_t i = 0; i < w->second.size();) {
					auto j = w->second.find(',', i);
					if (j == std::string::npos) {
						j = w->second.size();
					}
					std::uint32_t id = 0;
					std::from_chars(w->second.data() + i, w->second.data() + j, id);
					if (id) {
						ids.push_back(id);
					}
					i = j + 1;
				}
				Pictures::Hurry(ids);
			}
			if (m.count("retake")) {
				Pictures::Retake(static_cast<RE::FormID>(Num(m, "retake")));
			}
			if (const auto v = m.find("view"); v != m.end()) {
				if (v->second == "open") {
					// (the page's CSS pixels on its 1920 x 1080 stage, in the screen's pixels)
					auto*       gs = RE::BSGraphics::State::GetSingleton();
					const float k = gs && gs->screenHeight ? static_cast<float>(gs->screenHeight) / 1080.0f : 1.0f;
					Pictures::OpenView(static_cast<RE::FormID>(Num(m, "id")), static_cast<std::uint32_t>(Num(m, "w") * k), static_cast<std::uint32_t>(Num(m, "h") * k));
				} else {
					Pictures::CloseView();
				}
			}
			if (m.count("orbit")) {
				Pictures::Orbit(static_cast<float>(Num(m, "dx")), static_cast<float>(Num(m, "dy")));
			}
			if (m.count("zoom")) {
				Pictures::Zoom(static_cast<float>(Num(m, "zoom")));
			}
			if (const auto c = m.find("cfg"); c != m.end()) {
				SetCfg(c->second, Num(m, "v"));
				g_needState = true;
			}
			if (const auto k = m.find("key"); k != m.end()) {
				for (const auto& info : Ledger::Keys()) {
					if (k->second == info.id) {
						const int code = static_cast<int>(Num(m, "v"));
						Config::Edit().*info.field = code > 0 && code < 0x100 ? code : 0;
						Config::Save();
					}
				}
				g_needState = true;
			}
		}

		void Shown(bool a_on)
		{
			if (!g_api || !g_view) {
				return;
			}
			g_api->ShowView(g_view, a_on);
			Call(g_view, "hsOpen", a_on ? "1" : "0");
		}

		void OnEvent(const ML::EventData* a_ev, void*)
		{
			if (!a_ev) {
				return;
			}
			if (a_ev->view && a_ev->view == g_hud) {
				if (a_ev->type == ML::Event::ViewDomReady || a_ev->type == ML::Event::ViewReloaded) {
					g_hudLast.clear();
				} else if (a_ev->type == ML::Event::ViewLoadFailed) {
					spdlog::error("Workshop bar page: couldn't load ({}); the classic bar is drawn instead", a_ev->detail ? a_ev->detail : "");
					g_hud = 0;
				} else if (a_ev->type == ML::Event::ConsoleMessage && a_ev->x >= 1) {
					spdlog::warn("Workshop bar page{} line {}: {}", a_ev->x >= 2 ? " error" : "", a_ev->y, a_ev->detail ? a_ev->detail : "");
				}
				return;
			}
			if (a_ev->view && a_ev->view != g_view) {
				return;
			}
			switch (a_ev->type) {
			case ML::Event::ViewDomReady:
			case ML::Event::ViewReloaded:
				g_needLang = true;
				g_needState = true;
				break;
			case ML::Event::ViewLoadFailed:
				spdlog::error("Ledger page: couldn't load ({}); the classic ledger opens instead", a_ev->detail ? a_ev->detail : "");
				g_dead = true;
				break;
			case ML::Event::RenderDead:
				spdlog::error("Ledger page: Magelight UI turned its overlay off; the classic ledger opens instead");
				g_dead = true;
				g_open = false;
				g_wantOpen = false;
				g_hudOn = false;
				break;
			case ML::Event::UIModeEntered:
				g_open = true;
				g_wantOpen = false;
				g_needState = true;
				Shown(true);
				break;
			case ML::Event::UIModeExited:
			case ML::Event::UIModeRefused:
				if (a_ev->type == ML::Event::UIModeRefused) {
					spdlog::info("Ledger page: Magelight didn't open it ({})", a_ev->detail ? a_ev->detail : "");
				}
				if (g_open) {
					const double now = World::Hours();
					for (auto& [id, h] : g_seen) {
						h = now;  // (the account's been seen)
					}
				}
				g_open = false;
				g_wantOpen = false;
				Shown(false);
				Pictures::CloseView();
				break;
			case ML::Event::ConsoleMessage:
				if (a_ev->x >= 1) {
					spdlog::warn("Ledger page{} line {}: {}", a_ev->x >= 2 ? " error" : "", a_ev->y, a_ev->detail ? a_ev->detail : "");
				}
				break;
			default:
				break;
			}
		}

		void OnLog(int a_level, const char* a_msg, void*)
		{
			if (a_level >= 1) {
				spdlog::warn("Magelight: {}", a_msg ? a_msg : "");
			}
		}

		std::string PagePath(const wchar_t* a_view)
		{
			wchar_t buf[MAX_PATH]{};
			GetModuleFileNameW(nullptr, buf, MAX_PATH);
			const auto p = std::filesystem::path(buf).parent_path() / L"Data" / L"Magelight" / L"Hearthshop" / L"views" / a_view / L"index.html";
			std::error_code ec;
			if (!std::filesystem::exists(p, ec)) {
				return {};
			}
			const auto u = p.u8string();
			return std::string(reinterpret_cast<const char*>(u.data()), u.size());
		}

		ML::ViewId MakeView(const char* a_name, const std::string& a_page, bool a_hud)
		{
			ML::ViewDesc vd{};
			vd.size = sizeof(vd);
			vd.name = a_name;
			vd.htmlPath = a_page.c_str();
			vd.anchor = ML::Anchor::TopLeft;
			vd.fullscreen = true;
			vd.clickThrough = a_hud;
			vd.startVisible = false;
			vd.layer = a_hud ? ML::Layer::Hud : ML::Layer::Panel;
			vd.uiScale = 0.0f;
			vd.onDomReady = nullptr;
			ML::ViewId v = 0;
			if (g_api->CreateViewEx(g_mod, &vd, &v) != ML::Result::Ok || !v) {
				spdlog::warn("Magelight UI: the {} page wasn't made ({})", a_name, g_api->GetLastErrorMessage(g_mod));
				return 0;
			}
			return v;
		}
	}

	void Startup()
	{
		Pictures::Startup();
		Pictures::SetViewSink(&ViewSink);
		g_api = ML::RequestApi4();
		if (!g_api) {
			spdlog::info("Magelight UI isn't installed: the classic ledger");
			return;
		}
		const std::string page = PagePath(L"ledger"), hud = PagePath(L"hud");
		if (page.empty()) {
			spdlog::warn("Magelight UI {} is there, but Data\\Magelight\\Hearthshop\\views\\ledger\\index.html isn't: the classic ledger", g_api->hostVersion);
			g_api = nullptr;
			return;
		}
		ML::ModDesc d{};
		d.size = sizeof(d);
		d.modId = "Hearthshop";
		d.displayName = "Hearthshop";
		d.modVersion = 0;
		d.minHostVersion = ML::PackVersion(1, 5, 0);
		d.callbackThread = ML::CallbackThread::GameThread;
		d.onEvent = &OnEvent;
		d.onLog = &OnLog;
		d.user = nullptr;
		d.sessionName = nullptr;
		if (const auto r = g_api->RegisterMod(&d, &g_mod); r != ML::Result::Ok) {
			spdlog::warn("Magelight UI {}: Hearthshop couldn't register (result {}; it needs 1.5.0 or newer): the classic ledger", g_api->hostVersion, static_cast<int>(r));
			g_api = nullptr;
			return;
		}
		g_view = MakeView("ledger", page, false);
		if (!g_view) {
			return;
		}
		g_api->RegisterJSListenerEx(g_view, "act", &OnAct, nullptr);
		g_api->RegisterJSListenerEx(g_view, "ui", &OnUi, nullptr);
		if (Host(3111)) {
			g_api->SetViewPrepaint(g_view, true);  // (the first open is already painted)
		}
		if (Host(2900)) {
			g_api->SetViewSounds(g_view, "UIJournalOpen", "UIJournalClose");
		}
		// The cursor the game shows (its Interface\cursormenu.swf: a cursor mod's, read on the spot, or the vanilla one the
		// page ships a drawing of) instead of Magelight's arrow, as in the game's menus and Hearthsworn; the I-beam stays
		// over text fields
		if (Host(3100) && g_api->QueryCapability("cursor") == 1) {
			GameCursor::Found gc;
			const bool        own = GameCursor::Read(gc);
			ML::CursorDesc    cd{};
			cd.size = sizeof(cd);
			cd.hotspotX = own ? gc.hotX : 1.0f;
			cd.hotspotY = own ? gc.hotY : 1.0f;
			cd.height = own ? gc.height : 58.0f;  // (vanilla: 42 px in a 640x480 movie, placed at 0.62)
			cd.pressShrink = true;
			for (const auto state : { ML::kCursorArrow, ML::kCursorPointer }) {
				cd.state = state;
				cd.imagePath = !own ? "img/cursor.png" : state == ML::kCursorPointer ? gc.pointer.c_str() : gc.arrow.c_str();
				if (const auto r = g_api->SetViewCursor(g_view, &cd); r != ML::Result::Ok) {
					spdlog::info("Ledger page: the game's cursor wasn't taken ({}): Magelight's arrow", g_api->GetLastErrorMessage(g_mod));
					break;
				}
			}
		}
		if (!hud.empty()) {
			g_hud = MakeView("hud", hud, true);
			if (g_hud) {
				g_api->RegisterJSListenerEx(g_hud, "ui", &OnUi, nullptr);
			}
		}
		spdlog::info("Magelight UI {}: the ledger is its page{}", g_api->hostVersion, g_hud ? ", and the workshop bar" : "");
	}

	bool HasHost() { return g_api && g_view && !g_dead; }
	bool Available() { return HasHost() && Config::Get().webLedger; }
	bool IsOpen() { return g_open || g_wantOpen; }
	bool HudShown() { return g_hudOn && !g_dead; }

	void Open(int a_shop, const char* a_leaf)
	{
		if (!Available() || IsOpen()) {
			return;
		}
		for (auto& s : Shops::All()) {
			Shops::CatchUp(s, false);
		}
		g_focusShop = a_shop;
		g_focusLeaf = a_leaf ? a_leaf : "";
		g_needState = true;
		std::uint32_t flags = ML::kUIModeFlagPause;
		if (Host(10100)) {
			flags |= ML::kUIModeFlagReclaim;
		}
		g_wantOpen = true;
		g_openAskedAt = std::chrono::steady_clock::now();
		if (const auto r = g_api->RequestUIMode(g_view, flags); r != ML::Result::Ok) {
			g_wantOpen = false;
			spdlog::info("Ledger page: UI mode refused ({}: {})", static_cast<int>(r), g_api->GetLastErrorMessage(g_mod));
		}
	}

	void Close()
	{
		if (!g_api || !g_mod || !IsOpen()) {
			return;
		}
		if (!g_open && Host(10100) && g_api->CancelUIModeRequest(g_mod) == ML::Result::Ok) {
			g_wantOpen = false;
			return;
		}
		g_api->ReleaseUIMode(g_mod);
	}

	void Toast(const std::string& a_text, const char* a_kind)
	{
		if (!g_view || !g_open || a_text.empty()) {
			return;
		}
		Json j;
		j.Obj().KS("text", a_text).KS("kind", a_kind ? a_kind : "").EndObj();
		Call(g_view, "hsToast", j.out);
	}

	void Tick()
	{
		Pictures::Tick();
		Icons::Prepare();  // (the models of things whose pictures are wanted, one a frame: the game paused under the ledger too)
		if (!g_api || !g_view) {
			return;
		}
		std::vector<Flat> acts, uis;
		{
			std::scoped_lock lk(g_qMx);
			acts.swap(g_acts);
			uis.swap(g_uis);
		}
		for (const auto& m : uis) {
			DoUi(m);
		}
		for (const auto& m : acts) {
			DoAct(m);
		}
		HudTick();
		if (!g_open) {
			return;
		}
		if (g_needLang.exchange(false) && !Lang::All().empty()) {
			PushLang();
		}
		const auto now = std::chrono::steady_clock::now();
		const bool force = g_needState.load();
		if (!force && now - g_lastBuild < std::chrono::milliseconds(250)) {
			return;
		}
		g_lastBuild = now;
		std::string json = Serialize();
		const auto  h = std::hash<std::string>{}(json);
		const auto  stamp = Pictures::Stamp();
		if (h != g_lastHash || force || stamp != g_lastStamp) {
			g_needState = false;
			g_lastHash = h;
			g_lastStamp = stamp;
			Call(g_view, "hsState", json);
			g_focusShop = 0;  // (sent once: the page goes where it's told, then where you take it)
			g_focusLeaf.clear();
		}
	}
}
