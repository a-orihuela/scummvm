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
	grabPalette();
}

void VrScene::addSprite(Screen *screen, const uint8 *data, int x, int y, int width, int height,
                        Bsvr::SpriteLayer layer, bool masked) {
	if (!Bsvr::enabled() || SwordEngine::isPsx() || width <= 0 || height <= 0)
		return;
	Bsvr::pending().sprites.push_back(Bsvr::Sprite());
	Bsvr::Sprite &sprite = Bsvr::pending().sprites.back();
	sprite.x = x;
	sprite.y = y;
	sprite.layer = layer;
	convert(sprite.image, data, width, width, height, s_palette, 0);

	const int totalLayers = Screen::_roomDefTable[screen->_currentScreen].totalLayers;
	if (!masked || totalLayers <= 1)
		return;

	// Same rule as Screen::verticalMask(), but erasing the sprite instead of
	// painting the layer over it.
	const int left = MAX(x, 0), top = MAX(y, 0);
	const int right = MIN<int>(x + width, screen->_scrnSizeX);
	const int bottom = MIN<int>(y + height, screen->_scrnSizeY);
	if (left >= right || top >= bottom)
		return;
	const int gridPitch = screen->_gridSizeX + 2 * (SCREEN_LEFT_EDGE / SCRNGRID_X);
	const int lastRow = MIN<int>((bottom - 1) / SCRNGRID_Y, screen->_gridSizeY - 1);

	for (int column = left / SCRNGRID_X; column <= (right - 1) / SCRNGRID_X; column++) {
		for (int level = totalLayers - 2; level >= 0; level--) {
			for (int row = lastRow; row >= top / SCRNGRID_Y; row--) {
				const uint16 *cell = screen->_layerGrid[level] + column + SCREEN_LEFT_EDGE / SCRNGRID_X +
				                     (row + SCREEN_TOP_EDGE / SCRNGRID_Y) * gridPitch;
				if (!*cell)
					break;
				const uint8 *block = screen->_layerBlocks[level + 1] + (READ_LE_UINT16(cell) - 1) * 128;
				for (int by = 0; by < SCRNGRID_Y; by++) {
					const int sy = row * SCRNGRID_Y + by - y;
					if (sy < 0 || sy >= height)
						continue;
					for (int bx = 0; bx < SCRNGRID_X; bx++) {
						const int sx = column * SCRNGRID_X + bx - x;
						if (sx >= 0 && sx < width && block[by * SCRNGRID_X + bx])
							sprite.image.rgba[(sy * width + sx) * 4 + 3] = 0;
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
		convert(scene.menuTop, (const uint8 *)surface->getPixels(), surface->pitch,
		        SCREEN_WIDTH, 40, s_palette, 0);
		convert(scene.menuBottom, (const uint8 *)surface->getBasePtr(0, SCREEN_FULL_DEPTH - 40), surface->pitch,
		        SCREEN_WIDTH, 40, s_palette, 0);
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
