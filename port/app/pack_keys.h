// SPDX-License-Identifier: GPL-3.0-or-later
// PS5Cemu: what the graphic pack lists show and where a pack's choices are saved (graphic_packs.cpp).
// Header only and free of Cemu's types, so the host test (tools/tests/test-pack-keys.cpp) has it.

#pragma once

#include <cctype>
#include <string>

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
	// reaching the headset.
	inline bool ForcedInVr(const std::string& rel)
	{
		return rel == "Graphics" || rel == "Mods/FPS++" || rel == "Workarounds/ReshadeCompatibility";
	}
}
