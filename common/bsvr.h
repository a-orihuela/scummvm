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

#ifndef COMMON_BSVR_H
#define COMMON_BSVR_H

#include "common/array.h"
#include "common/scummsys.h"

/**
 * What an engine wants shown as a diorama in VR. The engine fills a scene and
 * publishes it, the graphics backend draws the last published one. Both run on
 * the main thread.
 */
namespace Bsvr {

/** Pixels are bytes in R, G, B, A order. */
struct Image {
	int width = 0, height = 0;
	Common::Array<byte> rgba;

	void create(int w, int h) {
		width = w;
		height = h;
		rgba.clear();
		rgba.resize(w * h * 4);
	}
};

enum SpriteLayer {
	kLayerBack,   ///< Painted on the background, follows its relief
	kLayerStand,  ///< Characters and objects: upright at the depth of their base
	kLayerFront   ///< Texts and effects, in front of everything
};

struct Sprite {
	float x = 0, y = 0; ///< Top left corner in room pixels
	float width = 0, height = 0; ///< Size in room pixels; 0 = the size of the image (replacements are larger)
	SpriteLayer layer = kLayerStand;
	Image image;
};

struct Scene {
	uint32 time = 0;   ///< OSystem::getMillis() when published
	uint32 serial = 0; ///< Increases with every publish
	int room = 0;
	int roomWidth = 0, roomHeight = 0;
	int scrollX = 0, scrollY = 0;
	float brightness = 1.0f;        ///< Palette fade, for replacement backgrounds
	Image background;               ///< The game's own background, drawn if there is no replacement
	uint32 backgroundSerial = 0;
	Common::Array<Sprite> sprites;  ///< In painting order
	Image foreground;               ///< Parallax layer over the visible window
	float foregroundWidth = 0, foregroundHeight = 0; ///< Window pixels it covers; 0 = its own size
	Image menuTop, menuBottom;
	Image cursor;
	int cursorHotX = 0, cursorHotY = 0;
};

/**
 * Where the cut-outs of the room's scene (.bses) are opaque, in room pixels. The renderer fills it
 * when it loads the scene; the engine erases a sprite with the game's priority layers only there,
 * since elsewhere nothing of the new art would cover it.
 */
struct Coverage {
	int room = -1;
	int width = 0, height = 0;
	Common::Array<byte> opaque;
};
Coverage &coverage();

/** True when the config asks for VR or for its desktop preview. */
bool enabled();

/** The scene being built by the engine. */
Scene &pending();
void publish(uint32 time);

/** The last published scene, or nullptr if it is older than maxAge milliseconds. */
const Scene *current(uint32 now, uint32 maxAge);

} // End of namespace Bsvr

#endif
