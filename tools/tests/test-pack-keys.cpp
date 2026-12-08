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

	Check(ForcedInVr("Graphics") && ForcedInVr("Mods/FPS++") && ForcedInVr("Workarounds/ReshadeCompatibility"),
		"the three forced packs are marked TV only");
	Check(!ForcedInVr("Cheats/Durability") && !ForcedInVr("Graphics ") && !ForcedInVr(""), "another pack is not");

	return failures ? 1 : 0;
}
