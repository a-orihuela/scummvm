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

#ifndef SWORD1_VRSCENE_H
#define SWORD1_VRSCENE_H

#include "common/bsvr.h"

namespace Sword1 {

class Screen;

/** Feeds the VR diorama (common/bsvr.h) from the room compositor. */
class VrScene {
public:
	static void newRoom(Screen *screen);

	/** Starts collecting the sprites of a frame. */
	static void beginFrame(Screen *screen);

	/**
	 * Records a sprite, before it is clipped and drawn.
	 * Coordinates are room pixels and may fall outside the room.
	 */
	static void addSprite(Screen *screen, const uint8 *data, int x, int y, int width, int height,
	                      Bsvr::SpriteLayer layer, bool masked);

	/** Records the foreground parallax layers. */
	static void addForeground(Screen *screen);

	static void setCursor(const uint8 *data, int width, int height, int hotX, int hotY);

	/** Publishes the frame that is about to be shown. */
	static void publish(Screen *screen);
};

} // End of namespace Sword1

#endif
