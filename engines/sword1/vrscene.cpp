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

#include "sword1/vrscene.h"
#include "sword1/logic.h"
#include "sword1/screen.h"
#include "sword1/sword1.h"

#include "common/compression/deflate.h"
#include "common/config-manager.h"
#include "common/debug.h"
#include "common/fs.h"
#include "common/hashmap.h"
#include "common/stream.h"
#include "common/system.h"
#include "common/util.h"
#include "graphics/cursorman.h"
#include "graphics/paletteman.h"
#include "graphics/surface.h"

namespace Sword1 {

namespace {

Common::Array<uint8> s_cursor;
int s_cursorWidth = 0, s_cursorHeight = 0;

// The palette on screen, 8 bits per channel and with the current fade.
// Screen::_currentPalette holds the 6-bit target of the fade instead.
uint8 s_palette[256 * 3];

void grabPalette() {
	g_system->getPaletteManager()->grabPalette(s_palette, 0, 256);
}

void convert(Bsvr::Image &out, const uint8 *src, int pitch, int width, int height,
             const uint8 *palette, int transparent) {
	out.create(width, height);
	byte *dst = out.rgba.data();
	for (int y = 0; y < height; y++, src += pitch) {
		for (int x = 0; x < width; x++, dst += 4) {
			const uint8 color = src[x];
			if (color == transparent)
				continue;
			memcpy(dst, palette + color * 3, 3);
			dst[3] = 255;
		}
	}
}

// ---- Menu bars -----------------------------------------------------------

const int kMenuSlots = SCREEN_WIDTH / 40;
const int kMenuSide = 80; ///< Pixels of a slot in the Reforged icons (2x)

/** The icon last drawn in each slot of the two bars (0 = top, 1 = bottom). */
struct MenuSlot {
	uint32 res = 0;
	uint32 frame = 0;
	bool selected = false;
};
MenuSlot s_slots[2][kMenuSlots];

/** A Reforged menu icon exported by tools/reforged/menu.py: normal and highlighted. */
struct MenuIconFile {
	bool ok = false;
	Common::Array<byte> rgba; ///< Two kMenuSide x kMenuSide images
};
Common::HashMap<uint32, MenuIconFile> s_menuIcons;
/** Most opaque pixels seen for an icon in 1996, to tell how far a fade has got. */
Common::HashMap<uint32, int> s_menuFull;

const MenuIconFile &loadMenuIcon(uint32 res) {
	MenuIconFile &icon = s_menuIcons[res];
	if (icon.ok || !icon.rgba.empty() || !ConfMan.hasKey("bsvr_assets"))
		return icon;
	icon.rgba.resize(1); // tried: do not read the file again if it fails
	const Common::FSNode node(ConfMan.getPath("bsvr_assets").appendComponent("menu")
	                              .appendComponent(Common::String::format("%08x.bsmi", res)));
	Common::SeekableReadStream *in = node.isReadable() ? node.createReadStream() : nullptr;
	if (!in)
		return icon;
	if (in->readUint32BE() == MKTAG('B', 'S', 'M', 'I') && in->readUint32LE() == (uint32)kMenuSide) {
		const uint32 packedSize = in->size() - in->pos();
		Common::Array<byte> packed(packedSize);
		unsigned long length = 2UL * kMenuSide * kMenuSide * 4;
		Common::Array<byte> data(length);
		if (in->read(packed.data(), packedSize) == packedSize &&
		    Common::inflateZlib(data.data(), &length, packed.data(), packedSize) &&
		    length == 2UL * kMenuSide * kMenuSide * 4) {
			icon.rgba = data;
			icon.ok = true;
		}
	}
	delete in;
	return icon;
}

/**
 * Builds a bar at twice the resolution of the game: Reforged icons where the
 * game has drawn one it knows, the game's own pixels elsewhere.
 */
void composeMenu(Bsvr::Image &out, int bar, const uint8 *src, int pitch) {
	Bsvr::Image small;
	convert(small, src, pitch, SCREEN_WIDTH, 40, s_palette, 0);
	out.create(SCREEN_WIDTH * 2, 80);
	for (int y = 0; y < 80; y++)
		for (int x = 0; x < SCREEN_WIDTH * 2; x++)
			memcpy(&out.rgba[(y * SCREEN_WIDTH * 2 + x) * 4], &small.rgba[((y / 2) * SCREEN_WIDTH + x / 2) * 4], 4);

	for (int slot = 0; slot < kMenuSlots; slot++) {
		const MenuSlot &s = s_slots[bar][slot];
		if (!s.res)
			continue;
		const MenuIconFile &icon = loadMenuIcon(s.res);
		if (!icon.ok)
			continue;
		int opaque = 0;
		for (int y = 0; y < 40; y++)
			for (int x = 0; x < 40; x++)
				opaque += small.rgba[(y * SCREEN_WIDTH + slot * 40 + x) * 4 + 3] ? 1 : 0;
		int &full = s_menuFull[s.res * 2 + (s.selected ? 1 : 0)];
		full = MAX(full, opaque);
		if (!opaque)
			continue; // the game has not drawn it (or has faded it out)
		const int alpha = MIN(256, opaque * 256 / full);
		const byte *img = icon.rgba.data() + (s.selected ? 1 : 0) * kMenuSide * kMenuSide * 4;
		for (int y = 0; y < kMenuSide; y++) {
			for (int x = 0; x < kMenuSide; x++) {
				byte *dst = &out.rgba[(y * SCREEN_WIDTH * 2 + slot * kMenuSide + x) * 4];
				const byte *p = img + (y * kMenuSide + x) * 4;
				memcpy(dst, p, 3);
				dst[3] = p[3] * alpha >> 8;
			}
		}
	}
}

/** A Reforged sprite exported by tools/reforged/sprites.py. */
struct SprFile {
	struct Tick {
		int32 x, y;
		uint32 image;
	};
	struct Img {
		uint32 w, h, size, offset;
	};
	uint32 kind = 0;  ///< 0: room animation, 1: mega (whole cell, feet anchored), 2: mega cycle (same, phase-mapped), 3: trimmed cells, placed in the room when registered (x != kUnplaced) or else fitted to the 1996 sprite (phase-mapped)
	uint32 scale = 1; ///< Pixels per room pixel
	Common::Array<Tick> ticks;
	Common::Array<Img> images;
	Common::Array<byte> blobs;
	Bsvr::Image cache; ///< Last image decoded
	int cached = -1;
};

const int32 kUnplaced = -2147483647 - 1; ///< Position of a kind 3 cell without a place in the room

Common::HashMap<uint32, SprFile *> s_sprites; // nullptr: no replacement

SprFile *loadSprites(uint32 resource) {
	if (s_sprites.contains(resource))
		return s_sprites[resource];
	SprFile *file = nullptr;
	if (ConfMan.hasKey("bsvr_assets")) {
		const Common::FSNode node(ConfMan.getPath("bsvr_assets").appendComponent("sprites")
		                              .appendComponent(Common::String::format("%08x.spr", resource)));
		Common::SeekableReadStream *in = node.isReadable() ? node.createReadStream() : nullptr;
		if (in && in->readUint32BE() == MKTAG('S', 'P', 'R', '1')) {
			file = new SprFile();
			file->kind = in->readUint32LE();
			file->scale = MAX<uint32>(1, in->readUint32LE());
			const uint32 ticks = in->readUint32LE(), images = in->readUint32LE();
			file->ticks.resize(ticks);
			for (uint32 i = 0; i < ticks; i++) {
				file->ticks[i].x = in->readSint32LE();
				file->ticks[i].y = in->readSint32LE();
				file->ticks[i].image = in->readUint32LE();
			}
			file->images.resize(images);
			uint32 offset = 0;
			for (uint32 i = 0; i < images; i++) {
				file->images[i].w = in->readUint32LE();
				file->images[i].h = in->readUint32LE();
				file->images[i].size = in->readUint32LE();
				file->images[i].offset = offset;
				offset += file->images[i].size;
			}
			file->blobs.resize(offset);
			if (in->read(file->blobs.data(), offset) != offset || in->err()) {
				delete file;
				file = nullptr;
			}
		}
		delete in;
	}
	s_sprites[resource] = file;
	return file;
}

/** Decodes the image of a tick into the cache of the file. */
const Bsvr::Image *decodeImage(SprFile *file, uint32 tick) {
	if (tick >= file->ticks.size() || file->ticks[tick].image >= file->images.size())
		return nullptr;
	const int index = file->ticks[tick].image;
	if (file->cached != index) {
		const SprFile::Img &img = file->images[index];
		file->cache.create(img.w, img.h);
		unsigned long length = (unsigned long)img.w * img.h * 4;
		file->cached = -1;
		if (!Common::inflateZlib(file->cache.rgba.data(), &length, file->blobs.data() + img.offset, img.size) ||
		    length != (unsigned long)img.w * img.h * 4)
			return nullptr;
		file->cached = index;
	}
	return &file->cache;
}

/** Opaque bounding box of an image, in its pixels. False if it is empty. */
bool opaqueBounds(const Bsvr::Image &image, int &x0, int &y0, int &x1, int &y1) {
	x0 = image.width;
	y0 = image.height;
	x1 = y1 = -1;
	for (int y = 0; y < (int)image.height; y++) {
		for (int x = 0; x < (int)image.width; x++) {
			if (image.rgba[(y * image.width + x) * 4 + 3]) {
				x0 = MIN(x0, x);
				x1 = MAX(x1, x);
				y0 = MIN(y0, y);
				y1 = MAX(y1, y);
			}
		}
	}
	return x1 >= 0;
}

/**
 * Puts the Reforged version of a sprite in its place. False if there is none.
 * The sprite is already placed where the game draws its 1996 frame (data, width x height):
 * kind 3 files hold trimmed cells without a position and are aligned to its opaque part.
 */
bool replaceSprite(Bsvr::Sprite &sprite, const SpriteSource &source, const uint8 *data, int dataWidth, int dataHeight) {
	if (!source.resource)
		return false;
	SprFile *file = loadSprites(source.resource);
	if (!file)
		return false;
	// Same number of frames: one to one. Otherwise a room animation keeps its phase
	// (frame / frameCount) in the Reforged cycle, and so does a mega cycle (kind 2: talking,
	// resting); a walking mega (kind 1) has no such correspondence.
	uint32 tick = source.frame;
	if (source.frameCount && file->ticks.size() != source.frameCount) {
		if (file->kind == 1 || file->ticks.empty())
			return false;
		tick = (uint32)(((uint64)source.frame * file->ticks.size()) / source.frameCount);
	}
	const Bsvr::Image *image = decodeImage(file, tick);
	if (!image)
		return false;
	const float k = 1.0f / file->scale;
	sprite.image = *image;
	sprite.width = image->width * k;
	sprite.height = image->height * k;
	if (file->kind == 3 && file->ticks[tick].x != kUnplaced) {
		// Registered against frames with a real position (tools/reforged/sprites.py): same place as them
		sprite.x = file->ticks[tick].x * k;
		sprite.y = file->ticks[tick].y * k;
	} else if (file->kind == 3) {
		// Centre of the opaque part and its lower edge, as the 1996 frame is drawn
		Bsvr::Image old;
		convert(old, data, dataWidth, dataWidth, dataHeight, s_palette, 0);
		int x0, y0, x1, y1;
		if (!opaqueBounds(old, x0, y0, x1, y1)) {
			sprite.width = sprite.height = 0; // back to the 1996 sprite, at its own size
			return false;
		}
		debug(2, "vr fit %08x frame %u: 1996 %dx%d, Reforged %.1fx%.1f", source.resource, source.frame,
		      x1 - x0 + 1, y1 - y0 + 1, sprite.width, sprite.height);
		const float centreX = sprite.x + (x0 + x1 + 1) * 0.5f;
		if (source.resource == 0x0603000D) {
			// The fall (CHNFNT): lower edge at the start of the cycle (standing, sitting), head
			// at its end; in between the anchor slides.
			// The slide covers the cells that have no place of their own (the placed ones come first).
			uint32 first = 0;
			while (first < file->ticks.size() && file->ticks[first].x != kUnplaced)
				first++;
			const uint32 last = file->ticks.size() - 1;
			const float t = last > first ? CLIP((float)((int)tick - (int)first) / (last - first), 0.0f, 1.0f) : 0.0f;
			const float bottomY = (y1 + 1) - sprite.height, topY = (float)y0;
			sprite.x = centreX - sprite.width * 0.5f;
			sprite.y += bottomY + (topY - bottomY) * t;
		} else {
			// Loops (sitting, talking, crying): every body part moves from cell to cell, and so
			// does the 1996 frame, so no part of either is a fixed point. The first frame seen
			// fixes the place (centre and head) and the rest keep it.
			static Common::HashMap<uint32, Common::Pair<float, float> > anchors;
			if (!anchors.contains(source.resource))
				anchors[source.resource] = Common::Pair<float, float>(centreX, sprite.y + y0);
			const Common::Pair<float, float> &anchor = anchors[source.resource];
			sprite.x = anchor.first - sprite.width * 0.5f;
			sprite.y = anchor.second;
		}
	} else if (file->kind == 1 || file->kind == 2) {
		const float s = source.scale / 256.0f;
		sprite.width *= s;
		sprite.height *= s;
		sprite.x = source.feetX - sprite.width * 0.5f;
		sprite.y = source.feetY - sprite.height * 0.96f;
	} else {
		sprite.x = file->ticks[tick].x * k;
		sprite.y = file->ticks[tick].y * k;
	}
	return true;
}

/** The Reforged foreground of a room, exported by tools/vr/export.py. */
struct ForegroundFile {
	int room = -1;
	int scale = 1;
	int width = 0, height = 0; ///< In pixels of the file
	Common::Array<byte> rgba;
};

ForegroundFile s_foreground;

/** Loads the foreground of a room into s_foreground. False if there is none. */
bool loadForeground(int room) {
	if (s_foreground.room == room)
		return !s_foreground.rgba.empty();
	s_foreground = ForegroundFile();
	s_foreground.room = room;
	if (!ConfMan.hasKey("bsvr_assets"))
		return false;
	const Common::FSNode node(ConfMan.getPath("bsvr_assets").appendComponent("foreground")
	                              .appendComponent(Common::String::format("room_%02d.bsfg", room)));
	Common::SeekableReadStream *in = node.isReadable() ? node.createReadStream() : nullptr;
	if (!in)
		return false;
	bool ok = false;
	if (in->readUint32BE() == MKTAG('B', 'S', 'F', 'G')) {
		const uint32 scale = in->readUint32LE(), width = in->readUint32LE(), height = in->readUint32LE();
		const uint32 packedSize = in->size() - in->pos();
		if (scale >= 1 && scale <= 8 && width >= (uint32)SCREEN_WIDTH * scale && height >= (uint32)SCREEN_DEPTH * scale &&
		    width <= 16384 && height <= 16384) {
			Common::Array<byte> packed(packedSize);
			unsigned long length = (unsigned long)width * height * 4;
			s_foreground.rgba.resize(length);
			if (in->read(packed.data(), packedSize) == packedSize &&
			    Common::inflateZlib(s_foreground.rgba.data(), &length, packed.data(), packedSize) &&
			    length == (unsigned long)width * height * 4) {
				s_foreground.scale = scale;
				s_foreground.width = width;
				s_foreground.height = height;
				ok = true;
			}
		}
	}
	delete in;
	if (!ok)
		s_foreground.rgba.clear();
	return ok;
}

/** Size in room pixels of a parallax layer of the game. */
bool parallaxSize(const uint8 *data, int &width, int &height) {
	if (!data)
		return false;
	width = READ_LE_UINT16(data + 16);
	height = READ_LE_UINT16(data + 18);
	return true;
}

/**
 * Cuts the window out of the Reforged foreground, scrolled like the parallax
 * of the game. False when the room has none or it does not match the game's.
 */
bool addReforgedForeground(int room, int roomW, int roomH, uint8 *first, uint8 *second) {
	// Room 54 uses its first layer behind the background; two layers cannot be told apart
	if (room == 54 || (first && second) || !loadForeground(room))
		return false;
	int paraW = 0, paraH = 0;
	if (!parallaxSize(first ? first : second, paraW, paraH))
		return false;
	// The file must be the same picture as the layer it replaces, repainted
	const int k = s_foreground.scale;
	if (ABS(s_foreground.width / k - paraW) > 2 || ABS(s_foreground.height / k - paraH) > 2)
		return false;
		const int scrollX = Logic::_scriptVars[SCROLL_OFFSET_X];
	const int scrollY = Logic::_scriptVars[SCROLL_OFFSET_Y];
	// Same rule as Screen::renderParallax()
	int x = roomW != SCREEN_WIDTH ? (int)(scrollX * ((s_foreground.width / (double)k - SCREEN_WIDTH) / (roomW - SCREEN_WIDTH))) : 0;
	int y = roomH != SCREEN_DEPTH ? (int)(scrollY * ((s_foreground.height / (double)k - SCREEN_DEPTH) / (roomH - SCREEN_DEPTH))) : 0;
	const int w = SCREEN_WIDTH * k, h = SCREEN_DEPTH * k;
	x = CLIP(x * k, 0, s_foreground.width - w);
	y = CLIP(y * k, 0, s_foreground.height - h);

	Bsvr::Image &out = Bsvr::pending().foreground;
	out.width = w;
	out.height = h;
	out.rgba.resize(w * h * 4);
	for (int row = 0; row < h; row++)
		memcpy(out.rgba.data() + row * w * 4, s_foreground.rgba.data() + ((y + row) * s_foreground.width + x) * 4, w * 4);
	Bsvr::pending().foregroundWidth = SCREEN_WIDTH;
	Bsvr::pending().foregroundHeight = SCREEN_DEPTH;
	return true;
}

} // End of anonymous namespace

void VrScene::newRoom(Screen *screen) {
	if (!Bsvr::enabled())
		return;
	Bsvr::Scene &scene = Bsvr::pending();
	scene.room = screen->_currentScreen;
	scene.roomWidth = screen->_scrnSizeX;
	scene.roomHeight = screen->_scrnSizeY;
	scene.background = Bsvr::Image();
	scene.sprites.clear();
	scene.foreground = Bsvr::Image();
}

void VrScene::beginFrame(Screen *) {
	if (!Bsvr::enabled())
		return;
	Bsvr::pending().sprites.clear();
	Bsvr::pending().foreground = Bsvr::Image();
	Bsvr::pending().foregroundWidth = Bsvr::pending().foregroundHeight = 0;
	grabPalette();
}

void VrScene::addSprite(Screen *screen, const uint8 *data, int x, int y, int width, int height,
                        Bsvr::SpriteLayer layer, bool masked, const SpriteSource &source) {
	if (!Bsvr::enabled() || SwordEngine::isPsx() || width <= 0 || height <= 0)
		return;
	Bsvr::pending().sprites.push_back(Bsvr::Sprite());
	Bsvr::Sprite &sprite = Bsvr::pending().sprites.back();
	sprite.x = x;
	sprite.y = y;
	sprite.layer = layer;
	if (source.resource) {
		static Common::HashMap<uint32, bool> seen;
		if (!seen.contains(source.resource)) {
			seen[source.resource] = true;
			const SprFile *file = loadSprites(source.resource);
			debug(1, "vr sprite %08x: %u frames (Reforged: %d, kind %d)", source.resource, source.frameCount,
			      file ? (int)file->ticks.size() : -1, file ? (int)file->kind : -1);
		}
	}
	if (!replaceSprite(sprite, source, data, width, height))
		convert(sprite.image, data, width, width, height, s_palette, 0);

	const int totalLayers = Screen::_roomDefTable[screen->_currentScreen].totalLayers;
	if (!masked || totalLayers <= 1)
		return;

	// Same rule as Screen::verticalMask(), but erasing the sprite instead of
	// painting the layer over it. A replacement has more pixels than the room
	// pixels it covers, so each pixel of the mask erases a block of them.
	const float roomW = sprite.width > 0 ? sprite.width : sprite.image.width;
	const float roomH = sprite.height > 0 ? sprite.height : sprite.image.height;
	const float kx = sprite.image.width / roomW, ky = sprite.image.height / roomH;
	const int left = MAX<int>((int)floorf(sprite.x), 0), top = MAX<int>((int)floorf(sprite.y), 0);
	const int right = MIN<int>((int)ceilf(sprite.x + roomW), screen->_scrnSizeX);
	const int bottom = MIN<int>((int)ceilf(sprite.y + roomH), screen->_scrnSizeY);
	if (left >= right || top >= bottom)
		return;
	const int gridPitch = screen->_gridSizeX + 2 * (SCREEN_LEFT_EDGE / SCRNGRID_X);
	const int lastRow = MIN<int>((bottom - 1) / SCRNGRID_Y, screen->_gridSizeY - 1);
	const int imageW = sprite.image.width, imageH = sprite.image.height;

	// With a scene (.bses) the cut-outs are drawn under the sprites: erase one only where a cut-out
	// covers that room pixel, or its legs would vanish over bare background
	const Bsvr::Coverage &cover = Bsvr::coverage();
	const bool onlyCovered = cover.room == screen->_currentScreen;

	for (int column = left / SCRNGRID_X; column <= (right - 1) / SCRNGRID_X; column++) {
		for (int level = totalLayers - 2; level >= 0; level--) {
			for (int row = lastRow; row >= top / SCRNGRID_Y; row--) {
				const uint16 *cell = screen->_layerGrid[level] + column + SCREEN_LEFT_EDGE / SCRNGRID_X +
				                     (row + SCREEN_TOP_EDGE / SCRNGRID_Y) * gridPitch;
				if (!*cell)
					break;
				const uint8 *block = screen->_layerBlocks[level + 1] + (READ_LE_UINT16(cell) - 1) * 128;
				for (int by = 0; by < SCRNGRID_Y; by++) {
					const int y0 = MAX<int>(0, (int)floorf((row * SCRNGRID_Y + by - sprite.y) * ky));
					const int y1 = MIN<int>(imageH, (int)ceilf((row * SCRNGRID_Y + by + 1 - sprite.y) * ky));
					if (y0 >= y1)
						continue;
					for (int bx = 0; bx < SCRNGRID_X; bx++) {
						if (!block[by * SCRNGRID_X + bx])
							continue;
						if (onlyCovered) {
							const int rx = column * SCRNGRID_X + bx, ry = row * SCRNGRID_Y + by;
							if (rx >= cover.width || ry >= cover.height || !cover.opaque[ry * cover.width + rx])
								continue;
						}
						const int x0 = MAX<int>(0, (int)floorf((column * SCRNGRID_X + bx - sprite.x) * kx));
						const int x1 = MIN<int>(imageW, (int)ceilf((column * SCRNGRID_X + bx + 1 - sprite.x) * kx));
						for (int sy = y0; sy < y1; sy++)
							for (int sx = x0; sx < x1; sx++)
								sprite.image.rgba[(sy * imageW + sx) * 4 + 3] = 0;
					}
				}
			}
		}
	}
}

void VrScene::addForeground(Screen *screen) {
	if (!Bsvr::enabled() || SwordEngine::isPsx() || !SwordEngine::_systemVars.parallaxOn)
		return;
	uint8 *first = screen->_currentScreen != 54 ? screen->_parallax[0] : nullptr;
	uint8 *second = screen->_parallax[1];
	if (!first && !second)
		return;
	if (addReforgedForeground(screen->_currentScreen, screen->_scrnSizeX, screen->_scrnSizeY, first, second))
		return;

	// Render the parallax alone on an empty room buffer
	Common::Array<uint8> empty;
	empty.resize(screen->_scrnSizeX * screen->_scrnSizeY);
	uint8 *room = screen->_screenBuf;
	screen->_screenBuf = empty.data();
	if (first)
		screen->renderParallax(first);
	if (second)
		screen->renderParallax(second);
	screen->_screenBuf = room;

	const int scrollX = Logic::_scriptVars[SCROLL_OFFSET_X];
	const int scrollY = Logic::_scriptVars[SCROLL_OFFSET_Y];
	convert(Bsvr::pending().foreground, empty.data() + scrollY * screen->_scrnSizeX + scrollX,
	        screen->_scrnSizeX, MIN<int>(SCREEN_WIDTH, screen->_scrnSizeX - scrollX),
	        MIN<int>(SCREEN_DEPTH, screen->_scrnSizeY - scrollY), s_palette, 0);
}

void VrScene::menuIcon(uint8 bar, uint8 slot, uint32 resource, uint32 frame, bool selected) {
	if (bar < 2 && slot < kMenuSlots) {
		s_slots[bar][slot].res = resource;
		s_slots[bar][slot].frame = frame;
		s_slots[bar][slot].selected = selected;
	}
}

void VrScene::setCursor(const uint8 *data, int width, int height, int hotX, int hotY) {
	if (!Bsvr::enabled())
		return;
	s_cursorWidth = width;
	s_cursorHeight = height;
	s_cursor.clear();
	if (data)
		s_cursor = Common::Array<uint8>(data, width * height);
	Bsvr::pending().cursorHotX = hotX;
	Bsvr::pending().cursorHotY = hotY;
}

void VrScene::publish(Screen *screen) {
	if (!Bsvr::enabled() || SwordEngine::isPsx() || !screen->_screenBuf)
		return;
	Bsvr::Scene &scene = Bsvr::pending();
	scene.scrollX = Logic::_scriptVars[SCROLL_OFFSET_X];
	scene.scrollY = Logic::_scriptVars[SCROLL_OFFSET_Y];

	grabPalette();
	uint32 current = 0, target = 0;
	for (int i = 3; i < 184 * 3; i++) {
		current += s_palette[i];
		target += screen->_currentPalette[i] << 2;
	}
	scene.brightness = target ? MIN(1.0f, (float)current / target) : 1.0f;

	static uint32 paletteSum = 0;
	if (!scene.background.width || paletteSum != current) {
		paletteSum = current;
		convert(scene.background, screen->_layerBlocks[0], screen->_scrnSizeX,
		        screen->_scrnSizeX, screen->_scrnSizeY, s_palette, -1);
		scene.backgroundSerial++;
	}

	// The menu bars are drawn straight to the screen, outside the room buffer
	Graphics::Surface *surface = g_system->lockScreen();
	if (surface && surface->format.bytesPerPixel == 1 && surface->h >= SCREEN_FULL_DEPTH) {
		composeMenu(scene.menuTop, 0, (const uint8 *)surface->getPixels(), surface->pitch);
		composeMenu(scene.menuBottom, 1, (const uint8 *)surface->getBasePtr(0, SCREEN_FULL_DEPTH - 40), surface->pitch);
	}
	g_system->unlockScreen();

	if (s_cursor.empty() || !CursorMan.isVisible())
		scene.cursor = Bsvr::Image();
	else
		convert(scene.cursor, s_cursor.data(), s_cursorWidth, s_cursorWidth, s_cursorHeight,
		        s_palette, 255);

	Bsvr::publish(g_system->getMillis());
}

} // End of namespace Sword1
