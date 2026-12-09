// SPDX-License-Identifier: MPL-2.0
// PS5Cemu: one game's graphic packs for the launcher and the in-game menu (emulator.h).
//
// The packs are the ones Cemu loaded at start (GraphicPack2::LoadAll), and the choices are saved
// as Cemu's Graphic Packs window saves them (GraphicPacksWindow2::SaveStateToConfig), so this file
// keeps Cemu's MPL-2.0 licence. The launcher's changes apply to the next game started; the in-game
// menu's apply while the game runs, as GraphicPacksWindow2::OnTreeChoiceChanged and
// OnActivePresetChanged apply them.

#include "emulator.h"
#include "pack_keys.h"
#include "../bettervr/VrPS5.h"
#include "../ps5/log.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Latte/Core/LatteAsyncCommands.h"
#include "Cafe/HostModule/HostModule.h"
#include "Common/FileStream.h"
#include "config/CemuConfig.h"
#include "util/IniParser/IniParser.h"

#include <map>
#include <mutex>
#include <unordered_map>

namespace ps5emu
{
	namespace
	{
		using PackPtr = std::shared_ptr<GraphicPack2>;

		// Whether Cemu would activate the rules file on this console: the renderer is Vulkan
		// (emulator.cpp InitializeGlobalVulkan) and the vendor Mesa (RADV), and Activate() refuses a
		// pack that asks for another one (GraphicPack2.cpp:1042-1057), which its log never shows
		// (:246-270: only successful activations are logged).
		bool RunsHere(const fs::path& rulesPath)
		{
			auto data = FileStream::LoadIntoMemory(rulesPath);
			if (!data)
				return true;
			IniParser rules(*data);
			while (rules.NextSection())
			{
				if (rules.GetCurrentSectionName() != "Definition")
					continue;
				const auto renderer = rules.FindOption("rendererFilter");
				const auto vendor = rules.FindOption("vendorFilter");
				return !DeadOnThisConsole(renderer ? std::string(*renderer) : std::string(),
					vendor ? std::string(*vendor) : std::string());
			}
			return true;
		}

		// A game's packs in the order the launcher lists them: by their path in the pack tree, and
		// only the ones this console can run (RunsHere).
		std::vector<PackPtr> PacksOf(uint64_t titleId)
		{
			std::vector<PackPtr> packs;
			for (const auto& pack : GraphicPack2::GetGraphicPacks())
				if (pack->ContainsTitleId(titleId) && RunsHere(pack->GetRulesPath()))
					packs.push_back(pack);
			std::sort(packs.begin(), packs.end(), [](const PackPtr& a, const PackPtr& b) {
				return boost::ilexicographical_compare(a->GetVirtualPath(), b->GetVirtualPath());
			});
			return packs;
		}

		// As GraphicPacksWindow2::SaveStateToConfig, but only the packs loaded now change their
		// entries: the ones that are not loaded keep theirs, a bundled copy writes the downloaded
		// key the title page edits, and a forced bundled copy its own bundled key (pack_keys.h,
		// SavedEntries).
		void SaveState()
		{
			auto& data = GetConfigHandle().data();
			std::map<std::string, std::map<std::string, std::string>> entries;
			for (const auto& [path, values] : data.graphic_pack_entries)
				entries.emplace(_pathToUtf8(path), std::map<std::string, std::string>(values.begin(), values.end()));
			std::vector<SavedPack> packs;
			for (const auto& pack : GraphicPack2::GetGraphicPacks())
			{
				SavedPack saved;
				saved.key = pack->GetNormalizedPathString();
				saved.enabled = pack->IsEnabled();
				saved.defaultEnabled = pack->IsDefaultEnabled();
				if (saved.enabled)
					for (const auto& preset : pack->GetActivePresets())
						saved.presets.emplace_back(preset->category, preset->name);
				packs.push_back(std::move(saved));
			}
			entries = SavedEntries(packs, std::move(entries));
			data.graphic_pack_entries.clear();
			for (const auto& [key, values] : entries)
				data.graphic_pack_entries.emplace(_utf8ToPath(key), std::unordered_map<std::string, std::string>(values.begin(), values.end()));
			GetConfigHandle().Save();
		}

		// The preset categories with a preset to show, in the pack's order, as
		// GraphicPacksWindow2::LoadPresetSelections lists them.
		std::vector<GraphicPackChoice> Choices(const GraphicPack2& pack)
		{
			std::vector<std::string> order;
			auto categorized = pack.GetCategorizedPresets(order);
			std::vector<GraphicPackChoice> choices;
			for (const auto& category : order)
			{
				// a category whose name says it does nothing: its rows would only be dead weight
				if (DeadPresetCategory(Unquote(category)))
					continue;
				GraphicPackChoice choice;
				choice.category = Unquote(category);
				for (const auto& preset : categorized[category])
				{
					if (!preset->visible)
						continue;
					if (preset->active)
						choice.active = (int)choice.presets.size();
					choice.presets.push_back(preset->name);
				}
				if (!choice.presets.empty())
					choices.push_back(std::move(choice));
			}
			return choices;
		}
	}

	std::vector<GraphicPackInfo> ListGraphicPacks(uint64_t titleId)
	{
		std::vector<GraphicPackInfo> result;
		for (const auto& pack : PacksOf(titleId))
		{
			GraphicPackInfo info;
			// "Game name/Mods/FPS++": the last part names the pack, the middle its folder
			std::vector<std::string> parts;
			boost::split(parts, pack->GetVirtualPath(), boost::is_any_of("/"));
			info.name = Unquote(pack->HasName() ? pack->GetName() : parts.back());
			std::vector<std::string> folder;
			std::string rel;
			for (size_t i = 1; i < parts.size(); i++)
			{
				rel += (rel.empty() ? "" : "/") + Unquote(parts[i]);
				if (i + 1 < parts.size())
					folder.push_back(Unquote(parts[i]));
			}
			info.folder = boost::join(folder, " / ");
			info.description = pack->GetDescription();
			info.enabled = pack->IsEnabled();
			info.tvOnly = ForcedInVr(rel);
			// BetterVR's own packs keep their state while the headset is on (D5.2 item 4), and only
			// while a game runs: the title page has no headset mode to read
			info.locked = CafeSystem::IsTitleRunning() && ps5vr::Stereo() && LockedInVr(pack->GetNormalizedPathString());
			info.choices = Choices(*pack);
			result.push_back(std::move(info));
		}
		return result;
	}

	int EnabledGraphicPackCount(uint64_t titleId)
	{
		int count = 0;
		for (const auto& pack : PacksOf(titleId))
			count += pack->IsEnabled();
		return count;
	}

	bool ToggleGraphicPack(uint64_t titleId, size_t index)
	{
		const auto packs = PacksOf(titleId);
		if (index >= packs.size())
			return false;
		const auto& pack = packs[index];
		pack->SetEnabled(!pack->IsEnabled());
		SaveState();
		ps5log::Line("[packs] {} {}", pack->GetVirtualPath(), pack->IsEnabled() ? "on" : "off");
		return pack->IsEnabled();
	}

	void SetGraphicPackPreset(uint64_t titleId, size_t index, const std::string& category, const std::string& preset)
	{
		const auto packs = PacksOf(titleId);
		if (index >= packs.size())
			return;
		const auto& pack = packs[index];
		// as GraphicPacksWindow2::OnActivePresetChanged: the other categories follow its conditions
		pack->SetActivePreset(category, preset);
		pack->SetEnabled(true);
		SaveState();
		ps5log::Line("[packs] {}: {} {}", pack->GetVirtualPath(), category.empty() ? "preset" : category, preset);
	}

	namespace
	{
		struct PackRequest
		{
			size_t index;
			bool toggle;
			std::string category, preset;
		};
		std::mutex s_requestMutex;
		std::vector<PackRequest> s_requests; // under s_requestMutex
		bool s_listRequested = false;		 // under s_requestMutex
		RunningGraphicPacks s_running;		 // under s_requestMutex
		std::vector<bool> s_nextStart;		 // the main thread's

		// GraphicPacksWindow2::DeleteShadersFromRuntimeCache: the GPU thread drops the pack's
		// shaders, and builds them again as they are drawn
		void DropShaders(const PackPtr& pack)
		{
			for (const auto& shader : pack->GetCustomShaders())
			{
				LatteConst::ShaderType type = LatteConst::ShaderType::Pixel;
				if (shader.type == GraphicPack2::GP_SHADER_TYPE::VERTEX)
					type = LatteConst::ShaderType::Vertex;
				else if (shader.type == GraphicPack2::GP_SHADER_TYPE::GEOMETRY)
					type = LatteConst::ShaderType::Geometry;
				LatteAsyncCommands_queueDeleteShader(shader.shader_base_hash, shader.shader_aux_hash, type);
			}
		}

		// GraphicPacksWindow2::ReloadPack
		void ReloadPack(const PackPtr& pack)
		{
			if ((pack->HasShaders() || pack->HasPatches() || pack->HasCustomVSyncFrequency()) && pack->Reload())
				DropShaders(pack);
		}

		// One request, made as Cemu's window makes it while the game runs; false when the game only
		// shows it from its next start
		bool Apply(uint64_t titleId, const PackRequest& request)
		{
			const auto packs = PacksOf(titleId);
			if (request.index >= packs.size())
				return true;
			const PackPtr& pack = packs[request.index];
			const bool running = CafeSystem::IsTitleRunning() && pack->ContainsTitleId(CafeSystem::GetForegroundTitleId());
			if (request.toggle)
			{
				// BetterVR's own packs stay on in VR; the preset below stays changeable
				if (ps5vr::Stereo() && LockedInVr(pack->GetNormalizedPathString()))
				{
					ps5log::Line("[packs] in game: {} is locked in VR", pack->GetVirtualPath());
					return true;
				}
				const bool on = !pack->IsEnabled();
				pack->SetEnabled(on);
				const bool restart = pack->RequiresRestart(true, false);
				if (running)
				{
					if (on)
					{
						GraphicPack2::ActivateGraphicPack(pack);
						if (!restart)
							ReloadPack(pack);
					}
					else
					{
						if (!restart)
							DropShaders(pack);
						GraphicPack2::DeactivateGraphicPack(pack);
					}
				}
				SaveState();
				ps5log::Line("[packs] in game: {} {}{}", pack->GetVirtualPath(), on ? "on" : "off", restart ? " (from the next start)" : "");
				return !restart;
			}
			const bool wasOn = pack->IsEnabled();
			pack->SetActivePreset(request.category, request.preset);
			if (!wasOn)
			{
				// a preset chosen turns the pack on, as in the launcher
				pack->SetEnabled(true);
				if (running)
					GraphicPack2::ActivateGraphicPack(pack);
			}
			const bool restart = pack->RequiresRestart(false, true);
			if (running && !restart)
				ReloadPack(pack);
			SaveState();
			ps5log::Line("[packs] in game: {}: {} {}{}", pack->GetVirtualPath(), request.category.empty() ? "preset" : request.category, request.preset,
				restart ? " (from the next start)" : "");
			return !restart;
		}
	}

	void RequestGraphicPackToggle(size_t index)
	{
		std::lock_guard lock(s_requestMutex);
		s_requests.push_back({index, true, {}, {}});
	}

	void RequestGraphicPackPreset(size_t index, const std::string& category, const std::string& preset)
	{
		std::lock_guard lock(s_requestMutex);
		s_requests.push_back({index, false, category, preset});
	}

	void RequestGraphicPackList()
	{
		std::lock_guard lock(s_requestMutex);
		s_listRequested = true;
	}

	RunningGraphicPacks GetRunningGraphicPacks()
	{
		std::lock_guard lock(s_requestMutex);
		return s_running;
	}

	void ServiceGraphicPackRequests()
	{
		std::vector<PackRequest> requests;
		bool list = false;
		{
			std::lock_guard lock(s_requestMutex);
			requests.swap(s_requests);
			list = s_listRequested || !requests.empty();
			s_listRequested = false;
		}
		if (!list || !CafeSystem::IsTitleRunning())
			return;
		const uint64_t titleId = CafeSystem::GetForegroundTitleId();
		const size_t count = PacksOf(titleId).size();
		s_nextStart.resize(count, false);
		for (const auto& request : requests)
			if (!Apply(titleId, request) && request.index < count)
				s_nextStart[request.index] = true;
		RunningGraphicPacks running;
		running.packs = ListGraphicPacks(titleId);
		running.nextStart = s_nextStart;
		running.nextStart.resize(running.packs.size(), false);
		std::lock_guard lock(s_requestMutex);
		running.version = s_running.version + 1;
		s_running = std::move(running);
	}

	void ReloadGraphicPacks()
	{
		// as Cemu's Graphic Packs window does after its download
		GraphicPack2::ClearGraphicPacks();
		GraphicPack2::LoadAll();
		ps5log::Line("[packs] {} graphic packs loaded", GraphicPack2::GetGraphicPacks().size());
	}

	// The title page's choices for the downloaded BotW packs, copied to the bundled keys VR loads
	// (D5.2 item 2): in memory only, so the LoadAll after this reads them and this function saves
	// nothing. A bundled key is written only for a pack BetterVR ships a copy of, this console can
	// run and BetterVR does not keep on itself; a forced copy keeps the bundled key its own changes
	// are saved under (SavedKey); a pack with no copy is logged.
	void PrepareVrPackChoices()
	{
		std::map<std::string, std::map<std::string, std::string>> entries;
		for (const auto& [path, values] : GetConfigHandle().data().graphic_pack_entries)
			entries.emplace(_pathToUtf8(path), std::map<std::string, std::string>(values.begin(), values.end()));
		// the packs root the module registered (host_module.cpp:318): "bundled/" and the path under
		// it is the key GetNormalizedPathString makes for each copy (GraphicPack2.cpp:644-656)
		const auto bundles = HostModule::GetBundledGraphicPackDirectories();
		const auto bundledRules = [&bundles](const std::string& rel) {
			for (const auto& directory : bundles)
			{
				const fs::path rules = directory / _utf8ToPath("BreathOfTheWild/" + rel + "/rules.txt");
				std::error_code ec;
				if (fs::exists(rules, ec))
					return rules;
			}
			return fs::path();
		};
		const VrPackMirror mirror = MirroredVrChoices(entries,
			[&bundledRules](const std::string& rel) { return !bundledRules(rel).empty(); },
			[&bundledRules](const std::string& rel) {
				const fs::path rules = bundledRules(rel);
				return !rules.empty() && !RunsHere(rules);
			});
		auto& data = GetConfigHandle().data();
		data.graphic_pack_entries.clear();
		for (const auto& [key, values] : mirror.entries)
			data.graphic_pack_entries.emplace(_utf8ToPath(key), std::unordered_map<std::string, std::string>(values.begin(), values.end()));
		for (const auto& rel : mirror.missing)
			ps5log::Line("[packs] title choice for {} has no VR copy", rel);
		ps5log::Line("[packs] {} title choices mirrored, {} have no VR copy", mirror.mirrored, mirror.missing.size());
	}
}
