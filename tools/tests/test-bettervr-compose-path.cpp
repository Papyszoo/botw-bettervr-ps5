// SPDX-License-Identifier: GPL-3.0-or-later
// The System page's Picture Scaling row (port/bettervr/xr/compose_path.h): the compose path a stereo
// frame takes from its eye image's size and bettervr.json's fastCompose. Fast is the default and
// fastCompose 1; Sharp is fastCompose 0. Run from the repository root.
#include "bettervr/xr/compose_path.h"

#include <cstdio>
#include <string>

static int s_failures = 0;

static void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_failures++;
}

static std::string FileText(const char* path) {
    std::string text;
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return text;
    char buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, read);
    std::fclose(file);
    return text;
}

static bool Contains(const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
}

// the runtime's eye size: photo-splat-vr's, the one Hmd2 reprojects there
static constexpr std::uint32_t kEyeWidth = 1984;
static constexpr std::uint32_t kEyeHeight = 2048;

static ps5cp::Path At(double scale, bool fast) {
    return ps5cp::Choose((std::uint32_t)(kEyeWidth * scale + 0.5), (std::uint32_t)(kEyeHeight * scale + 0.5),
        kEyeWidth, kEyeHeight, fast);
}

static const char* Name(ps5cp::Path path) {
    switch (path) {
    case ps5cp::Path::Copy: return "1x copy";
    case ps5cp::Path::Blit: return "scaled blit";
    case ps5cp::Path::Shader: return "full shader";
    }
    return "?";
}

int main() {
    // the five VR Resolution presets the pack offers, at both settings
    struct Case { double scale; ps5cp::Path fast; ps5cp::Path sharp; const char* name; };
    const Case cases[] = {
        {0.5, ps5cp::Path::Shader, ps5cp::Path::Shader, "0.5x"},
        {0.75, ps5cp::Path::Shader, ps5cp::Path::Shader, "0.75x"},
        {1.0, ps5cp::Path::Copy, ps5cp::Path::Copy, "1x"},
        {1.25, ps5cp::Path::Blit, ps5cp::Path::Shader, "1.25x"},
        {1.5, ps5cp::Path::Blit, ps5cp::Path::Shader, "1.5x"},
    };
    for (const Case& test : cases) {
        const ps5cp::Path fast = At(test.scale, true);
        const ps5cp::Path sharp = At(test.scale, false);
        std::printf("%s: Fast %s, Sharp %s\n", test.name, Name(fast), Name(sharp));
        if (fast != test.fast || sharp != test.sharp) s_failures++;
    }
    Check(At(1.0, true) == ps5cp::Path::Copy && At(1.0, false) == ps5cp::Path::Copy,
        "1x is the 1x copy path at both settings (nothing changes there)");
    Check(At(1.25, true) == ps5cp::Path::Blit, "1.25x Fast is the scaled blit, as before");
    Check(At(1.5, true) == ps5cp::Path::Blit, "1.5x Fast is the scaled blit now");
    Check(At(1.25, false) == ps5cp::Path::Shader && At(1.5, false) == ps5cp::Path::Shader,
        "Sharp is the four-tap shader at every resolution above 1x");
    Check(At(1.75, true) == ps5cp::Path::Shader && At(1.75, false) == ps5cp::Path::Shader,
        "above 1.5x both settings take the shader, as before");
    Check(At(2.0, true) == ps5cp::Path::Shader && At(2.0, false) == ps5cp::Path::Shader,
        "2x both settings take the shader");

    // the exact edges: one pixel over 1.5x leaves the blit, and a source smaller than the eye never blits
    Check(ps5cp::Choose(kEyeWidth * 3 / 2, kEyeHeight * 3 / 2, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Blit,
        "exactly 1.5x is the last size the Fast blit takes");
    Check(ps5cp::Choose(kEyeWidth * 3 / 2 + 1, kEyeHeight * 3 / 2, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Shader,
        "one pixel over 1.5x wide takes the shader at Fast");
    Check(ps5cp::Choose(kEyeWidth, kEyeHeight * 3 / 2 + 1, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Shader,
        "one pixel over 1.5x tall takes the shader at Fast");
    Check(ps5cp::Choose(kEyeWidth * 5 / 4, kEyeHeight * 5 / 4, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Blit,
        "the 1.25x size is still the blit (the picture and timing of the build before this row)");
    Check(ps5cp::Choose(kEyeWidth - 1, kEyeHeight, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Shader,
        "a source smaller than the eye is not the copy path and never the blit");
    Check(ps5cp::Choose(kEyeWidth, kEyeHeight, kEyeWidth, kEyeHeight, false) == ps5cp::Path::Copy,
        "an eye-sized source is the copy path even with Sharp");

    // a source rect narrower or taller than the eye still counts as above 1x if either side is larger
    Check(ps5cp::Choose(kEyeWidth + 1, kEyeHeight / 2, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Blit,
        "a wide, short source above 1x is still above 1x for Fast");
    Check(ps5cp::Choose(kEyeWidth + 1, kEyeHeight / 2, kEyeWidth, kEyeHeight, false) == ps5cp::Path::Shader,
        "and Sharp takes the shader for it");

    // the shipped runtime asks this header for both size decisions
    const std::string runtime = FileText("port/bettervr/xr/runtime.cpp");
    Check(Contains(runtime, "#include \"compose_path.h\""), "the runtime includes the compose path's header");
    Check(Contains(runtime, "ps5cp::Choose(swapchain->width, swapchain->height, kEyeWidth, kEyeHeight, false) == ps5cp::Path::Copy"),
        "the 1x copy path is chosen by the same function");
    Check(Contains(runtime, "ps5cp::Choose(swapchain->width, swapchain->height, kEyeWidth, kEyeHeight, true) == ps5cp::Path::Blit"),
        "the scaled blit is chosen by the same function");
    Check(Contains(runtime, "s.fastCompose = BetterVR_PS5_Setting(\"fastCompose\", 1.0f) != 0.0f;"),
        "the runtime still reads the existing bettervr.json key at session start");
    Check(Contains(runtime, "BetterVR_PS5_WriteSetting(\"fastCompose\""),
        "the row writes the same key back, with no second key");

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
