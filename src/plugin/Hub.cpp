// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "Hub.h"

#include "Config.h"
#include "Ledger.h"

#include "HearthhubAPI.h"

namespace Hub
{
	namespace
	{
		constexpr const char* kId = "Hearthshop.Ledger";  // never change: Hearthhub keeps the player's choice by it
		std::string           g_keyName;

		std::string KeyName()
		{
			const int k = Config::Get().ledgerKey;
			return k > 0 ? Config::KeyName(k) : std::string();
		}
	}

	void Register()
	{
		const auto* hub = HearthhubAPI::Get();
		if (!hub) {
			spdlog::info("Hearthhub not installed: the ledger key opens the ledger");
			return;
		}
		g_keyName = KeyName();
		HearthhubAPI::EntryV1 e{};
		e.id = kId;
		e.modName = "Hearthshop";
		e.label = "Shop ledger";
		e.description = "Buy, run and furnish your shops; settings";
		e.nativeKey = g_keyName.c_str();
		e.accent = 0x9BC48A;
		e.Open = [](void*) {
			Ledger::Open();  // (not while something's being placed, or a game menu is up)
			return Ledger::IsOpen();
		};
		e.Close = [](void*) { Ledger::Close(); };
		e.IsOpen = [](void*) { return Ledger::IsOpen(); };
		e.SetNativeKeyEnabled = [](void*, bool a_on) { Ledger::SetKeyEnabled(a_on); };
		if (hub->RegisterEntry(&e)) {
			spdlog::info("Hearthhub: the ledger joined its launcher (ledger key {})", hub->IsManaged(kId) ? "handed to it" : "kept");
		} else {
			spdlog::warn("Hearthhub: joining failed; the ledger key works on its own");
		}
	}

	void KeyChanged()
	{
		if (const auto* hub = HearthhubAPI::Get()) {
			const auto name = KeyName();
			hub->SetNativeKey(kId, name.c_str());
		}
	}
}
