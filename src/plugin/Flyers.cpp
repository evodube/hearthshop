// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Flyers.h"

#include "Customers.h"

#include <thread>

#include "Config.h"
#include "EspIds.h"
#include "Lang.h"
#include "Shops.h"
#include "Staff.h"
#include "Talk.h"
#include "World.h"

namespace Flyers
{
	namespace
	{
		// (always: flyers are few, and when the line isn't offered or taken, this is how to tell why)
		void Log(const std::string& a_s) { spdlog::info("[flyers] {}", a_s); }

		// the old flyer (one note for every shop, each stack named on it as printed: still read and given)
		RE::TESObjectBOOK* Book() { return RE::TESForm::LookupByID<RE::TESObjectBOOK>(World::Ours(EspIds::kFlyer)); }

		// each kind of shop's own flyer (one shop of each kind): printed plain, no name on the stack. (A named stack of
		// the one note froze the game when another shop's were added: the game merging them, at a list's lock)
		RE::TESObjectBOOK* BookOf(int a_kind)
		{
			return a_kind >= 0 && a_kind < static_cast<int>(std::size(EspIds::kFlyerOf)) ?
			           RE::TESForm::LookupByID<RE::TESObjectBOOK>(World::Ours(EspIds::kFlyerOf[a_kind])) :
			           nullptr;
		}
		int KindOf(const RE::TESForm* a_f)
		{
			for (int k = 0; a_f && k < static_cast<int>(std::size(EspIds::kFlyerOf)); ++k) {
				if (a_f == BookOf(k)) {
					return k;
				}
			}
			return -1;
		}
		Shops::Shop* ShopOfKind(int a_kind)
		{
			for (auto& s : Shops::All()) {
				if (static_cast<int>(s.kind) == a_kind) {
					return &s;
				}
			}
			return nullptr;
		}
		int CountOf(RE::TESBoundObject* a_b)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_b) {
				return 0;
			}
			int n = 0;
			for (auto& [obj, data] : player->GetInventory([&](RE::TESBoundObject& a_o) { return &a_o == a_b; })) {
				n += data.first;
			}
			return n;
		}
		// each shop's flyer named as it's called now ("Flyer: The Gilded Ladle"; no shop of that kind: its kind's)
		void Names()
		{
			for (int k = 0; k < static_cast<int>(std::size(EspIds::kFlyerOf)); ++k) {
				auto* b = BookOf(k);
				if (!b) {
					continue;
				}
				const auto*       s = ShopOfKind(k);
				const std::string want = s ? NameFor(*s) : Lang::F("Flyer: {shop}", fmt::arg("shop", Lang::T(sim::KindName(static_cast<sim::ShopKind>(k)))));
				if (!b->fullName.c_str() || want != b->fullName.c_str()) {
					Log(fmt::format("the {} flyer named '{}' (was '{}')", sim::KindName(static_cast<sim::ShopKind>(k)), want, b->fullName.c_str() ? b->fullName.c_str() : ""));
					b->fullName = want.c_str();
				}
				// its choice under "Give a flyer": the shop's name
				for (const auto& c : EspIds::kFlyerChoices) {
					auto* t = c.kind == k ? RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(c.topic)) : nullptr;
					const std::string say = s ? s->name : want;
					if (t && (!t->fullName.c_str() || say != t->fullName.c_str())) {
						Log(fmt::format("the choice for the {} flyer under 'Give a flyer' named '{}'", sim::KindName(static_cast<sim::ShopKind>(k)), say));
						t->fullName = say.c_str();
					}
				}
			}
		}

		// the name a flyer was given (the shop's, as printed), from its extra data
		std::string NameOn(const RE::ExtraDataList* a_x)
		{
			const auto* t = a_x ? a_x->GetByType<RE::ExtraTextDisplayData>() : nullptr;
			return t && t->displayName.c_str() ? std::string(t->displayName.c_str()) : std::string();
		}

		// the shop a flyer's for: by its name; one with none (printed by 0.21.0, which named only the first of each
		// ten) is your only shop's, if you have just the one
		Shops::Shop* ShopNamed(std::string_view a_name)
		{
			for (auto& s : Shops::All()) {
				if (NameFor(s) == a_name) {
					return &s;
				}
			}
			return a_name.empty() && Shops::All().size() == 1 ? &Shops::All().front() : nullptr;
		}

		// your flyers, each stack: its extra data (its name), how many
		template <class F>
		void ForEachStack(F a_f)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* book = Book();
			if (!player || !book) {
				return;
			}
			for (auto& [obj, data] : player->GetInventory([&](RE::TESBoundObject& a_o) { return &a_o == book; })) {
				auto& entry = data.second;
				int   listed = 0;
				if (entry && entry->extraLists) {
					for (auto* x : *entry->extraLists) {
						if (x) {
							const int n = (std::max)(1, x->GetCount());
							listed += n;
							a_f(x, n);
						}
					}
				}
				if (data.first > listed) {
					a_f(nullptr, data.first - listed);  // (ones with no name)
				}
			}
		}

		std::string Clock(int a_h)
		{
			a_h %= 24;
			return a_h == 0 ? std::string(Lang::T("midnight")) : a_h == 12 ? std::string(Lang::T("noon")) :
			       a_h < 12  ? Lang::F("{hour} am", fmt::arg("hour", a_h % 12 == 0 ? 12 : a_h % 12)) :
			                   Lang::F("{hour} pm", fmt::arg("hour", a_h % 12 == 0 ? 12 : a_h % 12));
		}

		// what a flyer says: the shop's name, what it is and deals in, its hours, and where to find it
		std::string Text(const Shops::Shop* a_s, const std::string& a_name)
		{
			std::string h = "<p align='center'><font size='14'>&nbsp;</font></p>";
			if (!a_s) {
				const std::string n = a_name.starts_with(Lang::T("Flyer: ")) ? a_name.substr(std::string(Lang::T("Flyer: ")).size()) : a_name;
				return h + "<p align='center'><font size='40'>" + n + "</font></p><p align='center'>" + Lang::T("Come and see what's on the shelves!") + "</p>";
			}
			const auto& pf = sim::Profile(a_s->kind);
			h += "<p align='center'><font size='42'>" + a_s->name + "</font></p>";
			h += "<p align='center'><font size='24'>" + std::string(Lang::T(sim::KindName(a_s->kind))) + "</font></p><p align='center'>&nbsp;</p>";
			h += "<p align='center'>" + Lang::F("Fine {goods}, at a fair price.", fmt::arg("goods", Lang::T(sim::TradeName(a_s->kind)))) + "</p>";
			h += "<p align='center'>" + Lang::F("Open {open} to {close}", fmt::arg("open", Clock(pf.openHour)), fmt::arg("close", Clock(pf.closeHour))) + "</p>";
			auto* b = World::ByID(a_s->building);
			if (auto* town = b ? TownOf(b->GetCurrentLocation()) : nullptr; town && town->GetName() && *town->GetName()) {
				h += "<p align='center'>" + Lang::F("Find us in {place}.", fmt::arg("place", town->GetName())) + "</p>";
			}
			h += "<p align='center'>&nbsp;</p><p align='center'>" + std::string(Lang::T("Come and see what's on the shelves!")) + "</p>";
			return h;
		}

		// ---- a flyer opened to read: its text the shop's, put in before the page is made from it
		struct BookMessage
		{
			static RE::UI_MESSAGE_RESULTS thunk(RE::BookMenu* a_this, RE::UIMessage& a_msg)
			{
				if (a_msg.type.get() == RE::UI_MESSAGE_TYPE::kShow) {
					auto* book = RE::BookMenu::GetTargetForm();
					if (const int k = KindOf(book); k >= 0) {
						RE::BookMenu::GetDescription() = Text(ShopOfKind(k), book->GetName()).c_str();
					} else if (book && book == Book()) {
						std::string name;
						if (auto* d = RE::BookMenu::GetDisplayData(); d && d->displayName.c_str()) {
							name = d->displayName.c_str();
						} else if (auto ref = RE::BookMenu::GetTargetReference()) {
							name = NameOn(&ref->extraList);
						}
						RE::BookMenu::GetDescription() = Text(ShopNamed(name), name).c_str();
					}
				}
				return func(a_this, a_msg);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// ---- "Give a flyer", said: one of yours taken (it's gone: they don't carry it), and the word of the shop with them
		void Give(RE::Actor* a_a, int a_kind)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* book = Book();
			if (!a_a || !player || !book) {
				Log(fmt::format("a flyer not handed over: {}", !a_a ? "nobody to give it to" : !book ? "the old flyer isn't in the game (Hearthshop.esp?)" : "no player"));
				return;
			}
			RE::ExtraDataList* pick = nullptr;
			Shops::Shop*       shop = nullptr;
			bool               any = false;
			RE::TESBoundObject* item = book;
			// the shop's flyer chosen ("Give a flyer" > its name); -1, the old flyer (named on its stack)
			if (a_kind >= 0) {
				if (CountOf(BookOf(a_kind)) <= 0) {
					Log(fmt::format("a flyer for the {} not handed over: none of them on you", sim::KindName(static_cast<sim::ShopKind>(a_kind))));
					return;
				}
				item = BookOf(a_kind);
				shop = ShopOfKind(a_kind);
				any = true;
			}
			if (!any) ForEachStack([&](RE::ExtraDataList* a_x, int) {
				auto* s = ShopNamed(NameOn(a_x));
				if (!any || (s && !shop)) {
					any = true;
					pick = a_x;
					shop = s;
				}
			});
			if (!any) {
				Log("an old flyer not handed over: none on you");
				return;
			}
			if (!shop && !Shops::All().empty()) {
				shop = &Shops::All().front();  // (a shop since renamed: the word goes to your first)
			}
			const char*       nm = a_a->GetDisplayFullName();
			const std::string who = nm && *nm ? nm : Lang::T("Someone");
			// (handed one before: they've no flyer to show for it now, so the line's there again; none taken twice)
			if (shop && std::find(shop->known.begin(), shop->known.end(), a_a->GetFormID()) != shop->known.end()) {
				World::Notify(Lang::F("{name} already knows of {shop}", fmt::arg("name", who), fmt::arg("shop", shop->name)));
				Log(fmt::format("{} ({:08X}) already knows of {}: no flyer taken", who, a_a->GetFormID(), shop->name));
				return;
			}
			// one, out of your pack and gone: nothing put in theirs (the word of it is Hearthshop's to keep: known, reach)
			player->RemoveItem(item, 1, RE::ITEM_REMOVE_REASON::kRemove, pick, nullptr);
			// and the line not offered them again (its condition: not in this faction)
			if (auto* given = RE::TESForm::LookupByID<RE::TESFaction>(World::Ours(EspIds::kFlyerGiven))) {
				a_a->AddToFaction(given, 0);
			}
			if (!shop) {
				Log(fmt::format("{} took a flyer, but you've no shop for the word of it to go to", who));
				return;
			}
			// someone who never comes in (a guard, a bodyguard, a wench...): they hand it on to someone of their town
			// who can, who comes in their place
			RE::Actor* comes = a_a;
			if (const char* why = Customers::NeverComes(a_a)) {
				comes = Customers::StandIn(a_a, *shop);
				if (comes) {
					const char* on = comes->GetDisplayFullName();
					World::Notify(Lang::F("{name} can't come, but hands it on to {other}", fmt::arg("name", who), fmt::arg("other", on && *on ? on : Lang::T("someone"))));
					Log(fmt::format("{} ({:08X}) never comes in ({}): the flyer handed on to {} ({:08X}), who comes in their place", who, a_a->GetFormID(), why,
						on && *on ? on : "?", comes->GetFormID()));
				} else {
					World::Notify(Lang::F("{name} can't come, but will spread the word", fmt::arg("name", who)));
					Log(fmt::format("{} ({:08X}) never comes in ({}), and nobody of theirs to hand it on to: only the word of it goes round", who, a_a->GetFormID(), why));
				}
			}
			// (the giver too: "already knows of" it if asked again)
			for (auto* k : { a_a, comes }) {
				if (k && std::find(shop->known.begin(), shop->known.end(), k->GetFormID()) == shop->known.end()) {
					shop->known.push_back(k->GetFormID());
					if (static_cast<int>(shop->known.size()) > Shops::kMaxKnown) {
						shop->known.erase(shop->known.begin());
					}
				}
			}
			if (auto* town = TownOf(a_a->GetCurrentLocation())) {
				auto       it = std::find_if(shop->reach.begin(), shop->reach.end(), [&](const Shops::Shop::Reach& r) { return r.loc == town->GetFormID(); });
				const bool fresh = it == shop->reach.end();
				if (fresh) {
					shop->reach.push_back({ town->GetFormID(), 0, 0, 0.0 });
					it = shop->reach.end() - 1;
				}
				if (auto* ws = a_a->GetWorldspace()) {
					it->world = ws->GetFormID();
				}
				++it->given;
				it->last = World::Hours();
				if (fresh) {
					World::Notify(Lang::F("Word of {shop} reaches {place}", fmt::arg("shop", shop->name), fmt::arg("place", Shops::PlaceName(town->GetFormID()))), "UIQuestNew");
					Shops::AddLog(*shop, Lang::F("Flyers handed out in {place}", fmt::arg("place", Shops::PlaceName(town->GetFormID()))), 0);
				}
			}
			shop->state.word = Shops::WordOfMouth(*shop);
			Log(fmt::format("{} took a flyer for {} ({} left)", who, shop->name, InPack(*shop)));
		}

		// talking to someone: whether "Give a flyer" can be offered, and if not why (the log), each condition as the
		// line has it: flyers on you, theirs, handed one already, Who comes in, the line's quest
		class DialogueSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_e || !a_e->opening || a_e->menuName != RE::DialogueMenu::MENU_NAME) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* mtm = RE::MenuTopicManager::GetSingleton();
				auto  sp = mtm ? mtm->speaker.get() : RE::NiPointer<RE::TESObjectREFR>{};
				auto* who = sp ? sp->As<RE::Actor>() : nullptr;
				if (!who) {
					return RE::BSEventNotifyControl::kContinue;
				}
				int mine = CountOf(Book());
				for (int k = 0; k < static_cast<int>(std::size(EspIds::kFlyerOf)); ++k) {
					mine += CountOf(BookOf(k));
				}
				auto*       given = RE::TESForm::LookupByID<RE::TESFaction>(World::Ours(EspIds::kFlyerGiven));
				auto*       q = RE::TESForm::LookupByID<RE::TESQuest>(World::Ours(EspIds::kFlyerQuest));
				auto*       npc = who->GetActorBase();
				const bool  female = npc && npc->GetSex() == RE::SEX::kFemale;
				const int   sex = Config::Get().customerSex;
				bool        theirs = false;
				if (auto* old = Book()) {
					const auto counts = who->GetInventoryCounts([&](RE::TESBoundObject& a_o) { return &a_o == old; });
					theirs = !counts.empty() && counts.begin()->second > 0;
				}
				const bool  had = given && who->IsInFaction(given);
				const bool  sexOk = sex == 0 || (sex == 1) == female;
				spdlog::info("Flyers: talking to {} ({:08X}, {}): 'Give a flyer' {} (flyers on you {}, one of theirs {}, handed one already {}, Who comes in {} for them, the line's quest {})",
					who->GetDisplayFullName() ? who->GetDisplayFullName() : "?", who->GetFormID(), female ? "a woman" : "a man",
					mine > 0 && !theirs && !had && sexOk && q && q->IsRunning() ? "offered" : "not offered", mine, theirs ? "yes" : "no", had ? "yes" : "no",
					sexOk ? "lets it" : (sex == 1 ? "is women only" : "is men only"), q ? (q->IsRunning() ? "running" : "not running") : "missing");
				// and as the game weighs it: the topic, its line, and each of the line's conditions, said to them by you
				auto* topic = RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(0xF03));
				auto* info = RE::TESForm::LookupByID<RE::TESTopicInfo>(World::Ours(0xF04));
				std::string items;
				if (info) {
					auto* player = RE::PlayerCharacter::GetSingleton();
					int   i = 0;
					for (auto* c = info->objConditions.head; c; c = c->next, ++i) {
						RE::ConditionCheckParams params(who, player);
						items += fmt::format(" [{}: function {} {}]", i, static_cast<int>(c->data.functionData.function.underlying()), c->IsTrue(params) ? "true" : "false");
					}
					spdlog::info("Flyers:   the game's own weighing: topic {} ({} line(s), quest {}, branch {}), its line {}: {}{}", topic ? "there" : "missing",
						topic ? topic->numTopicInfos : 0, topic && topic->ownerQuest ? (topic->ownerQuest->IsRunning() ? "running" : "not running") : "none",
						topic && topic->ownerBranch ? "set" : "none", info->objConditions.IsTrue(who, player) ? "passes" : "fails", items.empty() ? " (no conditions)" : "", items);
				} else {
					spdlog::info("Flyers:   the game's own weighing: its line (F04) isn't in the game");
				}
				// and what the menu then lists (a moment on: it's made as the menu opens): its topics, and whether the
				// line's branch is among the top-level ones the game took, or a blocking branch kept the rest out
				std::thread([]() {
					std::this_thread::sleep_for(std::chrono::milliseconds(600));
					SKSE::GetTaskInterface()->AddTask([]() {
						auto* m = RE::MenuTopicManager::GetSingleton();
						if (!m) {
							return;
						}
						std::string shown;
						if (m->dialogueList) {
							for (auto* d : *m->dialogueList) {
								if (d) {
									shown += fmt::format(" '{}' ({:08X});", d->topicText.c_str(), d->parentTopic ? d->parentTopic->GetFormID() : 0);
								}
							}
						}
						auto* branch = RE::TESForm::LookupByID<RE::BGSDialogueBranch>(World::Ours(0xF02));
						bool  ours = false;
						std::string blocking;
						for (auto* b : m->topLevelBranches) {
							ours = ours || b == branch;
						}
						for (auto* b : m->blockingBranches) {
							blocking += fmt::format(" {:08X}", b ? b->GetFormID() : 0);
						}
						spdlog::info("Flyers:   the menu lists:{} (the line's branch {} the {} top-level branch(es) taken; blocking branches:{})", shown.empty() ? " nothing" : shown,
							ours ? "among" : "not among", m->topLevelBranches.size(), blocking.empty() ? " none" : blocking);
					});
				}).detach();
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		class TopicSink final : public RE::BSTEventSink<RE::TESTopicInfoEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent* a_e, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
			{
				// one of the choices under "Give a flyer": which shop's, taken or turned down (by chance: HSFlyerChance)
				int  kind = -2;
				bool no = false;
				for (const auto& c : EspIds::kFlyerChoices) {
					if (a_e && a_e->topicInfoFormID == World::Ours(c.info)) {
						kind = c.kind;
					} else if (a_e && c.no && a_e->topicInfoFormID == World::Ours(c.no)) {
						kind = c.kind;
						no = true;
					}
				}
				if (kind == -2) {
					return RE::BSEventNotifyControl::kContinue;
				}
				auto* a = a_e->speakerRef ? a_e->speakerRef->As<RE::Actor>() : nullptr;
				const bool begin = a_e->type.get() == RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin;
				Log(fmt::format("{} ({}) {} its {} line for the {} flyer ({:08X})", a && a->GetDisplayFullName() ? a->GetDisplayFullName() : "someone",
					a ? fmt::format("{:08X}", a->GetFormID()) : std::string("no actor"), begin ? "began" : "ended", no ? "'not interested'" : "'taken'",
					kind >= 0 ? sim::KindName(static_cast<sim::ShopKind>(kind)) : "old", a_e->topicInfoFormID));
				if (!a) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const RE::FormID id = a->GetFormID();
				if (no) {
					// "Nah, not interested": the flyer stays yours; not asked again
					if (a_e->type.get() == RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin) {
						SKSE::GetTaskInterface()->AddTask([id]() {
							auto* who = RE::TESForm::LookupByID<RE::Actor>(id);
							if (auto* given = RE::TESForm::LookupByID<RE::TESFaction>(World::Ours(EspIds::kFlyerGiven)); who && given) {
								who->AddToFaction(given, 0);
							}
							Log(fmt::format("{} turned a flyer down", who && who->GetDisplayFullName() ? who->GetDisplayFullName() : "someone"));
						});
					}
					return RE::BSEventNotifyControl::kContinue;
				}
				if (a_e->type.get() == RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin) {
					SKSE::GetTaskInterface()->AddTask([id, kind]() { Give(RE::TESForm::LookupByID<RE::Actor>(id), kind); });
				} else {
					// the line done: a hum over it, in their own voice (the game's own idle lines)
					SKSE::GetTaskInterface()->AddTask([id]() {
						if (auto* who = RE::TESForm::LookupByID<RE::Actor>(id)) {
							Talk::Say(who, EspIds::ChatPool::Hum);  // (only a hum their voice has)
						}
					});
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
	}

	std::string NameFor(const Shops::Shop& a_shop) { return Lang::F("Flyer: {shop}", fmt::arg("shop", a_shop.name)); }

	int InPack(const Shops::Shop& a_shop)
	{
		int n = CountOf(BookOf(static_cast<int>(a_shop.kind)));
		ForEachStack([&](RE::ExtraDataList* a_x, int a_n) {
			if (ShopNamed(NameOn(a_x)) == &a_shop) {
				n += a_n;
			}
		});
		return n;
	}

	bool Print(Shops::Shop& a_shop, int a_count, std::string& a_why)
	{
		auto*     player = RE::PlayerCharacter::GetSingleton();
		auto*     book = BookOf(static_cast<int>(a_shop.kind));
		const int n = (std::min)(a_count, kMaxInPack - InPack(a_shop));
		if (!player || !book) {
			a_why = Lang::T("Hearthshop.esp is missing or out of date");
			Log(fmt::format("{}: flyers not printed: its flyer (kind {}) isn't in the game", a_shop.name, static_cast<int>(a_shop.kind)));
			return false;
		}
		if (n <= 0) {
			a_why = Lang::F("You have {count} already: hand some out first", fmt::arg("count", InPack(a_shop)));
			Log(fmt::format("{}: flyers not printed: {} on you already (at most {})", a_shop.name, InPack(a_shop), kMaxInPack));
			return false;
		}
		const int cost = n * Config::Get().flyerPrice;
		if (player->GetGoldAmount() < cost) {
			a_why = Lang::F("Printing {count} costs {gold} gold", fmt::arg("count", n), fmt::arg("gold", cost));
			Log(fmt::format("{}: flyers not printed: {} gold for {}, you carry {}", a_shop.name, cost, n, player->GetGoldAmount()));
			return false;
		}
		if (cost > 0) {
			player->RemoveItem(World::Gold(), cost, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
		}
		// the shop's own flyer, plain (its name is the item's: Names)
		Names();
		player->AddObjectToContainer(book, nullptr, n, nullptr);
		Shops::AddLog(a_shop, Lang::F("Had {count} flyers printed", fmt::arg("count", n)), 0);
		Log(fmt::format("{}: {} flyers printed for {} gold ({:08X}, '{}'): {} of them on you now", a_shop.name, n, cost, book->GetFormID(), book->GetName(), InPack(a_shop)));
		return true;
	}

	void Tick(float a_dt)
	{
		static float s_in = 0.0f;
		if ((s_in -= a_dt) > 0.0f) {
			return;
		}
		s_in = 1.0f;
		Names();  // (a shop renamed: its flyers, those you carry too, go by the new name)
		// how likely someone takes one: your Speech (15: 46 in a hundred; 100: 80)
		if (auto* g = RE::TESForm::LookupByID<RE::TESGlobal>(World::Ours(EspIds::kFlyerChance))) {
			auto*       pl = RE::PlayerCharacter::GetSingleton();
			const float speech = pl && pl->AsActorValueOwner() ? pl->AsActorValueOwner()->GetActorValue(RE::ActorValue::kSpeech) : 15.0f;
			const float v = std::clamp(40.0f + speech * 0.4f, 25.0f, 85.0f);
			if (std::fabs(g->value - v) > 0.01f) {
				Log(fmt::format("the chance someone takes one: {:.0f} in a hundred (your Speech {:.0f})", v, speech));
			}
			g->value = v;
		}
		// the line to give one only for whom the shops take (Who comes in: everyone, women, men)
		const int who = Config::Get().customerSex;
		auto* any = RE::TESForm::LookupByID<RE::TESGlobal>(World::Ours(EspIds::kFlyerAnySex));
		auto* sex = RE::TESForm::LookupByID<RE::TESGlobal>(World::Ours(EspIds::kFlyerSex));
		const float wantAny = who == 0 ? 1.0f : 0.0f, wantSex = who == 1 ? 1.0f : 0.0f;  // (GetIsSex Female: 1 a woman, 0 a man)
		if ((any && any->value != wantAny) || (sex && sex->value != wantSex) || !any || !sex) {
			static int s_told = -1;
			if (s_told != who) {
				s_told = who;
				Log(fmt::format("'Give a flyer' for {} (HSFlyerAnySex {}, HSFlyerSex {}){}", who == 0 ? "everyone" : who == 1 ? "women only" : "men only", wantAny, wantSex,
					!any || !sex ? ": a global isn't in the game (Hearthshop.esp?)" : ""));
			}
		}
		if (any) {
			any->value = wantAny;
		}
		if (sex) {
			sex->value = wantSex;
		}
	}

	RE::BGSLocation* TownOf(RE::BGSLocation* a_loc)
	{
		for (auto* l = a_loc; l; l = l->parentLoc) {
			if (l->HasKeywordString("LocTypeCity") || l->HasKeywordString("LocTypeTown") || l->HasKeywordString("LocTypeSettlement")) {
				return l;
			}
			if (l->HasKeywordString("LocTypeHold")) {
				break;  // (a hold's too wide: the place below it, or nothing)
			}
		}
		return a_loc && !a_loc->HasKeywordString("LocTypeHold") ? a_loc : nullptr;
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BookMenu[0] };
		BookMessage::func = vtbl.write_vfunc(0x4, BookMessage::thunk);
		if (auto* src = RE::ScriptEventSourceHolder::GetSingleton()) {
			static TopicSink s_topics;
			src->AddEventSink<RE::TESTopicInfoEvent>(&s_topics);
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			static DialogueSink s_dialogue;
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&s_dialogue);
		}
		spdlog::info("Flyers: the note's text and the line to give one hooked ({})", Book() ? "the note's there" : "no note: Hearthshop.esp out of date");
	}

	void GameLoaded()
	{
		// (a quest new to a save that already has the plugin doesn't start on its own: started here)
		auto* q = RE::TESForm::LookupByID<RE::TESQuest>(World::Ours(EspIds::kFlyerQuest));
		if (q && !q->IsRunning()) {
			const bool ok = q->Start();
			spdlog::info("Flyers: the line's quest {}", ok ? "started" : "couldn't be started");
		}
		// what the line's made of, as the game has it (each piece missing is named)
		auto* topic = RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(0xF03));
		auto* branch = RE::TESForm::LookupByID<RE::BGSDialogueBranch>(World::Ours(0xF02));
		int   choices = 0;
		for (const auto& c : EspIds::kFlyerChoices) {
			choices += RE::TESForm::LookupByID<RE::TESTopic>(World::Ours(c.topic)) ? 1 : 0;
		}
		int books = Book() ? 1 : 0;
		for (int k = 0; k < static_cast<int>(std::size(EspIds::kFlyerOf)); ++k) {
			books += BookOf(k) ? 1 : 0;
		}
		Log(fmt::format("on loading: the line's quest {}, its branch {}, 'Give a flyer' {} ({} line(s)), {} of {} choices, {} of {} flyers in the game, {} on you",
			q ? (q->IsRunning() ? "running" : "not running") : "missing", branch ? "there" : "missing", topic ? "there" : "missing", topic ? topic->numTopicInfos : 0, choices,
			std::size(EspIds::kFlyerChoices), books, std::size(EspIds::kFlyerOf) + 1, [] {
				int n = CountOf(Book());
				for (int k = 0; k < static_cast<int>(std::size(EspIds::kFlyerOf)); ++k) {
					n += CountOf(BookOf(k));
				}
				return n;
			}()));
	}
}
