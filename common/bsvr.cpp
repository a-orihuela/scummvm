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

#include "common/bsvr.h"
#include "common/config-manager.h"

namespace Bsvr {

static Scene *s_pending = nullptr;
static Scene *s_front = nullptr;

bool enabled() {
	return (ConfMan.hasKey("bsvr_vr") && ConfMan.getBool("bsvr_vr")) ||
	       (ConfMan.hasKey("bsvr_preview") && ConfMan.getBool("bsvr_preview"));
}

Coverage &coverage() {
	static Coverage c;
	return c;
}

Scene &pending() {
	if (!s_pending)
		s_pending = new Scene();
	return *s_pending;
}

void publish(uint32 time) {
	if (!s_front)
		s_front = new Scene();
	const uint32 serial = s_front->serial + 1;
	// The background is the biggest image and rarely changes: keep the published one when it is the same
	Scene &next = pending();
	const bool sameBackground = s_front->serial && next.backgroundSerial == s_front->backgroundSerial &&
	                            next.background.width == s_front->background.width &&
	                            next.background.height == s_front->background.height;
	Common::Array<byte> kept, mine;
	if (sameBackground)
		kept.swap(s_front->background.rgba);
	if (sameBackground)
		mine.swap(next.background.rgba); // so that the assignment below does not copy it
	*s_front = next;
	if (sameBackground) {
		kept.swap(s_front->background.rgba);
		mine.swap(next.background.rgba);
	}
	s_front->time = time;
	s_front->serial = serial;
}

const Scene *current(uint32 now, uint32 maxAge) {
	if (!s_front || !s_front->serial || now - s_front->time > maxAge)
		return nullptr;
	return s_front;
}

} // End of namespace Bsvr
