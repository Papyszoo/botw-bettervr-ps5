// SPDX-License-Identifier: GPL-3.0-or-later
// PS5Cemu: what the graphic pack lists show and where a pack's choices are saved (graphic_packs.cpp).
// Header only and free of Cemu's types, so the host test (tools/tests/test-pack-keys.cpp) has it.

#pragma once

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ps5emu
{
	namespace detail
	{
		inline bool EqualsNoCase(const std::string& value, const char* word)
		{
			size_t i = 0;
			for (; i < value.size() && word[i]; i++)
				if (std::tolower((unsigned char)value[i]) != word[i])
					return false;
			return i == value.size() && !word[i];
		}

		inline bool EndsWith(const std::string& value, const char* ending)
		{
			const std::string tail(ending);
			return value.size() >= tail.size() && value.compare(value.size() - tail.size(), tail.size(), tail) == 0;
		}
	}

	// A rules.txt value without the quotes a file may keep around it: the pack shows
	// "Master Mode Options", not "\"Master Mode Options\"".
	inline std::string Unquote(std::string value)
	{
		while (value.size() >= 2 && value.front() == '"' && value.back() == '"')
			value = value.substr(1, value.size() - 2);
		return value;
	}

	// A preset category whose own name says its rows do nothing, as the community's
	// MasterModeOptions pack has them.
	inline bool DeadPresetCategory(const std::string& category)
	{
		return detail::EndsWith(category, "(Does nothing)") ||
			   detail::EndsWith(category, "(Appears to be broken or unimplemented)");
	}

	// Whether Cemu refuses the pack here. Cemu reads [Definition]'s rendererFilter and vendorFilter
	// (GraphicPack2.cpp:352-392), and Activate() refuses a mismatch (:1042-1057): this console
	// renders with Vulkan and its vendor is Mesa (RADV). A filter Cemu does not know is kept, as
	// Cemu only logs it and activates the pack anyway.
	inline bool DeadOnThisConsole(const std::string& rendererFilter, const std::string& vendorFilter)
	{
		if (detail::EqualsNoCase(rendererFilter, "opengl") || detail::EqualsNoCase(rendererFilter, "metal"))
			return true;
		return detail::EqualsNoCase(vendorFilter, "amd") || detail::EqualsNoCase(vendorFilter, "intel") ||
			   detail::EqualsNoCase(vendorFilter, "nvidia") || detail::EqualsNoCase(vendorFilter, "apple");
	}

	// The downloaded key of a pack, as settings.xml keeps it today, to the pack's path under
	// BreathOfTheWild: "graphicPacks/downloadedGraphicPacks/BreathOfTheWild/<rel>/rules.txt", and
	// the absolute form older settings.xml files keep, both give "<rel>". "" for another key.
	inline std::string DownloadedRel(const std::string& key)
	{
		static const std::string prefix = "downloadedGraphicPacks/BreathOfTheWild/";
		static const std::string suffix = "/rules.txt";
		const size_t at = key.find(prefix);
		if (at == std::string::npos)
			return {};
		const size_t begin = at + prefix.size();
		if (!detail::EndsWith(key, suffix.c_str()))
			return {};
		return key.substr(begin, key.size() - suffix.size() - begin);
	}

	// The path under BreathOfTheWild a bundled key names, the inverse of BundledKey: "" for
	// another key.
	inline std::string BundledRel(const std::string& key)
	{
		static const std::string prefix = "bundled/BreathOfTheWild/";
		static const std::string suffix = "/rules.txt";
		const size_t at = key.find(prefix);
		if (at == std::string::npos)
			return {};
		const size_t begin = at + prefix.size();
		if (!detail::EndsWith(key, suffix.c_str()))
			return {};
		return key.substr(begin, key.size() - suffix.size() - begin);
	}

	// The two keys a pack has: the bundled copy BetterVR registers, and the downloaded copy the
	// title page edits (GraphicPack2.cpp:644-656).
	inline std::string BundledKey(const std::string& rel)
	{
		return "bundled/BreathOfTheWild/" + rel + "/rules.txt";
	}
	inline std::string DownloadedKey(const std::string& rel)
	{
		return "graphicPacks/downloadedGraphicPacks/BreathOfTheWild/" + rel + "/rules.txt";
	}

	// The packs BetterVR keeps on in VR, so the title page labels them instead of the choice
	// reaching the headset. rel is the path a pack's rules.txt names, without the game the path
	// starts with (graphic_packs.cpp, ListGraphicPacks): the Reshade pack's folder is
	// Workarounds/ReshadeCompatibility, but its path = option calls it "Workarounds/Reshade
	// Compatibility (Enable Only When Using Reshade)" (.deps/BotW-BetterVR/.../ReshadeCompatibility/rules.txt:4).
	inline bool ForcedInVr(const std::string& rel)
	{
		return rel == "Graphics" || rel == "Mods/FPS++" ||
			   rel == "Workarounds/Reshade Compatibility (Enable Only When Using Reshade)";
	}

	// The folder under BreathOfTheWild of one of those packs, as a bundled or downloaded key names
	// it (BundledRel, DownloadedRel): SavedKey's keys are folders, not paths, so the Reshade pack is
	// ForcedFolder's "Workarounds/ReshadeCompatibility" and not its path above.
	inline bool ForcedFolder(const std::string& rel)
	{
		return rel == "Graphics" || rel == "Mods/FPS++" || rel == "Workarounds/ReshadeCompatibility";
	}

	// The key a loaded pack's state is saved under: a bundled copy under the downloaded key the
	// title page edits, so an in-game VR change reaches it; a forced bundled copy under its own
	// bundled key, which is the one VR loads and the title page never writes (the title's copy is TV
	// only); any other pack under its own key (D5.2 items 1 and 3).
	inline std::string SavedKey(const std::string& key)
	{
		const std::string rel = BundledRel(key);
		if (rel.empty() || ForcedFolder(rel))
			return key;
		return DownloadedKey(rel);
	}

	// One pack as SaveState writes it: the key Cemu knows it by (GraphicPack2::GetNormalizedPathString)
	// and what it holds now.
	struct SavedPack
	{
		std::string key;
		bool enabled = false;
		bool defaultEnabled = false; // on unless settings.xml says _disabled
		std::vector<std::pair<std::string, std::string>> presets; // category, preset
	};

	// settings.xml's graphic pack entries after a save (SaveState, D5.2 item 1): a pack writes under
	// its SavedKey, and every entry naming the same downloaded pack goes first, in both key forms:
	// Cemu looks a legacy absolute key up before the relative one (GraphicPack2.cpp:171-176), so an
	// absolute entry left behind would undo the save. The entries of the packs that are not loaded
	// stay as they are.
	inline std::map<std::string, std::map<std::string, std::string>> SavedEntries(
		const std::vector<SavedPack>& packs, std::map<std::string, std::map<std::string, std::string>> entries)
	{
		for (const auto& pack : packs)
		{
			const std::string key = SavedKey(pack.key);
			const std::string rel = DownloadedRel(key);
			if (!rel.empty())
			{
				for (auto it = entries.begin(); it != entries.end();)
				{
					if (DownloadedRel(it->first) == rel)
						it = entries.erase(it);
					else
						++it;
				}
			}
			else
			{
				entries.erase(key);
			}
			if (pack.enabled)
			{
				auto& entry = entries[key];
				for (const auto& [category, preset] : pack.presets)
					entry.try_emplace(category, preset);
			}
			else if (pack.defaultEnabled)
				entries[key].try_emplace("_disabled", "false");
		}
		return entries;
	}

	// settings.xml's entries after PrepareVrPackChoices (D5.2 item 2): every bundled key is rebuilt
	// from the downloaded entry the title page edits, or dropped when no such entry exists, so the
	// downloaded keys stay the single source of truth; the bundled key of a forced pack (ForcedFolder:
	// a key names a folder) is kept instead, as SavedKey writes a forced copy there and the title page
	// never edits it; every other entry is kept as it is. A pack this console cannot run keeps no
	// bundled key; a pack BetterVR ships no copy of is counted in missing.
	struct VrPackMirror
	{
		std::map<std::string, std::map<std::string, std::string>> entries; // the map after the mirror
		size_t mirrored = 0;												// bundled keys written
		std::vector<std::string> missing;									// rel of each pack with no bundled copy
	};
	inline VrPackMirror MirroredVrChoices(
		const std::map<std::string, std::map<std::string, std::string>>& entries,
		const std::function<bool(const std::string&)>& hasBundledCopy,
		const std::function<bool(const std::string&)>& deadHere)
	{
		VrPackMirror mirror;
		for (const auto& [key, values] : entries)
		{
			const std::string bundledRel = BundledRel(key);
			// a forced copy's changes are saved under its bundled key (SavedKey), and VR is what
			// loads that key
			if (bundledRel.empty() || ForcedFolder(bundledRel))
				mirror.entries.emplace(key, values);
		}
		// the downloaded entry copied for each pack: the relative key a save writes (SavedEntries)
		// wins over a legacy absolute key of the same pack, so before the first save the mirror
		// copies what that save keeps
		std::map<std::string, std::map<std::string, std::string>> chosen;
		for (const auto& [key, values] : entries)
		{
			const std::string rel = DownloadedRel(key);
			if (rel.empty() || ForcedFolder(rel) || deadHere(rel))
				continue;
			if (!hasBundledCopy(rel))
			{
				if (std::find(mirror.missing.begin(), mirror.missing.end(), rel) == mirror.missing.end())
					mirror.missing.push_back(rel);
				continue;
			}
			const auto [it, inserted] = chosen.try_emplace(rel, values);
			if (!inserted && key == DownloadedKey(rel))
				it->second = values;
		}
		for (const auto& [rel, values] : chosen)
			if (mirror.entries.emplace(BundledKey(rel), values).second)
				mirror.mirrored++;
		return mirror;
	}

	// BetterVR's own three packs in VR: its generated Graphics copy, the BetterVR pack and the
	// bundled FPS++ keep their state while the headset is on, so their toggles are refused and the
	// in-game list shows them locked. Presets stay changeable (D5.2 item 4).
	inline bool LockedInVr(const std::string& key)
	{
		return key == BundledKey("Mods/FPS++") || detail::EndsWith(key, "BetterVR/BreathOfTheWild_Graphics/rules.txt") ||
			   detail::EndsWith(key, "BreathOfTheWild_BetterVR/rules.txt");
	}
}
