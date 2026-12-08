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

#ifndef SWORD1_VRDUMP_H
#define SWORD1_VRDUMP_H

#include "common/path.h"

namespace Sword1 {

class ResMan;

/**
 * Debug export of room graphics to PNG + JSON. The files are derived from the
 * game data and are meant for local use only.
 *
 * Config keys: "bsvr_dump_path" dumps every room as it is entered;
 * adding "bsvr_dump_all" dumps all rooms at startup and quits.
 */
class VrDump {
public:
	static void onNewScreen(ResMan *resMan, uint32 room);
	static bool runBatch(ResMan *resMan);

	static bool dumpRoom(ResMan *resMan, uint32 room, const Common::Path &baseDir);
	static int dumpAllRooms(ResMan *resMan, const Common::Path &baseDir);

	static Common::Path defaultDir();
};

} // End of namespace Sword1

#endif
