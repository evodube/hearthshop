// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Pictures.h"

#include "Config.h"
#include "EspIds.h"
#include "Icons.h"
#include "Placement.h"
#include "World.h"

#include <deque>
#include <thread>
#include <unordered_set>
#include <wincodec.h>

#include "phantasm/Phantasm_API.h"  // Phantasm's public API (MIT, src/phantasm/LICENSE-Phantasm.txt)

namespace Pictures
{
	namespace
	{
		namespace PA = PHANTASM_API;

		const PA::Interface1* g_ph = nullptr;
		PA::ClientId          g_client = 0;
		bool                  g_canView = false;

		std::mutex                                   g_mtx;
		std::unordered_map<std::string, std::string> g_items;      // key -> file (pics)
		// (a folder of their own since the head's been put in the middle: the ones from before are drawn again)
		constexpr const char* kPeople = "people";
		std::unordered_map<std::string, std::string> g_portraits;  // key -> file (portraits)
		std::atomic<std::uint32_t>                   g_stamp{ 1 };

		// what's wanted, and what's being drawn (one shot of ours at a time)
		std::deque<RE::FormID>                                          g_wantItems;
		std::unordered_set<RE::FormID>                                  g_asked;         // items asked for this game
		std::unordered_set<RE::FormID>                                  g_askedIcon;     // items asked of Hearthshop's own drawing
		std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_retryAt;
		std::unordered_set<RE::FormID>                                  g_wantPeople;
		std::unordered_set<RE::FormID>                                  g_drawnPeople;  // this game
		std::unordered_set<RE::FormID>                                  g_retake;
		bool                                                            g_shooting = false;
		std::chrono::steady_clock::time_point                           g_shotSince{};

		// the live view
		PA::ViewId g_view = 0;
		RE::FormID g_viewBase = 0;
		void (*g_sink)(RE::FormID, const std::string&) = nullptr;

		std::filesystem::path Folder(const char* a_sub)
		{
			std::error_code ec;
			return std::filesystem::absolute(std::filesystem::path("Data\\Magelight\\Hearthshop") / a_sub, ec);
		}

		std::string Key(const RE::TESForm* a_form)
		{
			std::string   file = "FF";
			std::uint32_t id = a_form->GetFormID();
			if (const auto* f = a_form->GetFile(0); f && (a_form->GetFormID() >> 24) != 0xFF) {
				file = std::string(f->GetFilename());
				id = a_form->GetLocalFormID();
			}
			for (auto& c : file) {
				if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') {
					c = '_';
				}
			}
			return fmt::format("{}_{:06X}", file, id);
		}
		// a person's: "_stood" since they're only drawn stood up (those from before, some sat at a bench or leaning on the
		// counter as they were just then, are let go and drawn again)
		std::string PersonKey(const RE::TESForm* a_form) { return Key(a_form) + "_stood"; }
		constexpr std::string_view kStood = "_stood";

		// up on their feet, out of any chair, bench, bed or lean (a Cutout draws them as they are just then)
		bool Standing(RE::Actor* a_a)
		{
			const auto* st = a_a->AsActorState();
			return st->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && st->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal &&
			       !a_a->GetOccupiedFurniture();
		}

		// ---- saving (a worker thread): a PNG with its alpha
		bool WritePng(const std::filesystem::path& a_path, const std::vector<std::uint8_t>& a_bgra, unsigned a_w, unsigned a_h)
		{
			const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			bool          ok = false;
			{
				IWICImagingFactory*    fac = nullptr;
				IWICStream*            st = nullptr;
				IWICBitmapEncoder*     enc = nullptr;
				IWICBitmapFrameEncode* fr = nullptr;
				IPropertyBag2*         props = nullptr;
				do {
					if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) {
						break;
					}
					if (FAILED(fac->CreateStream(&st)) || FAILED(st->InitializeFromFilename(a_path.c_str(), GENERIC_WRITE))) {
						break;
					}
					if (FAILED(fac->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(st, WICBitmapEncoderNoCache))) {
						break;
					}
					if (FAILED(enc->CreateNewFrame(&fr, &props)) || FAILED(fr->Initialize(props)) || FAILED(fr->SetSize(a_w, a_h))) {
						break;
					}
					WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
					if (FAILED(fr->SetPixelFormat(&fmt)) ||
						FAILED(fr->WritePixels(a_h, a_w * 4, static_cast<UINT>(a_bgra.size()), const_cast<BYTE*>(a_bgra.data()))) || FAILED(fr->Commit()) ||
						FAILED(enc->Commit())) {
						break;
					}
					ok = true;
				} while (false);
				for (IUnknown* u : std::initializer_list<IUnknown*>{ props, fr, enc, st, fac }) {
					if (u) {
						u->Release();
					}
				}
			}
			if (SUCCEEDED(co)) {
				CoUninitialize();
			}
			return ok;
		}

		void Save(const char* a_sub, std::string a_key, std::vector<std::uint8_t> a_bgra, unsigned a_w, unsigned a_h, bool a_dated)
		{
			std::thread([sub = std::string(a_sub), key = std::move(a_key), px = std::move(a_bgra), a_w, a_h, a_dated]() {
				std::error_code ec;
				const auto      dir = Folder(sub.c_str());
				std::filesystem::create_directories(dir, ec);
				const auto secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				const std::string name = a_dated ? fmt::format("{}.{}.png", key, secs) : key + ".png";
				if (!WritePng(dir / name, px, a_w, a_h)) {
					spdlog::warn("Pictures: couldn't write {}\\{}", sub, name);
					return;
				}
				std::string old;
				{
					std::lock_guard lk(g_mtx);
					auto& map = sub == "pics" ? g_items : g_portraits;
					old = map[key];
					map[key] = name;
				}
				if (!old.empty() && old != name) {
					std::filesystem::remove(dir / old, ec);
				}
				++g_stamp;
			}).detach();
		}

		float SrgbToLinear(float a_c) { return a_c <= 0.04045f ? a_c / 12.92f : std::pow((a_c + 0.055f) / 1.055f, 2.4f); }
		float LinearToSrgb(float a_c) { return a_c <= 0.0031308f ? a_c * 12.92f : 1.055f * std::pow(a_c, 1.0f / 2.4f) - 0.055f; }

		// Phantasm's still: sRGB, premultiplied by alpha in linear light. Out: straight-alpha BGRA, cut to what's drawn
		bool CutOut(const PA::Still& a_s, std::vector<std::uint8_t>& a_out, unsigned& a_w, unsigned& a_h, bool a_person)
		{
			const unsigned w = a_s.width, h = a_s.height;
			unsigned       x0 = w, y0 = h, x1 = 0, y1 = 0;
			for (unsigned y = 0; y < h; ++y) {
				for (unsigned x = 0; x < w; ++x) {
					if (a_s.rgba[(static_cast<std::size_t>(y) * w + x) * 4 + 3] > 6) {
						x0 = (std::min)(x0, x), x1 = (std::max)(x1, x), y0 = (std::min)(y0, y), y1 = (std::max)(y1, y);
					}
				}
			}
			if (x1 < x0 || y1 < y0) {
				return false;
			}
			if (a_person) {
				// someone: the head in the middle, however their arms and skirts fall (the frame centres the picture, and
				// a hand out to one side had her standing off to the other). The head: the top tenth of them
				double         sum = 0.0, wsum = 0.0;
				const unsigned hy = y0 + (y1 - y0) / 10;
				for (unsigned y = y0; y <= hy; ++y) {
					for (unsigned x = x0; x <= x1; ++x) {
						const double al = a_s.rgba[(static_cast<std::size_t>(y) * w + x) * 4 + 3];
						sum += al * x, wsum += al;
					}
				}
				if (wsum > 0.0) {
					const int c = static_cast<int>(sum / wsum + 0.5);
					const int half = (std::max)(c - static_cast<int>(x0), static_cast<int>(x1) - c);
					x0 = static_cast<unsigned>((std::max)(0, c - half));
					x1 = static_cast<unsigned>((std::min)(static_cast<int>(w) - 1, c + half));
				}
			}
			const unsigned m = 6;
			x0 = x0 > m ? x0 - m : 0, y0 = y0 > m ? y0 - m : 0, x1 = (std::min)(w - 1, x1 + m), y1 = (std::min)(h - 1, y1 + m);
			a_w = x1 - x0 + 1, a_h = y1 - y0 + 1;
			a_out.assign(static_cast<std::size_t>(a_w) * a_h * 4, 0);
			static float dec[256];
			static bool  once = [] {
                for (int i = 0; i < 256; ++i) {
                    dec[i] = SrgbToLinear(i / 255.0f);
                }
                return true;
			}();
			(void)once;
			for (unsigned y = 0; y < a_h; ++y) {
				const std::uint8_t* in = a_s.rgba + ((static_cast<std::size_t>(y0 + y) * w) + x0) * 4;
				std::uint8_t*       out = a_out.data() + static_cast<std::size_t>(y) * a_w * 4;
				for (unsigned x = 0; x < a_w; ++x, in += 4, out += 4) {
					const std::uint8_t a = in[3];
					if (!a) {
						continue;
					}
					const float af = a / 255.0f;
					auto        un = [&](std::uint8_t c) {
                        return static_cast<std::uint8_t>(std::clamp(LinearToSrgb((std::min)(1.0f, dec[c] / af)) * 255.0f + 0.5f, 0.0f, 255.0f));
					};
					out[0] = un(in[2]), out[1] = un(in[1]), out[2] = un(in[0]), out[3] = a;
				}
			}
			return true;
		}

		// A good drawn from several sides at once (a weapon, a shield), the one kept that shows the most of it: the flat
		// of a blade, an axe's head side on, a shield's face. Phantasm looks from the item's own inventory side, which
		// for many models is a blade's edge, an axe's thin edge, a shield's back
		struct Sides
		{
			int                       left = 0;
			float                     best = -1.0f;
			std::vector<std::uint8_t> px;
			unsigned                  w = 0, h = 0;
			int                       turn = 0;
			bool                      any = false;
			std::string               why;
		};

		struct Job
		{
			RE::FormID             id = 0;
			bool                   person = false;
			std::string            key;
			std::shared_ptr<Sides> sides;
			int                    turn = 0;
		};

		// how much of the square round it a still fills (seen side on, a sword's a line; flat on, a blade and a guard)
		float Fill(const PA::Still& a_s)
		{
			unsigned x0 = a_s.width, y0 = a_s.height, x1 = 0, y1 = 0;
			std::size_t n = 0;
			for (unsigned y = 0; y < a_s.height; ++y) {
				const std::uint8_t* row = a_s.rgba + static_cast<std::size_t>(y) * a_s.width * 4;
				for (unsigned x = 0; x < a_s.width; ++x) {
					if (row[x * 4 + 3] > 24) {
						++n;
						x0 = (std::min)(x0, x), x1 = (std::max)(x1, x), y0 = (std::min)(y0, y), y1 = (std::max)(y1, y);
					}
				}
			}
			if (!n) {
				return 0.0f;
			}
			const float side = static_cast<float>((std::max)(x1 - x0, y1 - y0) + 1);
			return static_cast<float>(n) / (side * side);
		}

		bool TryAgainLater(std::string_view a_r)
		{
			return a_r == "busy" || a_r == "timed-out" || a_r == "not-drawn" || a_r == "read-failed" || a_r == "gpu-unavailable" || a_r == "cancelled";
		}

		void OnStill(const PA::Still* a_s, void* a_user)
		{
			using namespace std::chrono;
			std::unique_ptr<Job> job(static_cast<Job*>(a_user));
			if (job && job->sides) {
				// one side of several: kept if it shows the most so far; the last one in saves the best
				auto& sd = *job->sides;
				if (a_s && a_s->ok) {
					if (const float f = Fill(*a_s); f > sd.best) {
						std::vector<std::uint8_t> px;
						unsigned                  w = 0, h = 0;
						if (CutOut(*a_s, px, w, h, false)) {
							sd.best = f, sd.px = std::move(px), sd.w = w, sd.h = h, sd.turn = job->turn, sd.any = true;
						}
					}
				} else if (a_s && a_s->reason) {
					sd.why = a_s->reason;
				}
				if (--sd.left > 0) {
					return;
				}
				g_shooting = false;
				if (!sd.any) {
					g_retryAt[job->id] = steady_clock::now() + (TryAgainLater(sd.why) ? 30s : 600s);
					spdlog::info("Pictures: Phantasm drew no picture of {:08X} ({})", job->id, sd.why);
					return;
				}
				Save("pics", job->key, std::move(sd.px), sd.w, sd.h, false);
				return;
			}
			g_shooting = false;
			if (!a_s || !job) {
				return;
			}
			if (!a_s->ok) {
				const std::string_view r = a_s->reason ? a_s->reason : "";
				g_retryAt[job->id] = steady_clock::now() + (TryAgainLater(r) ? 30s : 600s);
				if (job->person) {
					g_drawnPeople.insert(job->id);  // (this game: no more tries unless retaken)
				}
				spdlog::info("Pictures: Phantasm drew no picture of {:08X} ({})", job->id, r);
				return;
			}
			std::vector<std::uint8_t> px;
			unsigned                  w = 0, h = 0;
			if (!CutOut(*a_s, px, w, h, job->person)) {
				return;
			}
			if (job->person) {
				const bool classic = a_s->size >= offsetof(PA::Still, classicPose) + sizeof(bool) && a_s->classicPose;
				if (classic) {
					g_retryAt[job->id] = steady_clock::now() + 180s;  // drawn in the bind pose: again once the game's bound them
				} else {
					g_drawnPeople.insert(job->id);
				}
				std::lock_guard lk(g_mtx);
				g_retake.erase(job->id);
			}
			Save(job->person ? kPeople : "pics", job->key, std::move(px), w, h, job->person);
		}

		void OnEvent(const PA::Event* a_e, void*)
		{
			if (!a_e || a_e->view != g_view || !g_view) {
				return;
			}
			if (a_e->kind == PA::EventKind::Shown && g_sink) {
				g_sink(g_viewBase, a_e->imageUrl ? a_e->imageUrl : "");
			} else if (a_e->kind == PA::EventKind::Ended) {
				g_view = 0;
				if (g_sink) {
					g_sink(g_viewBase, "");
				}
			}
		}

		// Furniture and decorations: Hearthshop's own drawing, each turned so its front faces you (Placement::PicturePose:
		// a wall shield faces along X, a door made lying flat is stood up). Phantasm's stills look at a thing from its
		// inventory side, which for a piece of furniture is its back or its edge as often as not. Goods: Phantasm's.
		bool OwnDrawing(RE::FormID a_base)
		{
			static std::unordered_map<RE::FormID, bool> known;
			if (const auto it = known.find(a_base); it != known.end()) {
				return it->second;
			}
			float      tilt = 0.0f, roll = 0.0f, turn = 0.0f;
			const bool own = Placement::PicturePose(RE::TESForm::LookupByID<RE::TESBoundObject>(a_base), tilt, roll, turn);
			known[a_base] = own;
			return own;
		}

		void Shoot(Job* a_job, RE::FormID a_form)
		{
			std::uint32_t req = 0;
			PA::Result    r;
			if (a_job->person) {
				// (the studio's light, and stood: whatever they're doing just then, sat, leaning, at a bench. Phantasm's Cutout
				// draws them in their standing idle; "pose" and "idle" ask for that by name, for a build that takes them)
				r = g_ph->RequestStillHinted(g_client, a_form, 640, 1280, PA::Framing::Cutout,
					"turn=14;pitch=4;lighting=studio;weapons=off;pose=standing;idle=stand", &OnStill, a_job, &req);
			} else {
				// Clothes and armour as worn (a cuirass, boots, a helmet from the wearer's front: on the ground they lie
				// any way), a shield as worn on the arm, from the wearer's left, its face; a weapon from round about, the
				// side that shows the most of it kept. Rings and amulets, potions, the rest: as they come to hand
				auto*       arm = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_form);
				const auto  slots = arm ? arm->GetSlotMask().underlying() : 0u;
				const bool  jewel = arm && (slots & ~((1u << 5) | (1u << 6))) == 0;  // (an amulet, a ring: no wearer to speak of)
				const bool  shield = arm && arm->IsShield();
				const char* worn = Config::Get().customerSex == 1 ? "female" : "male";
				std::vector<int> turns;
				std::string      extra;
				if (shield) {
					turns = { 40, 60, 80, 100, 120, 140 };  // (round its left: the face, never the grip)
					extra = std::string(";worn=") + worn;
				} else if (arm && !jewel) {
					turns = { 20 };
					extra = std::string(";worn=") + worn;
				} else if (auto* f = RE::TESForm::LookupByID(a_form); f && (f->Is(RE::FormType::Weapon) || f->Is(RE::FormType::Ammo))) {
					turns = { 0, 30, 60, 90, 120, 150 };  // (a half turn: the other half's the same seen from behind)
				} else {
					turns = { 28 };
				}
				auto sd = std::make_shared<Sides>();
				sd->left = static_cast<int>(turns.size());
				const RE::FormID id = a_job->id;
				const std::string key = a_job->key;
				delete a_job;
				int asked = 0;
				for (const int t : turns) {
					auto* j = new Job{ id, false, key, sd, t };
					const auto hints = fmt::format("turn={};pitch=18{}", t, extra);
					if (g_ph->RequestItemStill(g_client, a_form, 384, 384, hints.c_str(), &OnStill, j, &req) != PA::Result::Ok) {
						delete j;
						--sd->left;
					} else {
						++asked;
					}
				}
				r = asked ? PA::Result::Ok : PA::Result::Unsupported;
				if (!asked) {
					g_retryAt[a_form] = std::chrono::steady_clock::now() + std::chrono::seconds(60);
					return;
				}
				g_shooting = true;
				g_shotSince = std::chrono::steady_clock::now();
				return;
			}
			if (r != PA::Result::Ok) {
				g_retryAt[a_form] = std::chrono::steady_clock::now() + std::chrono::seconds(60);
				delete a_job;
				return;
			}
			g_shooting = true;
			g_shotSince = std::chrono::steady_clock::now();
		}

		void Scan(const char* a_sub, std::unordered_map<std::string, std::string>& a_map)
		{
			std::error_code ec;
			const auto      dir = Folder(a_sub);
			std::unordered_map<std::string, std::pair<long long, std::string>> best;
			for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
				if (!e.is_regular_file(ec) || e.path().extension() != ".png") {
					continue;
				}
				const auto        u = e.path().filename().u8string();
				const std::string name(reinterpret_cast<const char*>(u.data()), u.size());
				std::string       key = name.substr(0, name.size() - 4);
				long long         secs = 0;
				if (const auto dot = key.rfind('.'); dot != std::string::npos) {  // <key>.<seconds>.png (a portrait)
					try {
						secs = std::stoll(key.substr(dot + 1));
						key = key.substr(0, dot);
					} catch (...) {
					}
				}
				if (a_sub == std::string_view(kPeople) && !std::string_view(key).ends_with(kStood)) {
					std::filesystem::remove(e.path(), ec);  // (drawn sat or leaning, maybe: drawn again, stood)
					continue;
				}
				auto& b = best[key];
				if (b.second.empty() || secs > b.first) {
					if (!b.second.empty()) {
						std::filesystem::remove(dir / b.second, ec);
					}
					b = { secs, name };
				} else {
					std::filesystem::remove(e.path(), ec);
				}
			}
			std::lock_guard lk(g_mtx);
			for (auto& [k, v] : best) {
				a_map[k] = v.second;
			}
		}
	}

	// Hearthshop's own drawing of a thing's model (Icons: the workshop bar's pictures), kept as "<key>.icon3.png": the
	// goods' and pieces' pictures without Phantasm
	void SaveIcon(RE::FormID a_base, std::vector<std::uint8_t>&& a_bgra, unsigned a_w, unsigned a_h)
	{
		auto* f = RE::TESForm::LookupByID(a_base);
		if (!f || !a_w || !a_h) {
			return;
		}
		// cut to what's drawn, with a little room
		unsigned x0 = a_w, y0 = a_h, x1 = 0, y1 = 0;
		for (unsigned y = 0; y < a_h; ++y) {
			for (unsigned x = 0; x < a_w; ++x) {
				if (a_bgra[(static_cast<std::size_t>(y) * a_w + x) * 4 + 3]) {
					x0 = (std::min)(x0, x), x1 = (std::max)(x1, x), y0 = (std::min)(y0, y), y1 = (std::max)(y1, y);
				}
			}
		}
		if (x1 < x0) {
			return;
		}
		const unsigned m = 4;
		x0 = x0 > m ? x0 - m : 0, y0 = y0 > m ? y0 - m : 0, x1 = (std::min)(a_w - 1, x1 + m), y1 = (std::min)(a_h - 1, y1 + m);
		const unsigned            w = x1 - x0 + 1, h = y1 - y0 + 1;
		std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
		for (unsigned y = 0; y < h; ++y) {
			std::memcpy(out.data() + static_cast<std::size_t>(y) * w * 4, a_bgra.data() + ((static_cast<std::size_t>(y0 + y) * a_w) + x0) * 4, static_cast<std::size_t>(w) * 4);
		}
		Save("pics", Key(f) + ".icon3", std::move(out), w, h, false);  // (".icon3": without a fire's heat shimmer; ".icon2" turned pieces to face you. Old ones are left)
	}

	void Startup()
	{
		Icons::SetSaver(&SaveIcon);
		Scan("pics", g_items);
		Scan(kPeople, g_portraits);
		auto*       mod = GetModuleHandleW(L"Phantasm.dll");
		auto*       get = mod ? reinterpret_cast<PA::RequestPluginAPIFn>(GetProcAddress(mod, "RequestPluginAPI")) : nullptr;
		const auto* api = get ? static_cast<const PA::Interface1*>(get(PA::kInterface1)) : nullptr;
		if (!api) {
			spdlog::info("Pictures: Phantasm isn't installed: silhouettes and marks in the ledger ({} pictures, {} portraits kept from earlier)", g_items.size(), g_portraits.size());
			return;
		}
		if (api->size < offsetof(PA::Interface1, RequestItemStill) + sizeof(api->RequestItemStill) || api->pluginVersion < 200) {
			spdlog::info("Pictures: this Phantasm ({}) is too old (it needs item stills): silhouettes and marks", api->pluginVersion);
			return;
		}
		if (api->RegisterClient("hearthshop", &OnEvent, nullptr, &g_client) != PA::Result::Ok) {
			spdlog::warn("Pictures: Phantasm refused Hearthshop as a client: silhouettes and marks");
			return;
		}
		g_ph = api;
		g_canView = api->size >= offsetof(PA::Interface1, OpenItemView) + sizeof(api->OpenItemView);
		spdlog::info("Pictures: drawn by Phantasm {}.{}.{} ({} pictures, {} portraits kept from earlier)", api->pluginVersion / 10000, api->pluginVersion / 100 % 100,
			api->pluginVersion % 100, g_items.size(), g_portraits.size());
	}

	bool Phantasm() { return g_ph && Config::Get().pictures; }
	bool Views() { return Phantasm() && g_canView && GetModuleHandleW(L"Magelight.dll") != nullptr; }
	std::uint32_t Stamp() { return g_stamp.load(); }

	std::string ItemUrl(RE::FormID a_base)
	{
		auto* f = a_base ? RE::TESForm::LookupByID(a_base) : nullptr;
		if (!f) {
			return {};
		}
		if (!Config::Get().pictures) {
			return {};
		}
		const std::string key = Key(f);
		const bool        own = OwnDrawing(a_base);
		std::string       icon;
		{
			std::lock_guard lk(g_mtx);
			if (const auto it = g_items.find(key + ".faced"); it != g_items.end() && !own) {
				return "../../pics/" + it->second;  // (Phantasm's)
			}
			if (const auto it = g_items.find(key + ".icon3"); it != g_items.end()) {
				icon = "../../pics/" + it->second;  // (Hearthshop's own)
			}
		}
		if (Phantasm() && !own && g_asked.insert(a_base).second) {
			g_wantItems.push_back(a_base);  // (Phantasm's finer still: half a second each, one at a time)
		}
		if (icon.empty() && g_askedIcon.insert(a_base).second) {
			// the model drawn by Hearthshop itself, kept as a file: a few a frame, so something shows at once (with
			// Phantasm, till its still is drawn)
			Icons::WantFile(a_base);
		}
		return icon;
	}

	std::string PortraitUrl(RE::FormID a_actor)
	{
		auto* f = a_actor ? RE::TESForm::LookupByID(a_actor) : nullptr;
		if (!f) {
			return {};
		}
		if (Phantasm()) {
			g_wantPeople.insert(a_actor);
		}
		std::lock_guard lk(g_mtx);
		const auto      it = g_portraits.find(PersonKey(f));
		return it == g_portraits.end() ? std::string() : std::string("../../") + kPeople + "/" + it->second;
	}

	void Hurry(const std::vector<RE::FormID>& a_bases)
	{
		// Phantasm's queue: these taken next, in this order
		std::vector<RE::FormID> front;
		for (const auto id : a_bases) {
			if (const auto it = std::find(g_wantItems.begin(), g_wantItems.end(), id); it != g_wantItems.end()) {
				g_wantItems.erase(it);
				front.push_back(id);
			}
		}
		g_wantItems.insert(g_wantItems.begin(), front.begin(), front.end());
		Icons::Hurry(a_bases);
	}

	void Retake(RE::FormID a_actor)
	{
		std::lock_guard lk(g_mtx);
		g_retake.insert(a_actor);
		g_drawnPeople.erase(a_actor);
		g_retryAt.erase(a_actor);
	}

	void Tick()
	{
		using namespace std::chrono;
		if (!Phantasm()) {
			return;
		}
		const auto now = steady_clock::now();
		if (g_shooting && now - g_shotSince > 30s) {
			g_shooting = false;  // (its answer never came)
		}
		if (g_shooting) {
			return;
		}
		// people first (few, and they walk away), those with no portrait yet before a retake
		for (auto it = g_wantPeople.begin(); it != g_wantPeople.end();) {
			const RE::FormID id = *it;
			auto*            a = RE::TESForm::LookupByID<RE::Actor>(id);
			bool             retake = false;
			{
				std::lock_guard lk(g_mtx);
				retake = g_retake.count(id) != 0;
			}
			if (!a || a->IsDead() || (g_drawnPeople.count(id) && !retake)) {
				it = g_wantPeople.erase(it);
				continue;
			}
			if (const auto r = g_retryAt.find(id); (r != g_retryAt.end() && now < r->second) || !a->Is3DLoaded()) {
				++it;
				continue;
			}
			bool has = false;
			{
				std::lock_guard lk(g_mtx);
				has = g_portraits.count(PersonKey(a)) != 0;
			}
			if (has && !retake) {
				g_drawnPeople.insert(id);  // (one from an earlier game: kept, not drawn again unless asked)
				it = g_wantPeople.erase(it);
				continue;
			}
			if (!Standing(a)) {
				++it;  // (sat, at a bench, leaning on the counter: taken once they're up)
				continue;
			}
			Shoot(new Job{ id, true, PersonKey(a) }, id);
			return;
		}
		while (!g_wantItems.empty()) {
			const RE::FormID id = g_wantItems.front();
			g_wantItems.pop_front();
			auto* f = RE::TESForm::LookupByID(id);
			if (!f) {
				continue;
			}
			if (const auto r = g_retryAt.find(id); r != g_retryAt.end() && now < r->second) {
				g_asked.erase(id);  // (asked again later, when it's shown)
				continue;
			}
			Shoot(new Job{ id, false, Key(f) + ".faced" }, id);
			return;
		}
	}

	void OpenView(RE::FormID a_base, std::uint32_t a_w, std::uint32_t a_h)
	{
		if (!Views() || !a_base) {
			return;
		}
		g_viewBase = a_base;
		if (g_ph->OpenItemView(g_client, "inspect", a_base, (std::max)(a_w, 4u), (std::max)(a_h, 4u), &g_view) != PA::Result::Ok) {
			g_view = 0;
			spdlog::info("Pictures: Phantasm didn't open a view of {:08X}", a_base);
		}
	}

	void CloseView()
	{
		if (g_ph && g_view) {
			g_ph->CloseView(g_view);
		}
		g_view = 0;
	}

	void Orbit(float a_dx, float a_dy)
	{
		if (g_ph && g_view && std::isfinite(a_dx) && std::isfinite(a_dy)) {
			g_ph->Orbit(g_view, a_dx, a_dy);
		}
	}

	void Zoom(float a_dz)
	{
		if (g_ph && g_view && std::isfinite(a_dz)) {
			g_ph->Zoom(g_view, a_dz, 0.5f, 0.5f);
		}
	}

	void DrawCatalog()
	{
		if (!Config::Get().pictures) {
			return;
		}
		int n = 0;
		for (const auto& e : EspIds::kCatalog) {
			const RE::FormID id = e.vanilla ? e.id : World::Ours(e.id);
			if (id && RE::TESForm::LookupByID(id)) {
				ItemUrl(id);  // (a picture asked for: drawn if there's none yet)
				++n;
			}
		}
		spdlog::info("Pictures: the catalog's {} pieces looked over: any with no picture yet are being drawn (a few a frame; any that can't be are named here)", n);
	}

	void SetViewSink(void (*a_sink)(RE::FormID, const std::string&)) { g_sink = a_sink; }
}
