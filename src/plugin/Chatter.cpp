// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Chatter.h"

#include "Config.h"
#include "Staff.h"

namespace Chatter
{
	namespace
	{
		bool On() { return Config::Get().logChatter; }

		template <class... Args>
		void Log(fmt::format_string<Args...> a_fmt, Args&&... a_args)
		{
			if (On()) {
				spdlog::info("[chatter] {}", fmt::format(a_fmt, std::forward<Args>(a_args)...));
			}
		}

		const char* TopicName(RE::FormID a_t)
		{
			switch (a_t) {
			case Staff::kTopicHello: return "hello";
			case Staff::kTopicGoodbye: return "goodbye";
			case Staff::kTopicIdle: return "idle";
			default: return "topic";
			}
		}

		std::string NameOf(RE::TESObjectREFR* a_r)
		{
			const char* n = a_r ? a_r->GetDisplayFullName() : nullptr;
			return n && *n ? n : "?";
		}

		int SitOf(RE::Actor* a_a)
		{
			auto* st = a_a ? a_a->AsActorState() : nullptr;
			return st ? static_cast<int>(st->GetSitSleepState()) : -1;
		}

		// the speaker as they were at the last look
		struct State
		{
			bool         loaded = false, disabled = false, dead = false;
			RE::FormID   cell = 0, package = 0;
			int          sit = -1;
			RE::NiPoint3 pos{};
		};

		State StateOf(RE::Actor* a_a)
		{
			State s;
			if (!a_a) {
				return s;
			}
			s.loaded = a_a->Is3DLoaded();
			s.disabled = a_a->IsDisabled();
			s.dead = a_a->IsDead();
			auto* c = a_a->GetParentCell();
			s.cell = c ? c->GetFormID() : 0;
			auto* p = a_a->GetCurrentPackage();
			s.package = p ? p->GetFormID() : 0;
			s.sit = SitOf(a_a);
			s.pos = a_a->GetPosition();
			return s;
		}

		struct Line
		{
			RE::FormID  actor = 0;
			std::string name;
			RE::FormID  topic = 0;
			RE::FormID  info = 0;
			float       saidAt = 0.0f, begunAt = -1.0f, endedAt = -1.0f;
			bool        subUp = false, subSeen = false, stuck = false, cutOff = false;
			float       subFrom = -1.0f;
			std::string sub;
			State       st;
			int         changes = 0;  // (things that happened to them while it played)
		};

		std::mutex        g_lock;  // (the topic events may come from another thread: they're queued in under it)
		std::vector<Line> g_lines;
		float             g_t = 0.0f, g_look = 0.0f;

		// anyone's subtitle up long: told once each (who, and its text)
		std::map<std::pair<RE::FormID, std::string>, float> g_others;
		std::set<std::pair<RE::FormID, std::string>>        g_othersTold;

		Line* Find(RE::FormID a_actor, bool a_notBegun)
		{
			for (auto it = g_lines.rbegin(); it != g_lines.rend(); ++it) {
				if (it->actor == a_actor && (!a_notBegun || it->begunAt < 0.0f)) {
					return &*it;
				}
			}
			return nullptr;
		}

		void OnTopic(RE::FormID a_actor, RE::FormID a_info, bool a_begin)
		{
			std::scoped_lock l(g_lock);
			Line* ln = a_begin ? Find(a_actor, true) : nullptr;
			if (!a_begin) {
				for (auto it = g_lines.rbegin(); it != g_lines.rend(); ++it) {
					if (it->actor == a_actor && it->begunAt >= 0.0f && it->endedAt < 0.0f && (it->info == a_info || !a_info)) {
						ln = &*it;
						break;
					}
				}
			}
			if (!ln) {
				return;  // (not one of ours: someone else's line)
			}
			if (a_begin) {
				ln->begunAt = g_t;
				ln->info = a_info;
				Log("{} ({:08X}): line {:08X} began ({}, {:.1f} s after the Say)", ln->name, ln->actor, a_info, TopicName(ln->topic), g_t - ln->saidAt);
			} else {
				ln->endedAt = g_t;
				Log("{} ({:08X}): line {:08X} ended after {:.1f} s{}", ln->name, ln->actor, ln->info, g_t - ln->begunAt,
					ln->subUp ? " (its subtitle still up)" : "");
			}
		}

		class TopicSink final : public RE::BSTEventSink<RE::TESTopicInfoEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent* a_e, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
			{
				if (!a_e || !a_e->speakerRef || !On()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const RE::FormID id = a_e->speakerRef->GetFormID();
				const RE::FormID info = a_e->topicInfoFormID;
				const bool       begin = a_e->type.get() == RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin;
				OnTopic(id, info, begin);
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// what's on screen now: each speaker's subtitle text
		std::map<RE::FormID, std::pair<std::string, float>> Subtitles()
		{
			std::map<RE::FormID, std::pair<std::string, float>> out;
			auto* sm = RE::SubtitleManager::GetSingleton();
			if (!sm) {
				return out;
			}
			RE::BSSpinLockGuard guard(sm->lock);
			for (auto& s : sm->subtitles) {
				auto r = s.speaker.get();
				if (r) {
					out[r->GetFormID()] = { s.subtitle.c_str() ? s.subtitle.c_str() : "", s.targetDistance };
				}
			}
			return out;
		}

		// anything that happened to them since the last look, while their line was playing
		void Changes(Line& a_ln, RE::Actor* a_a)
		{
			const State now = StateOf(a_a);
			const State& was = a_ln.st;
			auto tell = [&](const std::string& a_what) {
				++a_ln.changes;
				Log("{} ({:08X}): while saying {:08X} ({:.1f} s in): {}", a_ln.name, a_ln.actor, a_ln.info, g_t - a_ln.saidAt, a_what);
			};
			if (!a_a) {
				if (was.loaded) {
					tell("gone (no longer in the game)");
				}
				a_ln.st = State{};
				return;
			}
			if (was.loaded != now.loaded) {
				tell(now.loaded ? "their 3D loaded" : "their 3D UNLOADED");
			}
			if (was.disabled != now.disabled) {
				tell(now.disabled ? "DISABLED" : "enabled");
			}
			if (!was.dead && now.dead) {
				tell("died");
			}
			if (was.cell != now.cell) {
				tell(fmt::format("moved to another cell ({:08X} to {:08X})", was.cell, now.cell));
			} else if (const float d = was.pos.GetDistance(now.pos); d > 150.0f) {
				tell(fmt::format("MOVED {:.0f} units at once (teleported)", d));
			}
			if (was.package != now.package) {
				tell(fmt::format("package {:08X} to {:08X}", was.package, now.package));
			}
			if (was.sit != now.sit) {
				tell(fmt::format("sit state {} to {} (0 standing; 2-4 sitting down / sat / getting up)", was.sit, now.sit));
			}
			a_ln.st = now;
		}

		void Look()
		{
			const auto subs = Subtitles();
			std::scoped_lock l(g_lock);
			for (auto& ln : g_lines) {
				auto*      a = RE::TESForm::LookupByID<RE::Actor>(ln.actor);
				const auto it = subs.find(ln.actor);
				const bool up = it != subs.end();
				if (up && !ln.subUp) {
					ln.subUp = ln.subSeen = true;
					ln.subFrom = g_t;
					ln.sub = it->second.first;
					Log("{} ({:08X}): subtitle up: \"{}\" ({:.0f} units from you)", ln.name, ln.actor, ln.sub, it->second.second);
				} else if (!up && ln.subUp) {
					ln.subUp = false;
					Log("{} ({:08X}): subtitle gone after {:.1f} s{}", ln.name, ln.actor, g_t - ln.subFrom, ln.stuck ? " (it had been stuck)" : "");
				}
				const bool playing = ln.endedAt < 0.0f || ln.subUp;
				if (playing) {
					Changes(ln, a);
				}
				if (ln.subUp && !ln.stuck) {
					const bool afterEnd = ln.endedAt >= 0.0f && g_t - ln.endedAt > 2.0f;
					const bool longUp = g_t - ln.subFrom > 15.0f;
					const bool noLine = ln.begunAt < 0.0f && g_t - ln.saidAt > 3.0f;
					if (afterEnd || longUp || noLine) {
						ln.stuck = true;
						const State s = StateOf(a);
						Log("STUCK: {} ({:08X}) \"{}\" ({}, line {:08X}): {}; {} thing(s) happened to them while it played; now: {}, {}, cell {:08X}, package {:08X}, sit {}",
							ln.name, ln.actor, ln.sub, TopicName(ln.topic), ln.info,
							afterEnd ? fmt::format("still up {:.1f} s after the line ended", g_t - ln.endedAt) :
							longUp   ? fmt::format("up {:.1f} s and the line {}", g_t - ln.subFrom, ln.endedAt < 0.0f ? "never ended" : "ended") :
									   "up, but the game never began the line",
							ln.changes, !a ? "gone" : s.loaded ? "loaded" : "unloaded", s.disabled ? "disabled" : "enabled", s.cell, s.package, s.sit);
					}
				}
				if (ln.begunAt < 0.0f && !ln.subSeen && g_t - ln.saidAt > 5.0f && !ln.cutOff) {
					ln.cutOff = true;  // (the game had no line of the topic's for them, or the Say never ran)
					Log("{} ({:08X}): the game never began a line of the {} topic ({:.0f} s after the Say)", ln.name, ln.actor, TopicName(ln.topic), g_t - ln.saidAt);
				}
			}
			// done with: ended (or never begun) and its subtitle gone; or followed for a minute
			std::erase_if(g_lines, [](const Line& ln) {
				const bool over = (ln.endedAt >= 0.0f || ln.cutOff) && !ln.subUp;
				if (over && ln.subSeen && !ln.stuck) {
					Log("{} ({:08X}): line {:08X} done cleanly ({} thing(s) happened while it played)", ln.name, ln.actor, ln.info, ln.changes);
				}
				if (!over && g_t - ln.saidAt > 60.0f) {
					Log("{} ({:08X}): line {:08X} still not done after a minute{}: no longer followed", ln.name, ln.actor, ln.info, ln.subUp ? " (subtitle up)" : "");
					return true;
				}
				return over;
			});
			// anyone else's subtitle up 15 s and more: logged once (another mod's, or the game's)
			std::set<std::pair<RE::FormID, std::string>> seen;
			for (const auto& [id, s] : subs) {
				if (Find(id, false)) {
					continue;  // (ours: followed above)
				}
				const auto key = std::make_pair(id, s.first);
				seen.insert(key);
				auto [it, fresh] = g_others.try_emplace(key, g_t);
				if (!fresh && g_t - it->second > 15.0f && g_othersTold.insert(key).second) {
					auto* r = RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
					auto* b = r ? r->GetBaseObject() : nullptr;
					Log("someone else's subtitle up {:.0f} s (not Hearthshop's chatter): {} ({:08X}, base {:08X}): \"{}\"", g_t - it->second, NameOf(r), id,
						b ? b->GetFormID() : 0, s.first);
				}
			}
			std::erase_if(g_others, [&](const auto& kv) { return !seen.contains(kv.first); });
			std::erase_if(g_othersTold, [&](const auto& k) { return !seen.contains(k); });
		}
	}

	void Install()
	{
		if (auto* src = RE::ScriptEventSourceHolder::GetSingleton()) {
			static TopicSink s_topics;
			src->AddEventSink<RE::TESTopicInfoEvent>(&s_topics);
		}
	}

	void Said(RE::Actor* a_actor, RE::FormID a_topic, bool a_sent)
	{
		if (!On() || !a_actor) {
			return;
		}
		const State s = StateOf(a_actor);
		Log("{} ({:08X}) told to say a {} line ({:08X}){}: {}, cell {:08X}, package {:08X}, sit {}", NameOf(a_actor), a_actor->GetFormID(), TopicName(a_topic), a_topic,
			a_sent ? "" : ": the Say COULDN'T be sent", s.loaded ? "loaded" : "unloaded", s.cell, s.package, s.sit);
		if (!a_sent) {
			return;
		}
		std::scoped_lock l(g_lock);
		Line ln;
		ln.actor = a_actor->GetFormID();
		ln.name = NameOf(a_actor);
		ln.topic = a_topic;
		ln.saidAt = g_t;
		ln.st = s;
		g_lines.push_back(std::move(ln));
	}

	void Tick(float a_dt)
	{
		g_t += a_dt;
		if (!On() || g_t - g_look < 0.2f) {
			return;
		}
		g_look = g_t;
		Look();
	}
}
