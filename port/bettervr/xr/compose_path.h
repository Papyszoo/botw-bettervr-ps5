// SPDX-License-Identifier: GPL-3.0-or-later
// BotW VR (docs/bettervr-ps5): the compose path a stereo frame's eye pictures take, from the eye
// image's size and bettervr.json's fastCompose (the System page's Picture Scaling row). An image of
// exactly the eye's size takes the 1x copy path; above 1x Fast keeps the one-linear-tap scaled blit
// up to and including 1.5x, and Sharp (fastCompose 0) takes the full-frame four-tap shader at every
// size above 1x. Above 1.5x Fast takes the shader as well, and below 1x the shader upscales with one
// bilinear tap, so nothing there depends on the row.
//
// Pure C++ (no Vulkan, no OpenXR), so tools/tests/test-bettervr-compose-path.cpp builds it on a PC.
// This is the size-and-setting decision only: the runtime also asks for the whole image as the source
// rect and for a format its blit takes before it chooses the blit, and those checks stay in xrEndFrame.
#pragma once

#include <cstdint>

namespace ps5cp
{
	enum class Path
	{
		Copy,   // each eye's own pixels copied into hmd2's buffer by the copy engine, the shader drawing the HUD's box
		Blit,   // Fast: one linear blit an eye into an eye-sized image, then the 1x copy path
		Shader, // the full-frame compose shader: four taps an output pixel above 1x, one below it
	};

	constexpr Path Choose(uint32_t width, uint32_t height, uint32_t eyeWidth, uint32_t eyeHeight, bool fast)
	{
		if (width == eyeWidth && height == eyeHeight)
			return Path::Copy;
		const bool above = width > eyeWidth || height > eyeHeight;
		if (fast && above && width <= eyeWidth * 3 / 2 && height <= eyeHeight * 3 / 2)
			return Path::Blit;
		return Path::Shader;
	}
}
