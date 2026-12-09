// SPDX-License-Identifier: GPL-3.0-or-later
// The graphic pack lists' helpers (port/app/pack_keys.h): the packs this console cannot run, the
// quoted names and the dead preset rows the community's rules.txt files carry, and the keys a pack
// is saved under. Header only, no Cemu.
#include "app/pack_keys.h"

#include <iostream>
#include <string>

static int failures = 0;
static void Check(bool ok, const std::string& name)
{
	std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
	failures += !ok;
}

int main()
{
	using namespace ps5emu;

	Check(Unquote("\"Master Mode Options\"") == "Master Mode Options", "Unquote takes a pair of quotes off");
	Check(Unquote("\"\"Master Mode Options\"\"") == "Master Mode Options", "Unquote takes every pair off");
	Check(Unquote("Master Mode Options") == "Master Mode Options" && Unquote("").empty(), "Unquote leaves a plain name alone");

	Check(DeadPresetCategory("IsLastPlayHardMode (Does nothing)") &&
			  DeadPresetCategory("Nerf Cooking (Appears to be broken or unimplemented)"),
		"both dead preset categories are dropped");
	Check(!DeadPresetCategory("Shorter Enemy Notice") && !DeadPresetCategory("A name that mentions (Does nothing) later"),
		"a normal preset category is kept");

	// the eight packs' [Definition] filters, as the files under
	// .deps/BotW-BetterVR/resources/graphicPacks/BreathOfTheWild carry them
	struct Filter
	{
		const char* pack;
		const char* renderer;
		const char* vendor;
	};
	const Filter dead[] = {
		{"Shadows Workaround (for older Cemu versions)", "opengl", ""},
		{"Shadows for Intel GPUs (Vulkan)", "vulkan", "intel"},
		{"Shader Crash (OpenGL and AMD)", "opengl", "amd"},
		{"Grass Swaying Workaround For AMD's Vulkan Drivers", "vulkan", "amd"},
		{"Kakariko Torch Shadows workaround (OpenGL)", "opengl", ""},
		{"LWZX Crash (OpenGL)", "opengl", ""},
		{"Explosion Smoke workaround (NVIDIA GPU and OpenGL)", "opengl", "nvidia"},
		{"Stretched Clouds workaround (NVIDIA GPU and OpenGL)", "opengl", "nvidia"},
	};
	for (const auto& filter : dead)
		Check(DeadOnThisConsole(filter.renderer, filter.vendor), std::string("cannot run here: ") + filter.pack);

	Check(!DeadOnThisConsole("vulkan", "") && !DeadOnThisConsole("", "mesa") && !DeadOnThisConsole("vulkan", "mesa") &&
			  !DeadOnThisConsole("", "") && !DeadOnThisConsole("Vulkan", "Mesa"),
		"a vulkan/mesa pack runs here");
	Check(!DeadOnThisConsole("d3d12", "ati"), "a filter Cemu does not know is kept, as Cemu keeps the pack");

	const std::string relative = "graphicPacks/downloadedGraphicPacks/BreathOfTheWild/Cheats/Durability/rules.txt";
	const std::string absolute = "/data/ps5cemu/cemu/graphicPacks/downloadedGraphicPacks/BreathOfTheWild/Mods/FPS++/rules.txt";
	Check(DownloadedRel(relative) == "Cheats/Durability", "DownloadedRel reads the relative downloaded key");
	Check(DownloadedRel(absolute) == "Mods/FPS++", "DownloadedRel reads the absolute downloaded key");
	Check(DownloadedRel(BundledKey("Cheats/Durability")).empty(), "DownloadedRel leaves a bundled key alone");

	Check(DownloadedRel(DownloadedKey("Cheats/Durability")) == "Cheats/Durability" && BundledKey("Mods/FPS++") == "bundled/BreathOfTheWild/Mods/FPS++/rules.txt",
		"downloaded -> rel -> bundled round trip");

	// rel as ListGraphicPacks builds it: the pack's rules.txt path without the game it starts
	// with. The Reshade pack's folder is Workarounds/ReshadeCompatibility, but its path names it
	// longer (.deps/BotW-BetterVR/resources/graphicPacks/BreathOfTheWild/Workarounds/ReshadeCompatibility/rules.txt:4).
	const std::string reshade = "Workarounds/Reshade Compatibility (Enable Only When Using Reshade)";
	Check(ForcedInVr("Graphics") && ForcedInVr("Mods/FPS++") && ForcedInVr(reshade),
		"the three forced packs are marked TV only");
	Check(!ForcedInVr("Cheats/Durability") && !ForcedInVr("Graphics ") && !ForcedInVr(""), "another pack is not");
	Check(ForcedFolder("Graphics") && ForcedFolder("Mods/FPS++") && ForcedFolder("Workarounds/ReshadeCompatibility") &&
			  !ForcedFolder(reshade),
		"the keys' folders are forced, and the Reshade pack's folder is not the path it labels with");

	Check(BundledRel(BundledKey("Cheats/Durability")) == "Cheats/Durability" && BundledRel(DownloadedKey("Cheats/Durability")).empty(),
		"BundledRel reads a bundled key and leaves a downloaded one alone");

	Check(LockedInVr(BundledKey("Mods/FPS++")) && LockedInVr("BetterVR/BreathOfTheWild_Graphics/rules.txt") &&
			  LockedInVr("/data/ps5cemu/cemu/packs/BreathOfTheWild_BetterVR/rules.txt"),
		"BetterVR's generated Graphics, its own pack and the bundled FPS++ are locked in VR");
	Check(!LockedInVr(BundledKey("Cheats/Durability")) && !LockedInVr(DownloadedKey("Mods/FPS++")) && !LockedInVr(DownloadedKey("Graphics")),
		"another pack, and the downloaded copies the title page edits, are not locked");

	// SaveState's table (pack_keys.h, SavedEntries): an entry of a pack that is not loaded survives,
	// a bundled pack's change lands under the downloaded key, a forced bundled copy keeps its own
	// bundled key, and a legacy absolute key of the pack is erased with the relative one.
	struct SaveCase
	{
		const char* name;
		std::vector<SavedPack> packs;
		std::map<std::string, std::map<std::string, std::string>> before;
		std::map<std::string, std::map<std::string, std::string>> after;
	};
	const std::string durability = DownloadedKey("Cheats/Durability");
	const std::string legacyDurability = "/data/ps5cemu/cemu/graphicPacks/downloadedGraphicPacks/BreathOfTheWild/Cheats/Durability/rules.txt";
	const std::string hearts = DownloadedKey("Cheats/InfiniteHearts");
	const std::string fps = DownloadedKey("Mods/FPS++");
	const SaveCase saves[] = {
		{"an entry of a pack that is not loaded survives",
			{{DownloadedKey("Cheats/InfiniteHearts"), true, false, {{"Preset", "On"}}}},
			{{durability, {}}},
			{{durability, {}}, {hearts, {{"Preset", "On"}}}}},
		{"a bundled pack's change lands under the downloaded key",
			{{BundledKey("Cheats/Durability"), true, false, {{"Preset", "On"}}}},
			{},
			{{durability, {{"Preset", "On"}}}}},
		{"a forced bundled pack writes under its own bundled key",
			{{BundledKey("Graphics"), true, false, {{"Resolution", "1440p"}}},
				{BundledKey("Mods/FPS++"), true, false, {{"FPS", "120"}}},
				{BundledKey("Workarounds/ReshadeCompatibility"), false, true, {}}},
			{{fps, {{"FPS", "60"}}}, {durability, {}}},
			{{fps, {{"FPS", "60"}}}, {durability, {}},
				{BundledKey("Graphics"), {{"Resolution", "1440p"}}},
				{BundledKey("Mods/FPS++"), {{"FPS", "120"}}},
				{BundledKey("Workarounds/ReshadeCompatibility"), {{"_disabled", "false"}}}}},
		{"a downloaded forced pack still writes under its own key",
			{{DownloadedKey("Graphics"), true, false, {{"Resolution", "1440p"}}}},
			{},
			{{DownloadedKey("Graphics"), {{"Resolution", "1440p"}}}}},
		{"a loaded pack replaces its own old entry",
			{{DownloadedKey("Cheats/InfiniteHearts"), true, false, {{"Preset", "New"}}}},
			{{hearts, {{"Preset", "Old"}, {"Gone", "row"}}}},
			{{hearts, {{"Preset", "New"}}}}},
		{"a legacy absolute key is erased when the relative one is written",
			{{DownloadedKey("Cheats/Durability"), true, false, {{"Preset", "New"}}}},
			{{legacyDurability, {{"Preset", "Old"}}}, {durability, {{"Preset", "Old"}}}},
			{{durability, {{"Preset", "New"}}}}},
		{"a legacy absolute key is erased when a bundled copy saves",
			{{BundledKey("Cheats/Durability"), true, false, {{"Preset", "New"}}}},
			{{legacyDurability, {{"Preset", "Old"}}}},
			{{durability, {{"Preset", "New"}}}}},
		{"a default-on pack turned off keeps its _disabled entry",
			{{DownloadedKey("Cheats/InfiniteHearts"), false, true, {}}},
			{},
			{{hearts, {{"_disabled", "false"}}}}},
		{"a pack that is off by default writes no entry",
			{{DownloadedKey("Cheats/InfiniteHearts"), false, false, {}}},
			{{durability, {}}},
			{{durability, {}}}},
		{"BetterVR's generated Graphics writes under its own key",
			{{"BetterVR/BreathOfTheWild_Graphics/rules.txt", true, false, {{"Resolution", "1440p"}}}},
			{},
			{{"BetterVR/BreathOfTheWild_Graphics/rules.txt", {{"Resolution", "1440p"}}}}},
	};
	for (const auto& save : saves)
		Check(SavedEntries(save.packs, save.before) == save.after, std::string("SavedEntries: ") + save.name);

	// PrepareVrPackChoices's mirror (pack_keys.h, MirroredVrChoices): the title page's downloaded
	// entries go to the bundled keys VR loads; a forced pack's downloaded entry, a pack this console
	// cannot run and a pack BetterVR ships no copy of get no bundled key, while a forced pack's own
	// bundled key (the one SavedKey writes) is kept. Every other bundled key is rebuilt, so a copy an
	// earlier start left cannot outlive the downloaded entry it came from.
	using Entries = std::map<std::string, std::map<std::string, std::string>>;
	const auto allBundled = [](const std::string&) { return true; };
	const auto noneDead = [](const std::string&) { return false; };
	{
		const Entries titles = {
			{DownloadedKey("Cheats/Durability"), {{"Preset", "On"}}},
			{DownloadedKey("Cheats/InfiniteHearts"), {{"Preset", "Off"}, {"_disabled", "false"}}},
		};
		const Entries expected = {
			{DownloadedKey("Cheats/Durability"), {{"Preset", "On"}}},
			{DownloadedKey("Cheats/InfiniteHearts"), {{"Preset", "Off"}, {"_disabled", "false"}}},
			{BundledKey("Cheats/Durability"), {{"Preset", "On"}}},
			{BundledKey("Cheats/InfiniteHearts"), {{"Preset", "Off"}, {"_disabled", "false"}}},
		};
		const VrPackMirror mirror = MirroredVrChoices(titles, allBundled, noneDead);
		Check(mirror.entries == expected && mirror.mirrored == 2 && mirror.missing.empty(),
			"the mirror copies enabled, disabled and presets to the bundled key");
	}
	{
		const Entries titles = {
			{DownloadedKey("Graphics"), {{"Resolution", "1440p"}}},
			{DownloadedKey("Mods/FPS++"), {{"FPS", "60"}}},
			{DownloadedKey("Workarounds/ReshadeCompatibility"), {{"Preset", "On"}}},
		};
		const VrPackMirror mirror = MirroredVrChoices(titles, allBundled, noneDead);
		Check(mirror.entries == titles && mirror.mirrored == 0 && mirror.missing.empty(), "the mirror skips the three forced packs");
	}
	{
		const Entries saved = {
			{BundledKey("Mods/FPS++"), {{"FPS", "120"}}},
			{DownloadedKey("Mods/FPS++"), {{"FPS", "60"}}},
		};
		const VrPackMirror mirror = MirroredVrChoices(saved, allBundled, noneDead);
		Check(mirror.entries == saved && mirror.mirrored == 0 && mirror.missing.empty(),
			"a forced pack's bundled key is kept, so its VR preset outlives the mirror");
	}
	{
		const Entries titles = {{DownloadedKey("Cheats/InfiniteStamina"), {{"Preset", "On"}}}};
		const VrPackMirror mirror =
			MirroredVrChoices(titles, allBundled, [](const std::string& rel) { return rel == "Cheats/InfiniteStamina"; });
		Check(mirror.entries == titles && mirror.mirrored == 0 && mirror.missing.empty(),
			"the mirror skips a pack this console cannot run");
	}
	{
		const std::string legacy = "/data/ps5cemu/cemu/graphicPacks/downloadedGraphicPacks/BreathOfTheWild/Cheats/Durability/rules.txt";
		const Entries titles = {{legacy, {{"Preset", "On"}}}};
		const VrPackMirror mirror = MirroredVrChoices(titles, allBundled, noneDead);
		Check(mirror.entries.count(BundledKey("Cheats/Durability")) > 0 &&
				  mirror.entries.at(BundledKey("Cheats/Durability")) == std::map<std::string, std::string>{{"Preset", "On"}} &&
				  mirror.mirrored == 1,
			"a legacy absolute key is matched");
	}
	{
		const Entries titles = {
			{legacyDurability, {{"Preset", "Old"}}},
			{DownloadedKey("Cheats/Durability"), {{"Preset", "New"}}},
		};
		const VrPackMirror mirror = MirroredVrChoices(titles, allBundled, noneDead);
		Check(mirror.entries.count(BundledKey("Cheats/Durability")) > 0 &&
				  mirror.entries.at(BundledKey("Cheats/Durability")) == std::map<std::string, std::string>{{"Preset", "New"}} &&
				  mirror.mirrored == 1,
			"the mirror copies the relative key a save writes, not a legacy absolute one");
	}
	{
		const Entries titles = {{DownloadedKey("Mods/DayLength"), {{"Preset", "On"}}}};
		const VrPackMirror mirror =
			MirroredVrChoices(titles, [](const std::string& rel) { return rel != "Mods/DayLength"; }, noneDead);
		Check(mirror.entries == titles && mirror.mirrored == 0 && mirror.missing == std::vector<std::string>{"Mods/DayLength"},
			"a pack with no bundled copy is counted, not copied");
	}
	{
		const Entries titles = {
			{DownloadedKey("Cheats/Durability"), {{"Preset", "On"}}},
			{BundledKey("Cheats/Durability"), {{"Preset", "Old"}}},
			{BundledKey("Mods/DayLength"), {{"Preset", "Old"}}},
			{"BetterVR/BreathOfTheWild_Graphics/rules.txt", {{"Resolution", "1440p"}}},
		};
		const Entries expected = {
			{DownloadedKey("Cheats/Durability"), {{"Preset", "On"}}},
			{BundledKey("Cheats/Durability"), {{"Preset", "On"}}},
			{"BetterVR/BreathOfTheWild_Graphics/rules.txt", {{"Resolution", "1440p"}}},
		};
		const VrPackMirror mirror = MirroredVrChoices(titles, allBundled, noneDead);
		Check(mirror.entries == expected && mirror.mirrored == 1,
			"a bundled key is rebuilt from the downloaded one, and dropped without one");
	}
	{
		// a VR session's save on a forced bundled copy, then the next VR start's mirror
		const std::vector<SavedPack> savedPacks = {{BundledKey("Mods/FPS++"), true, false, {{"FPS", "120"}}}};
		const Entries before = {{DownloadedKey("Mods/FPS++"), {{"FPS", "60"}}}};
		const VrPackMirror mirror = MirroredVrChoices(SavedEntries(savedPacks, before), allBundled, noneDead);
		Check(mirror.entries.count(BundledKey("Mods/FPS++")) > 0 &&
				  mirror.entries.at(BundledKey("Mods/FPS++")) == std::map<std::string, std::string>{{"FPS", "120"}} &&
				  mirror.entries.at(DownloadedKey("Mods/FPS++")) == std::map<std::string, std::string>{{"FPS", "60"}},
			"a forced pack's saved preset survives the next VR start, the title's copy untouched");
	}

	return failures ? 1 : 0;
}
