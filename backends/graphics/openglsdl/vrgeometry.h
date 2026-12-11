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

#ifndef BACKENDS_GRAPHICS_OPENGLSDL_VRGEOMETRY_H
#define BACKENDS_GRAPHICS_OPENGLSDL_VRGEOMETRY_H

// Geometry of the diorama, with no dependencies so it can be tested alone
// (tools/vr/test_geometry.cpp). Same model as tools/viewer/geometry.js: the
// nominal eye is at the origin looking at -Z and every point sits on the ray
// from that eye to its pixel, so from there the picture looks like the original.

#include <math.h>

namespace BsvrGeometry {

const float kPixel = 0.003f; ///< Metres per game pixel on the screen plane

// Layout of the game's 640x480 screen: the room is seen through a 640x400
// window with a 40 pixel menu bar above and below.
const int kWindowWidth = 640;
const int kWindowDepth = 400;
const int kScreenDepth = 480;
const int kMenuDepth = 40;

struct Vec3 {
	float x, y, z;
};

inline Vec3 operator+(const Vec3 &a, const Vec3 &b) { Vec3 v = {a.x + b.x, a.y + b.y, a.z + b.z}; return v; }
inline Vec3 operator-(const Vec3 &a, const Vec3 &b) { Vec3 v = {a.x - b.x, a.y - b.y, a.z - b.z}; return v; }
inline Vec3 operator*(const Vec3 &a, float s) { Vec3 v = {a.x * s, a.y * s, a.z * s}; return v; }
inline float dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(const Vec3 &a, const Vec3 &b) {
	Vec3 v = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
	return v;
}

struct Stage {
	float screen; ///< Distance to the screen plane in metres
	float relief; ///< 0 = flat
	int roomWidth, roomHeight;
	int scrollX, scrollY;
};

/** depth: 0..1 (1 = near). */
inline float distanceFor(float depth, float screen, float relief) {
	const float nearest = screen * (1 - 0.5f * relief);
	const float farthest = screen * (1 + relief);
	return 1 / (depth / nearest + (1 - depth) / farthest);
}

/** Offset that brings the visible part of a scrolling room in front of the eye. */
inline Vec3 scrollOffset(const Stage &s) {
	Vec3 v = {(s.roomWidth * 0.5f - (s.scrollX + kWindowWidth * 0.5f)) * kPixel,
	          ((s.scrollY + kWindowDepth * 0.5f) - s.roomHeight * 0.5f) * kPixel, 0};
	return v;
}

/** World position of a room pixel at the given depth. */
inline Vec3 roomPoint(const Stage &s, float px, float py, float depth) {
	const float k = distanceFor(depth, s.screen, s.relief) / s.screen;
	Vec3 v = {(px - s.roomWidth * 0.5f) * kPixel * k, (s.roomHeight * 0.5f - py) * kPixel * k, -s.screen * k};
	return v + scrollOffset(s);
}

/** World position of a pixel of the 640x480 game screen, on a plane at distance z. */
inline Vec3 screenPoint(const Stage &s, float wx, float wy, float z) {
	const float k = z / s.screen;
	Vec3 v = {(wx - kWindowWidth * 0.5f) * kPixel * k, (kScreenDepth * 0.5f - wy) * kPixel * k, -z};
	return v;
}

/** Inverse of roomPoint(): a point of the diorama as a 640x480 screen position. */
inline void toScreen(const Stage &s, const Vec3 &point, float &wx, float &wy) {
	const Vec3 p = point - scrollOffset(s);
	const float k = s.screen / -p.z;
	const float px = p.x * k / kPixel + s.roomWidth * 0.5f;
	const float py = s.roomHeight * 0.5f - p.y * k / kPixel;
	wx = px - s.scrollX;
	wy = py - s.scrollY + kMenuDepth;
}

/**
 * Inverse of screenPoint(): where the nominal eye sees a point of the world, as
 * a 640x480 screen position. A scrolled room slides as a whole, so its pixels no
 * longer sit on the eye's ray to their screen position: this is where they show.
 */
inline void projectToScreen(const Stage &s, const Vec3 &point, float &wx, float &wy) {
	const float k = s.screen / -point.z;
	wx = point.x * k / kPixel + kWindowWidth * 0.5f;
	wy = kScreenDepth * 0.5f - point.y * k / kPixel;
}

/**
 * Extra slide along X of a foreground built centred at the nearest depth, so that
 * it scrolls (1 + parallax) times as fast as the screen, like the game's layer.
 * The whole room already slides with the scroll, and at that depth the slide
 * looks 1 / nearScale times larger: only the rest is added.
 */
inline float foregroundShift(const Stage &s, float parallax) {
	const int centred = (s.roomWidth - kWindowWidth) / 2;
	const float nearScale = distanceFor(1, s.screen, s.relief) / s.screen;
	return -(s.scrollX - centred) * kPixel * ((1 + parallax) * nearScale - 1);
}

/** Distance along the ray to the triangle, or a negative value if it misses. */
inline float intersect(const Vec3 &origin, const Vec3 &dir, const Vec3 &a, const Vec3 &b, const Vec3 &c) {
	const Vec3 e1 = b - a, e2 = c - a, p = cross(dir, e2);
	const float det = dot(e1, p);
	if (fabsf(det) < 1e-9f)
		return -1;
	const Vec3 t = origin - a;
	const float u = dot(t, p) / det;
	if (u < 0 || u > 1)
		return -1;
	const Vec3 q = cross(t, e1);
	const float v = dot(dir, q) / det;
	if (v < 0 || u + v > 1)
		return -1;
	return dot(e2, q) / det;
}

inline float clamp01(float v) {
	return v < 0 ? 0 : (v > 1 ? 1 : v);
}

/**
 * Distance along the ray to the upright band between a left edge (top1, bottom1)
 * and a right one (top2, bottom2), or a negative value if it misses.
 * u (0..1, left to right) and v (0..1, top to bottom) give where it lands.
 */
inline float hitBand(const Vec3 &origin, const Vec3 &dir, const Vec3 &top1, const Vec3 &bottom1,
                     const Vec3 &top2, const Vec3 &bottom2, float &u, float &v) {
	float t = intersect(origin, dir, top1, top2, bottom1);
	if (t <= 0)
		t = intersect(origin, dir, top2, bottom2, bottom1);
	if (t <= 0)
		return -1;
	const Vec3 p = origin + dir * t;
	const float ex = top2.x - top1.x, ez = top2.z - top1.z, length = ex * ex + ez * ez;
	u = length > 0 ? clamp01(((p.x - top1.x) * ex + (p.z - top1.z) * ez) / length) : 0;
	const float top = top1.y + (top2.y - top1.y) * u, bottom = bottom1.y + (bottom2.y - bottom1.y) * u;
	v = top != bottom ? clamp01((top - p.y) / (top - bottom)) : 0;
	return t;
}

/**
 * Where a ray hits the plane z = -distance, as a 640x480 screen position.
 * @return false if the ray points away from it.
 */
inline bool hitScreenPlane(const Stage &s, const Vec3 &origin, const Vec3 &dir, float &wx, float &wy) {
	if (dir.z > -1e-6f)
		return false;
	const float t = (-s.screen - origin.z) / dir.z;
	if (t <= 0)
		return false;
	const Vec3 p = origin + dir * t;
	wx = p.x / kPixel + kWindowWidth * 0.5f;
	wy = kScreenDepth * 0.5f - p.y / kPixel;
	return true;
}

} // End of namespace BsvrGeometry

#endif
