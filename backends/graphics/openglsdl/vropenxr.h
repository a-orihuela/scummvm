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

#ifndef BACKENDS_GRAPHICS_OPENGLSDL_VROPENXR_H
#define BACKENDS_GRAPHICS_OPENGLSDL_VROPENXR_H

/**
 * Shows the game inside an OpenXR headset: as a diorama while the engine
 * publishes a Bsvr::Scene, otherwise as the game window on a floating panel.
 * The controllers act as the mouse (trigger: left button, A/X: right button,
 * B/Y: Escape, menu: F5).
 * Every method must be called with ScummVM's OpenGL context current, and the
 * object must be destroyed before that context. On platforms without OpenXR
 * support all methods do nothing.
 */
class VrOpenXR {
public:
	VrOpenXR();
	~VrOpenXR();

	/**
	 * Copies the default framebuffer to the panel. Call before swapping
	 * buffers. The rectangle is the game's area inside the window, from the
	 * top left corner.
	 */
	void capture(int width, int height, int gameX, int gameY, int gameWidth, int gameHeight);

	bool isRunning() const;

	/**
	 * Handles runtime events and submits one headset frame, blocking at the
	 * headset's pace while the session runs.
	 *
	 * @return true when the session has just started and needs a redraw.
	 */
	bool tick();

private:
	struct Impl;
	Impl *_impl;
};

#endif
