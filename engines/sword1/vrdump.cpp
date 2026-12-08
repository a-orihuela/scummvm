/* ScummVM - Graphic Adventure Engine
 *
 * ScummVM is the legal property of its developers, whose names
 * are too numerous to list here. Please refer to the COPYRIGHT
 * file distributed with this source distribution.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "sword1/vrdump.h"
#include "sword1/resman.h"
#include "sword1/screen.h"
#include "sword1/sword1.h"

#include "common/config-manager.h"
#include "common/file.h"
#include "graphics/surface.h"
#include "image/png.h"

namespace Sword1 {

// Palette 0 of a room covers colors 0..183, palette 1 (sprites) the rest
#define VRDUMP_ROOM_COLORS 184

static bool writeImage(const Common::Path &path, const Graphics::Surface &surface, const byte *palette) {
	Common::DumpFile file;
	if (!file.open(path, true) || !Image::writePNG(file, surface, palette)) {
		warning("VrDump: could not write '%s'", path.toString(Common::Path::kNativeSeparator).c_str());
		return false;
	}
	return true;
}

// Writes indexed pixels as RGBA; "transparent0" turns color 0 into alpha 0
static bool writeIndexed(const Common::Path &path, const byte *pixels, int width, int height,
						 const byte *palette, bool transparent0) {
	const Graphics::PixelFormat format = Graphics::PixelFormat::createFormatRGBA32();
	Graphics::Surface surface;
	surface.create(width, height, format);

	for (int y = 0; y < height; y++) {
		uint32 *dst = (uint32 *)surface.getBasePtr(0, y);
		for (int x = 0; x < width; x++) {
			byte color = pixels[y * width + x];
			if (transparent0 && !color)
				dst[x] = format.ARGBToColor(0, 0, 0, 0);
			else
				dst[x] = format.ARGBToColor(255, palette[color * 3], palette[color * 3 + 1], palette[color * 3 + 2]);
		}
	}

	bool ok = writeImage(path, surface, nullptr);
	surface.free();
	return ok;
}

// Writes a black and white image: white wherever the source color is not 0
static bool writeMask(const Common::Path &path, const byte *pixels, int width, int height) {
	byte gray[256 * 3];
	for (int i = 0; i < 256; i++)
		gray[i * 3] = gray[i * 3 + 1] = gray[i * 3 + 2] = i;

	Graphics::Surface surface;
	surface.create(width, height, Graphics::PixelFormat::createFormatCLUT8());
	byte *dst = (byte *)surface.getPixels();
	for (int i = 0; i < width * height; i++)
		dst[i] = pixels[i] ? 255 : 0;

	bool ok = writeImage(path, surface, gray);
	surface.free();
	return ok;
}

static void loadPalette(ResMan *resMan, uint32 id, int start, int count, byte *palette) {
	const byte *data = (const byte *)resMan->openFetchRes(id);
	// The resource holds 6-bit components
	for (int i = 0; i < count * 3; i++)
		palette[start * 3 + i] = data[i] << 2;
	resMan->resClose(id);
}

// Same line format as Screen::renderParallax(), decoding the whole image
static void decodeParallax(ResMan *resMan, const byte *data, byte *dest, int width, int height) {
	const uint32 *lineIndexes = (const uint32 *)(data + sizeof(ParallaxHeader));

	for (int y = 0; y < height; y++) {
		const byte *src = data + resMan->readUint32(lineIndexes + y);
		byte *line = dest + y * width;
		int x = 0;
		while (x < width) {
			x += *src++;
			if (x < width) {
				int copy = *src++;
				memcpy(line + x, src, MIN(copy, width - x));
				src += copy;
				x += copy;
			}
		}
	}
}

Common::Path VrDump::defaultDir() {
	if (ConfMan.hasKey("bsvr_dump_path"))
		return ConfMan.getPath("bsvr_dump_path");
	return Common::Path("bsvr_dump");
}

void VrDump::onNewScreen(ResMan *resMan, uint32 room) {
	if (ConfMan.hasKey("bsvr_dump_path"))
		dumpRoom(resMan, room, defaultDir());
}

bool VrDump::runBatch(ResMan *resMan) {
	if (!ConfMan.hasKey("bsvr_dump_all") || !ConfMan.getBool("bsvr_dump_all"))
		return false;
	dumpAllRooms(resMan, defaultDir());
	return true;
}

int VrDump::dumpAllRooms(ResMan *resMan, const Common::Path &baseDir) {
	int count = 0;
	for (uint32 room = 0; room < TOTAL_ROOMS; room++) {
		if (dumpRoom(resMan, room, baseDir))
			count++;
	}
	debug("VrDump: %d rooms written to '%s'", count, baseDir.toString(Common::Path::kNativeSeparator).c_str());
	return count;
}

bool VrDump::dumpRoom(ResMan *resMan, uint32 room, const Common::Path &baseDir) {
	if (SwordEngine::isPsx()) {
		warning("VrDump: the PSX version is not supported");
		return false;
	}
	if (room >= TOTAL_ROOMS)
		return false;

	const RoomDef &def = Screen::_roomDefTable[room];
	if (!def.totalLayers || !def.sizeX || !def.sizeY || !def.layers[0])
		return false;

	const Common::Path dir = baseDir.appendComponent(Common::String::format("room_%02u", room));
	const int width = def.sizeX;
	const int height = def.sizeY;
	const int columns = width / SCRNGRID_X;
	const int rows = height / SCRNGRID_Y;

	byte palette[256 * 3];
	loadPalette(resMan, def.palettes[0], 0, VRDUMP_ROOM_COLORS, palette);
	loadPalette(resMan, def.palettes[1], VRDUMP_ROOM_COLORS, 256 - VRDUMP_ROOM_COLORS, palette);
	palette[0] = palette[1] = palette[2] = 0;

	bool ok = true;

	// Room 54 draws a parallax behind the background, seen through color 0
	const byte *background = (const byte *)resMan->openFetchRes(def.layers[0]);
	ok &= writeIndexed(dir.appendComponent("bg.png"), background, width, height, palette, room == 54);
	resMan->resClose(def.layers[0]);

	Common::String layersJson;
	byte *canvas = (byte *)malloc(width * height);

	for (int layer = 1; layer < def.totalLayers; layer++) {
		const byte *blocks = (const byte *)resMan->openFetchRes(def.layers[layer]) + sizeof(Header);
		const uint16 *grid = (const uint16 *)resMan->openFetchRes(def.grids[layer - 1]) + 14;
		// The grid also covers the off screen margins of the imaginary screen
		const int gridPitch = columns + 2 * (SCREEN_LEFT_EDGE / SCRNGRID_X);

		memset(canvas, 0, width * height);
		Common::String floorJson;

		for (int col = 0; col < columns; col++) {
			int floorY = -1;
			for (int row = 0; row < rows; row++) {
				uint16 value = resMan->readUint16(grid + (row + SCREEN_TOP_EDGE / SCRNGRID_Y) * gridPitch
												  + col + SCREEN_LEFT_EDGE / SCRNGRID_X);
				if (!value)
					continue;

				const byte *block = blocks + (value - 1) * SCRNGRID_X * SCRNGRID_Y;
				for (int y = 0; y < SCRNGRID_Y; y++)
					memcpy(canvas + (row * SCRNGRID_Y + y) * width + col * SCRNGRID_X,
						   block + y * SCRNGRID_X, SCRNGRID_X);
				floorY = (row + 1) * SCRNGRID_Y;
			}
			floorJson += Common::String::format("%s%d", col ? ", " : "", floorY);
		}

		resMan->resClose(def.grids[layer - 1]);
		resMan->resClose(def.layers[layer]);

		ok &= writeIndexed(dir.appendComponent(Common::String::format("layer%d.png", layer)),
						   canvas, width, height, palette, true);
		ok &= writeMask(dir.appendComponent(Common::String::format("mask%d.png", layer)), canvas, width, height);

		layersJson += Common::String::format(
			"%s\n    {\"index\": %d, \"resource\": %u, \"grid\": %u, \"floorY\": [%s]}",
			layer > 1 ? "," : "", layer, def.layers[layer], def.grids[layer - 1], floorJson.c_str());
	}

	free(canvas);

	Common::String parallaxJson;

	for (int i = 0; i < 2; i++) {
		if (!def.parallax[i])
			continue;

		const byte *data = (const byte *)resMan->openFetchRes(def.parallax[i]);
		const ParallaxHeader *header = (const ParallaxHeader *)data;
		const int paraWidth = resMan->getUint16(header->sizeX);
		const int paraHeight = resMan->getUint16(header->sizeY);

		byte *pixels = (byte *)calloc(paraWidth, paraHeight);
		decodeParallax(resMan, data, pixels, paraWidth, paraHeight);
		resMan->resClose(def.parallax[i]);

		ok &= writeIndexed(dir.appendComponent(Common::String::format("parallax%d.png", i)),
						   pixels, paraWidth, paraHeight, palette, true);
		free(pixels);

		parallaxJson += Common::String::format(
			"%s\n    {\"index\": %d, \"resource\": %u, \"width\": %d, \"height\": %d, \"behindBackground\": %s}",
			parallaxJson.empty() ? "" : ",", i, def.parallax[i], paraWidth, paraHeight,
			(room == 54 && i == 0) ? "true" : "false");
	}

	Common::String json = Common::String::format(
		"{\n"
		"  \"room\": %u,\n"
		"  \"width\": %d,\n"
		"  \"height\": %d,\n"
		"  \"maxScrollX\": %d,\n"
		"  \"maxScrollY\": %d,\n"
		"  \"gridWidth\": %d,\n"
		"  \"cellWidth\": %d,\n"
		"  \"cellHeight\": %d,\n"
		"  \"totalLayers\": %d,\n"
		"  \"background\": %u,\n"
		"  \"palettes\": [%u, %u],\n",
		room, width, height, MAX(0, width - SCREEN_WIDTH), MAX(0, height - SCREEN_DEPTH),
		def.gridWidth, SCRNGRID_X, SCRNGRID_Y, def.totalLayers, def.layers[0],
		def.palettes[0], def.palettes[1]);
	json += "  \"layers\": [" + layersJson + "\n  ],\n";
	json += "  \"parallax\": [" + parallaxJson + "\n  ]\n}\n";

	Common::DumpFile file;
	if (!file.open(dir.appendComponent("room.json"), true)) {
		warning("VrDump: could not write room.json for room %u", room);
		return false;
	}
	file.writeString(json);

	return ok;
}

} // End of namespace Sword1
