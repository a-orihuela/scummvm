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

#ifndef BACKENDS_GRAPHICS_OPENGLSDL_VRDIORAMA_H
#define BACKENDS_GRAPHICS_OPENGLSDL_VRDIORAMA_H

#include "backends/graphics/openglsdl/vrgeometry.h"

namespace Bsvr {
struct Scene;
}

/**
 * Draws a Bsvr::Scene as a 3D diorama with fixed function OpenGL, into the
 * current framebuffer. The OpenGL state is restored afterwards.
 *
 * Config keys: "bsvr_assets" folder with room_NN.bsvr files made by
 * tools/vr/export.py, "bsvr_screen_cm" distance (200), "bsvr_relief" in
 * percent (40).
 */
class VrDiorama {
public:
	/**
	 * Desktop preview without a headset ("bsvr_preview"): draws the current
	 * scene over the window, from an eye displaced by "bsvr_preview_x_cm" and
	 * "bsvr_preview_y_cm", and saves it to "bsvr_preview_shot" now and then.
	 */
	void preview(int width, int height);

	VrDiorama();
	~VrDiorama();

	/** Loads the room and textures of the scene. Call once before drawing. */
	void update(const Bsvr::Scene &scene);

	/**
	 * Draws one view. Matrices are column major, as OpenGL takes them.
	 * pointer, if not null, is the game screen position of the cursor;
	 * ray, if not null, is the controller ray (origin and end).
	 */
	void draw(const Bsvr::Scene &scene, int width, int height, const float *projection, const float *view,
	          const float *pointer, const BsvrGeometry::Vec3 *ray);

	/**
	 * Intersects a ray with the diorama and the menu bars.
	 * @return false if it points away; wx and wy are 640x480 screen positions
	 * clamped to the screen, hit the point reached.
	 */
	bool pick(const Bsvr::Scene &scene, const BsvrGeometry::Vec3 &origin, const BsvrGeometry::Vec3 &dir,
	          float &wx, float &wy, BsvrGeometry::Vec3 &hit) const;

private:
	struct Impl;
	Impl *_impl;
};

#endif
