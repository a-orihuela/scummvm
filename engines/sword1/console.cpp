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

#include "sword1/console.h"
#include "sword1/sword1.h"
#include "sword1/sound.h"
#include "sword1/logic.h"
#include "sword1/vrdump.h"
#include "common/config-manager.h"
#include "common/str.h"

namespace Sword1 {

SwordConsole::SwordConsole(SwordEngine *vm) : GUI::Debugger(), _vm(vm) {
	assert(_vm);
	registerCmd("dumpRoom",            WRAP_METHOD(SwordConsole, Cmd_DumpRoom));
	registerCmd("dumpAllRooms",        WRAP_METHOD(SwordConsole, Cmd_DumpAllRooms));
	if (_vm->isMac())
		registerCmd("speechEndianness",    WRAP_METHOD(SwordConsole, Cmd_SpeechEndianness));
}

SwordConsole::~SwordConsole() {
}

bool SwordConsole::Cmd_SpeechEndianness(int argc, const char **argv) {
	if (argc == 1) {
		debugPrintf("Using %s speech\n", _vm->_sound->_bigEndianSpeech ? "be" : "le");
		return true;
	}
	if (argc == 2) {
		if (scumm_stricmp(argv[1], "le") == 0) {
			_vm->_sound->_bigEndianSpeech = false;
			return false;
		} else if (scumm_stricmp(argv[1], "be") == 0) {
			_vm->_sound->_bigEndianSpeech = true;
			return false;
		}
	}
	debugPrintf("Usage: %s [le | be]\n", argv[0]);
	return true;
}

bool SwordConsole::Cmd_DumpRoom(int argc, const char **argv) {
	if (argc > 2) {
		debugPrintf("Usage: %s [room]\n", argv[0]);
		return true;
	}
	uint32 room = (argc == 2) ? atoi(argv[1]) : Logic::_scriptVars[SCREEN];
	bool ok = VrDump::dumpRoom(_vm->_resMan, room, VrDump::defaultDir());
	debugPrintf(ok ? "Room %u dumped\n" : "Could not dump room %u\n", room);
	return true;
}

bool SwordConsole::Cmd_DumpAllRooms(int argc, const char **argv) {
	debugPrintf("%d rooms dumped\n", VrDump::dumpAllRooms(_vm->_resMan, VrDump::defaultDir()));
	return true;
}

} // End of namespace Sword
