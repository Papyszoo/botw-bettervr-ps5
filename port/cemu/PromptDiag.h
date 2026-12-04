// SPDX-License-Identifier: GPL-3.0-or-later
// PS5Cemu: the game's own button-prompt textures, found rather than guessed (patches/cemu 0090).
//
// BotW draws its prompts from textures: the icon font's sheet, the action guide's key masks and
// the layout pictures. Which textures those are is not known until the game's own draws are seen,
// so this records them: the Font/ and Layout/ files as they open, and the decoded key
// (FNV-1a 64, width, height, GX2 format, guest address) of each small, flat 2D texture a draw
// samples. The player marks a prompt from the in-game menu, and the keys sampled since the last
// mark are written to Cemu's log.txt in one group.
//
// Off unless bettervr.json's "promptDiag" is non-zero (1 or true), read once as the game starts:
// each hook is then a flag check. On, the tables, the files and the marks are capped so a session
// stays a few hundred KiB of text. Only paths, sizes, formats, addresses and hashes are written:
// no pixels and no game files.

#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5promptdiag
{
	// The platform's one line in Cemu's log.txt (the Cemu hook defines it).
	void LogLine(const char* line);

	// The setting, read once at game start. Turning it on starts a new, empty table and logs the
	// caps; off is one relaxed flag check on every hook.
	void SetEnabled(bool enabled);
	bool Enabled();

	// FNV-1a 64 over the decoded upload bytes: the same texture has the same key every boot,
	// wherever the game put it in guest memory.
	uint64_t Fnv1a64(const void* data, std::size_t size);

	// A file the game opened: logged once if it is under Font/ or Layout/, an .sbfarc/.sblarc, or
	// the layout pack. size is the file's size, or 0 if it is not known.
	void FileOpened(const char* path, uint64_t size);

	// A decoded 2D upload, mip 0 and slice 0. The caller has already skipped depth, 3D, mipmapped
	// and overwritten textures; hash is Fnv1a64 of the decoded bytes.
	void TextureUploaded(uint32_t address, uint32_t width, uint32_t height, uint32_t format, uint64_t hash);

	// A texture unit this draw sequence binds. The key is live until the next Mark; uiDraw is the
	// hint BeginDraw set for the sequence.
	void TextureSampled(uint32_t address, uint32_t width, uint32_t height, uint32_t format);

	// A draw sequence's depth state: a UI/HUD draw is one without a depth test (or without a depth
	// attachment), the hint each live key carries into the mark.
	void BeginDraw(bool uiDraw);
	void EndDraw();

	// Writes the keys sampled since the last mark, UI first, then starts again. The in-game menu's
	// "Mark prompt visible" row calls this with the game's frame counter. Returns false when the
	// diagnostic is off or the mark cap has been reached, so the caller logs only a mark that was
	// written.
	bool Mark(const char* label, uint32_t frame);
}
