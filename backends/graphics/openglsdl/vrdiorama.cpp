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

#define FORBIDDEN_SYMBOL_ALLOW_ALL

#include "common/scummsys.h"

#if defined(WIN32) && defined(_MSC_VER)

#include <windows.h>
#include <GL/gl.h>

#include "backends/graphics/openglsdl/vrdiorama.h"
#include "backends/platform/sdl/sdl-sys.h"
#include "common/array.h"
#include "common/bsvr.h"
#include "common/compression/deflate.h"
#include "common/config-manager.h"
#include "common/events.h"
#include "common/file.h"
#include "common/fs.h"
#include "common/system.h"
#include "common/textconsole.h"
#include "common/util.h"
#include "graphics/surface.h"
#include "image/png.h"

using namespace BsvrGeometry;

namespace {

const GLenum kArrayBuffer = 0x8892;
const GLenum kElementArrayBuffer = 0x8893;
const GLenum kArrayBufferBinding = 0x8894;
const GLenum kElementArrayBufferBinding = 0x8895;
const GLenum kCurrentProgram = 0x8B8D;
const GLenum kActiveTexture = 0x84E0;
const GLenum kClientActiveTexture = 0x84E1;
const GLenum kTexture0 = 0x84C0;
const GLenum kVertexArrayBinding = 0x85B5;
const GLenum kClampToEdge = 0x812F;
const GLenum kFramebufferSrgb = 0x8DB9;

typedef void (APIENTRY *BindBufferProc)(GLenum, GLuint);
typedef void (APIENTRY *UseProgramProc)(GLuint);
typedef void (APIENTRY *ActiveTextureProc)(GLenum);
typedef void (APIENTRY *BindVertexArrayProc)(GLuint);

const int kCell = 2;            // game pixels per grid cell, as in tools/vr/export.py
const float kMaxJump = 0.08f;   // depth step that cuts the mesh when there is a back layer

struct Vertex {
	float x, y, z, u, v;
};

struct Layer {
	GLuint texture = 0;
	GLuint list = 0; // display list of the mesh, rebuilt when the mesh changes
	int cols = 0, rows = 0;
	// Box in room pixels covered by the mesh; bw = 0: the whole room. A scene (.bses) is taller than the room.
	float bx = 0, by = 0, bw = 0, bh = 0;
	Common::Array<float> depths;
	Common::Array<uint32> index;
	Common::Array<Vertex> vertices;

	float depthAt(float px, float py) const {
		if (depths.empty())
			return 0.5f;
		const float cw = bw > 0 ? bw / (cols - 1) : kCell, ch = bh > 0 ? bh / (rows - 1) : kCell;
		const int i = CLIP<int>((int)((px - bx) / cw + 0.5f), 0, cols - 1);
		const int j = CLIP<int>((int)((py - by) / ch + 0.5f), 0, rows - 1);
		return depths[j * cols + i];
	}
};

/** Coarse copy of an image's alpha, to aim through its transparent parts. */
struct AlphaMask {
	Common::Array<byte> opaque;
	int width = 0, height = 0;

	void build(const byte *rgba, int w, int h) {
		const int step = MAX(1, MAX(w, h) / 256);
		width = (w + step - 1) / step;
		height = (h + step - 1) / step;
		opaque.resize(width * height);
		for (int j = 0; j < height; j++) {
			for (int i = 0; i < width; i++)
				opaque[j * width + i] = rgba[((j * step) * w + i * step) * 4 + 3] > 127;
		}
	}

	/** u, v: 0..1 across and down. */
	bool at(float u, float v) const {
		if (opaque.empty())
			return true;
		return opaque[CLIP<int>((int)(v * height), 0, height - 1) * width + CLIP<int>((int)(u * width), 0, width - 1)] != 0;
	}
};

/** Whether a game image is opaque at u, v (0..1 across and down). */
bool opaqueAt(const Bsvr::Image &image, float u, float v) {
	if (image.width <= 0 || image.height <= 0 || image.rgba.size() < (uint)(image.width * image.height * 4))
		return false;
	const int i = CLIP<int>((int)(u * image.width), 0, image.width - 1), j = CLIP<int>((int)(v * image.height), 0, image.height - 1);
	return image.rgba[(j * image.width + i) * 4 + 3] > 127;
}

/** A cut-out of a scene: columns of equal width, each with its own depth, drawn from far to near. */
struct Element {
	GLuint texture = 0;
	AlphaMask mask;
	int strips = 1;
	float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	Common::Array<float> depths;
	Common::Array<Vertex> vertices; // 2 rows of strips + 1 vertices
};

void upload(GLuint &texture, const byte *rgba, int width, int height) {
	if (!texture) {
		glGenTextures(1, &texture);
		glBindTexture(GL_TEXTURE_2D, texture);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kClampToEdge);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kClampToEdge);
	}
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

} // End of anonymous namespace

struct VrDiorama::Impl {
	Stage stage = {2.0f, 0.4f, kWindowWidth, kWindowDepth, 0, 0};
	int room = -1;
	int roomWidth = 0, roomHeight = 0;
	bool replaced = false; // using the asset's background instead of the game's
	uint32 backgroundSerial = 0, serial = 0;
	Layer front, back;
	// Scene of the room (room_NN.bses, tools/vr/escena_pack.py): background mesh in `front`, cut-outs
	// in front of it and a foreground wider than the room. Replaces the room's .bsvr and .bsfg.
	bool hasScene = false;
	Common::Array<Element> elements;
	GLuint sceneForeground = 0;
	float fgBox[4] = {0, 0, 0, 0}, fgParallax = 0;
	Vertex fgVertices[4];
	GLuint foreground = 0, menuTop = 0, menuBottom = 0, cursor = 0;
	Common::Array<GLuint> sprites;
	uint32 previewFrames = 0;

	BindBufferProc bindBuffer = nullptr;
	UseProgramProc useProgram = nullptr;
	ActiveTextureProc activeTexture = nullptr, clientActiveTexture = nullptr;
	BindVertexArrayProc bindVertexArray = nullptr;

	GLint oldProgram = 0, oldArray = 0, oldElements = 0, oldActive = 0, oldClientActive = 0, oldVertexArray = 0;
	GLint oldUnpack = 4;

	void pushState() {
		glGetIntegerv(kCurrentProgram, &oldProgram);
		glGetIntegerv(kActiveTexture, &oldActive);
		glGetIntegerv(kClientActiveTexture, &oldClientActive);
		if (bindVertexArray) {
			glGetIntegerv(kVertexArrayBinding, &oldVertexArray);
			bindVertexArray(0);
		}
		glGetIntegerv(kArrayBufferBinding, &oldArray);
		glGetIntegerv(kElementArrayBufferBinding, &oldElements);
		if (useProgram)
			useProgram(0);
		if (bindBuffer) {
			bindBuffer(kArrayBuffer, 0);
			bindBuffer(kElementArrayBuffer, 0);
		}
		if (activeTexture) {
			activeTexture(kTexture0);
			clientActiveTexture(kTexture0);
		}
		glPushAttrib(GL_ALL_ATTRIB_BITS);
		glPushClientAttrib(GL_CLIENT_ALL_ATTRIB_BITS);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		glMatrixMode(GL_TEXTURE);
		glPushMatrix();
		glLoadIdentity();
		glMatrixMode(GL_PROJECTION);
		glPushMatrix();
		glMatrixMode(GL_MODELVIEW);
		glPushMatrix();
	}

	void popState() {
		glMatrixMode(GL_TEXTURE);
		glPopMatrix();
		glMatrixMode(GL_PROJECTION);
		glPopMatrix();
		glMatrixMode(GL_MODELVIEW);
		glPopMatrix();
		glPopClientAttrib();
		glPopAttrib();
		if (activeTexture) {
			activeTexture(oldActive);
			clientActiveTexture(oldClientActive);
		}
		if (bindVertexArray)
			bindVertexArray(oldVertexArray);
		if (bindBuffer) {
			bindBuffer(kArrayBuffer, oldArray);
			bindBuffer(kElementArrayBuffer, oldElements);
		}
		if (useProgram)
			useProgram(oldProgram);
	}

	/** Reads <bsvr_assets>/room_NN.bsvr, see tools/vr/export.py. */
	bool load(int number) {
		if (!ConfMan.hasKey("bsvr_assets"))
			return false;
		clearScene();
		if (loadScene(number))
			return true;
		clearScene();
		const Common::FSNode node(ConfMan.getPath("bsvr_assets").appendComponent(Common::String::format("room_%02d.bsvr", number)));
		Common::File file;
		if (!node.exists() || !file.open(node))
			return false;
		if (file.readUint32BE() != MKTAG('B', 'S', 'V', 'R') || file.readUint32LE() != 1)
			return false;
		int32 header[9]; // game w, h, cols, rows, tex w, h, has back, back w, h
		for (int i = 0; i < 9; i++)
			header[i] = file.readSint32LE();
		const int cols = header[2], rows = header[3];
		if (cols < 2 || rows < 2 || cols > 4096 || rows > 4096 || header[4] <= 0 || header[5] <= 0 ||
		        header[4] > 16384 || header[5] > 16384 || header[7] < 0 || header[8] < 0 ||
		        header[7] > 16384 || header[8] > 16384) {
			warning("VR: bad header in %s", node.getName().c_str());
			return false;
		}
		if (!readLayer(file, front, header[4], header[5], cols, rows))
			return false;
		if (header[6] && !readLayer(file, back, header[7], header[8], cols, rows))
			return false;
		return true;
	}

	void clearScene() {
		hasScene = false;
		Bsvr::coverage().room = -1;
		for (uint i = 0; i < elements.size(); i++)
			glDeleteTextures(1, &elements[i].texture);
		elements.clear();
		if (sceneForeground) {
			glDeleteTextures(1, &sceneForeground);
			sceneForeground = 0;
		}
		front.bx = front.by = front.bw = front.bh = 0;
		front.depths.clear();
		back.depths.clear();
	}

	/** Marks in Bsvr::coverage() the room pixels where a cut-out with this box is opaque. */
	void paintCoverage(const byte *rgba, int width, int height, const float *box) {
		Bsvr::Coverage &c = Bsvr::coverage();
		const float bw = box[2] - box[0], bh = box[3] - box[1];
		if (bw <= 0 || bh <= 0)
			return;
		const int xa = MAX(0, (int)floorf(box[0])), xb = MIN(c.width, (int)ceilf(box[2]));
		const int ya = MAX(0, (int)floorf(box[1])), yb = MIN(c.height, (int)ceilf(box[3]));
		for (int y = ya; y < yb; y++) {
			for (int x = xa; x < xb; x++) {
				// Any opaque pixel of the texture under this room pixel counts
				const int i0 = CLIP<int>((int)((x - box[0]) / bw * width), 0, width - 1);
				const int i1 = CLIP<int>((int)((x + 1 - box[0]) / bw * width), i0 + 1, width);
				const int j0 = CLIP<int>((int)((y - box[1]) / bh * height), 0, height - 1);
				const int j1 = CLIP<int>((int)((y + 1 - box[1]) / bh * height), j0 + 1, height);
				bool opaque = false;
				for (int j = j0; j < j1 && !opaque; j++)
					for (int i = i0; i < i1; i++)
						if (rgba[(j * width + i) * 4 + 3] > 127) {
							opaque = true;
							break;
						}
				if (opaque)
					c.opaque[y * c.width + x] = 1;
			}
		}
	}

	/** Reads a texture block of a .bses and uploads it into `texture`. */
	bool readTexture(Common::File &file, GLuint &texture, AlphaMask *mask = nullptr, const float *box = nullptr) {
		const int32 width = file.readSint32LE(), height = file.readSint32LE();
		const uint32 packedSize = file.readUint32LE();
		if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || packedSize == 0 ||
		        (int64)packedSize > file.size() - file.pos())
			return false;
		Common::Array<byte> packed(packedSize), pixels;
		unsigned long length = (unsigned long)width * height * 4;
		pixels.resize(length);
		if (file.read(packed.data(), packedSize) != packedSize ||
		        !Common::inflateZlib(pixels.data(), &length, packed.data(), packedSize) ||
		        length != (unsigned long)width * height * 4)
			return false;
		upload(texture, pixels.data(), width, height);
		if (mask)
			mask->build(pixels.data(), width, height);
		if (box)
			paintCoverage(pixels.data(), width, height, box);
		return true;
	}

	/** Reads <bsvr_assets>/room_NN.bses, see tools/vr/escena_pack.py. */
	bool loadScene(int number) {
		const Common::FSNode node(ConfMan.getPath("bsvr_assets").appendComponent(Common::String::format("room_%02d.bses", number)));
		Common::File file;
		if (!node.exists() || !file.open(node))
			return false;
		if (file.readUint32BE() != MKTAG('B', 'S', 'E', 'S') || file.readUint32LE() != 1)
			return false;
		const float x0 = file.readFloatLE(), y0 = file.readFloatLE(), x1 = file.readFloatLE(), y1 = file.readFloatLE();
		fgParallax = file.readFloatLE();
		const int32 cols = file.readSint32LE(), rows = file.readSint32LE();
		const int32 count = file.readSint32LE(), hasForeground = file.readSint32LE();
		if (cols < 2 || rows < 2 || cols > 4096 || rows > 4096 || count < 0 || count > 256 || x1 <= x0 || y1 <= y0) {
			warning("VR: bad header in %s", node.getName().c_str());
			return false;
		}
		front.bx = x0;
		front.by = y0;
		front.bw = x1 - x0;
		front.bh = y1 - y0;
		front.cols = cols;
		front.rows = rows;
		if (!readTexture(file, front.texture))
			return false;
		front.depths.resize(cols * rows);
		for (uint i = 0; i < front.depths.size(); i++)
			front.depths[i] = file.readUint16LE() / 65535.0f;
		if (file.eos() || file.err())
			return false;
		elements.resize(count);
		Bsvr::Coverage &cover = Bsvr::coverage();
		cover.room = -1;
		cover.width = 2048;
		cover.height = 1024;
		cover.opaque.clear();
		cover.opaque.resize(cover.width * cover.height);
		for (int i = 0; i < count; i++) {
			Element &e = elements[i];
			e.strips = file.readSint32LE();
			if (e.strips < 1 || e.strips > 256)
				return false;
			e.x0 = file.readFloatLE();
			e.y0 = file.readFloatLE();
			e.x1 = file.readFloatLE();
			e.y1 = file.readFloatLE();
			e.depths.resize(e.strips + 1);
			for (int k = 0; k <= e.strips; k++)
				e.depths[k] = file.readFloatLE();
			const float box[4] = {e.x0, e.y0, e.x1, e.y1};
			if (file.eos() || !readTexture(file, e.texture, &e.mask, box))
				return false;
		}
		cover.room = number;
		if (hasForeground) {
			for (int i = 0; i < 4; i++)
				fgBox[i] = file.readFloatLE();
			file.readFloatLE(); // depth: always the nearest
			if (!readTexture(file, sceneForeground))
				return false;
		}
		hasScene = true;
		return true;
	}

	/** Positions of the cut-outs and the foreground, built centred like the mesh. */
	void buildScene() {
		Stage s = stage;
		s.scrollX = (roomWidth - kWindowWidth) / 2;
		s.scrollY = (roomHeight - kWindowDepth) / 2;
		for (uint k = 0; k < elements.size(); k++) {
			Element &e = elements[k];
			e.vertices.resize(2 * (e.strips + 1));
			for (int i = 0; i <= e.strips; i++) {
				const float u = (float)i / e.strips, x = e.x0 + (e.x1 - e.x0) * u;
				const Vec3 top = roomPoint(s, x, e.y0, e.depths[i]), bottom = roomPoint(s, x, e.y1, e.depths[i]);
				const Vertex a = {top.x, top.y, top.z, u, 0}, b = {bottom.x, bottom.y, bottom.z, u, 1};
				e.vertices[i] = a;
				e.vertices[e.strips + 1 + i] = b;
			}
		}
		const float px[4] = {fgBox[0], fgBox[2], fgBox[2], fgBox[0]}, py[4] = {fgBox[1], fgBox[1], fgBox[3], fgBox[3]};
		const float us[4] = {0, 1, 1, 0}, vs[4] = {0, 0, 1, 1};
		for (int i = 0; i < 4; i++) {
			const Vec3 p = roomPoint(s, px[i], py[i], 1);
			const Vertex v = {p.x, p.y, p.z, us[i], vs[i]};
			fgVertices[i] = v;
		}
	}

	void drawElement(const Element &e) {
		if (!e.texture)
			return;
		glBindTexture(GL_TEXTURE_2D, e.texture);
		glBegin(GL_TRIANGLE_STRIP);
		for (int i = 0; i <= e.strips; i++) {
			const Vertex &top = e.vertices[i], &bottom = e.vertices[e.strips + 1 + i];
			glTexCoord2f(top.u, top.v);
			glVertex3f(top.x, top.y, top.z);
			glTexCoord2f(bottom.u, bottom.v);
			glVertex3f(bottom.x, bottom.y, bottom.z);
		}
		glEnd();
	}

	/** The foreground of the scene: wider than the room and moving faster than it, like the game's parallax. */
	void drawSceneForeground() {
		if (!sceneForeground)
			return;
		const Vec3 offset = scrollOffset(stage);
		Stage centred = stage;
		centred.scrollX = (roomWidth - kWindowWidth) / 2;
		centred.scrollY = (roomHeight - kWindowDepth) / 2;
		const Vec3 built = scrollOffset(centred);
		const float shift = foregroundShift(stage, fgParallax);
		glPushMatrix();
		glTranslatef(offset.x - built.x + shift, offset.y - built.y, 0);
		glBindTexture(GL_TEXTURE_2D, sceneForeground);
		glBegin(GL_QUADS);
		for (int i = 0; i < 4; i++) {
			glTexCoord2f(fgVertices[i].u, fgVertices[i].v);
			glVertex3f(fgVertices[i].x, fgVertices[i].y, fgVertices[i].z);
		}
		glEnd();
		glPopMatrix();
	}

	bool readLayer(Common::File &file, Layer &layer, int width, int height, int cols, int rows) {
		Common::Array<byte> pixels;
		pixels.resize(width * height * 4);
		if (file.read(pixels.data(), pixels.size()) != pixels.size())
			return false;
		layer.cols = cols;
		layer.rows = rows;
		layer.depths.resize(cols * rows);
		for (uint i = 0; i < layer.depths.size(); i++)
			layer.depths[i] = file.readUint16LE() / 65535.0f;
		if (file.eos() || file.err())
			return false;
		upload(layer.texture, pixels.data(), width, height);
		return true;
	}

	void buildFlat() {
		front.cols = roomWidth / kCell + 1;
		front.rows = roomHeight / kCell + 1;
		front.depths.clear();
		front.depths.resize(front.cols * front.rows);
		for (uint i = 0; i < front.depths.size(); i++)
			front.depths[i] = 0.5f;
	}

	/** Mesh of a layer. visible: only keep triangles touching an opaque texel. */
	void buildMesh(Layer &layer, float maxJump) {
		const int cols = layer.cols, rows = layer.rows;
		layer.vertices.resize(cols * rows);
		if (layer.list) {
			glDeleteLists(layer.list, 1);
			layer.list = 0;
		}
		Stage s = stage;
		s.scrollX = (roomWidth - kWindowWidth) / 2; // built centred, scrolled when drawn
		s.scrollY = (roomHeight - kWindowDepth) / 2;
		for (int j = 0, k = 0; j < rows; j++) {
			for (int i = 0; i < cols; i++, k++) {
				const float u = (float)i / (cols - 1), v = (float)j / (rows - 1);
				const float w = layer.bw > 0 ? layer.bw : roomWidth, h = layer.bh > 0 ? layer.bh : roomHeight;
				const Vec3 p = roomPoint(s, layer.bx + u * w, layer.by + v * h, layer.depths[k]);
				Vertex vertex = {p.x, p.y, p.z, u, v};
				layer.vertices[k] = vertex;
			}
		}
		layer.index.clear();
		for (int j = 0; j < rows - 1; j++) {
			for (int i = 0; i < cols - 1; i++) {
				const uint32 a = j * cols + i, b = a + 1, c = a + cols, d = c + 1;
				addTriangle(layer, a, c, b, maxJump);
				addTriangle(layer, b, c, d, maxJump);
			}
		}
	}

	void addTriangle(Layer &layer, uint32 a, uint32 b, uint32 c, float maxJump) {
		const float lo = MIN(layer.depths[a], MIN(layer.depths[b], layer.depths[c]));
		const float hi = MAX(layer.depths[a], MAX(layer.depths[b], layer.depths[c]));
		if (hi - lo > maxJump)
			return;
		layer.index.push_back(a);
		layer.index.push_back(b);
		layer.index.push_back(c);
	}

	void drawMesh(Layer &layer) {
		if (layer.index.empty() || !layer.texture)
			return;
		glBindTexture(GL_TEXTURE_2D, layer.texture);
		// glDrawElements with client arrays draws nothing here (driver-dependent), so
		// the triangles are compiled once into a display list.
		if (!layer.list) {
			layer.list = glGenLists(1);
			glNewList(layer.list, GL_COMPILE);
			glBegin(GL_TRIANGLES);
			for (uint i = 0; i < layer.index.size(); i++) {
				const Vertex &v = layer.vertices[layer.index[i]];
				glTexCoord2f(v.u, v.v);
				glVertex3f(v.x, v.y, v.z);
			}
			glEnd();
			glEndList();
		}
		glCallList(layer.list);
	}

	/** Quad given as top left, top right, bottom right, bottom left. */
	void drawQuad(GLuint texture, const Vec3 *p) {
		glBindTexture(GL_TEXTURE_2D, texture);
		const float uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		glBegin(GL_QUADS);
		for (int i = 0; i < 4; i++) {
			glTexCoord2fv(uv[i]);
			glVertex3f(p[i].x, p[i].y, p[i].z);
		}
		glEnd();
	}

	void drawScreenRect(GLuint texture, float x, float y, float w, float h, float z) {
		const Vec3 p[4] = {screenPoint(stage, x, y, z), screenPoint(stage, x + w, y, z),
		                   screenPoint(stage, x + w, y + h, z), screenPoint(stage, x, y + h, z)};
		drawQuad(texture, p);
	}

	void drawSprite(const Bsvr::Sprite &sprite, GLuint texture) {
		const float x = sprite.x, y = sprite.y, w = sprite.width > 0 ? sprite.width : sprite.image.width,
		            h = sprite.height > 0 ? sprite.height : sprite.image.height;
		if (sprite.layer == Bsvr::kLayerFront) {
			drawScreenRect(texture, x - stage.scrollX, y - stage.scrollY + kMenuDepth, w, h,
			               distanceFor(1, stage.screen, stage.relief));
		} else if (sprite.layer == Bsvr::kLayerStand) {
			// Upright, at the depth of the ground under its base
			const float depth = front.depthAt(x + w / 2, y + h - 1);
			const Vec3 p[4] = {roomPoint(stage, x, y, depth), roomPoint(stage, x + w, y, depth),
			                   roomPoint(stage, x + w, y + h, depth), roomPoint(stage, x, y + h, depth)};
			drawQuad(texture, p);
		} else {
			// Draped over the background relief
			const int nx = MAX(1, (int)w / 8), ny = MAX(1, (int)h / 8);
			glBindTexture(GL_TEXTURE_2D, texture);
			for (int j = 0; j < ny; j++) {
				glBegin(GL_TRIANGLE_STRIP);
				for (int i = 0; i <= nx; i++) {
					for (int k = 0; k < 2; k++) {
						const float u = (float)i / nx, v = (float)(j + k) / ny;
						const float px = x + u * w, py = y + v * h;
						const Vec3 p = roomPoint(stage, px, py, front.depthAt(px, py));
						glTexCoord2f(u, v);
						glVertex3f(p.x, p.y, p.z);
					}
				}
				glEnd();
			}
		}
	}

	/** Hides what falls outside the 640x400 window, as seen from the nominal eye. */
	void clipToWindow(bool on) {
		const double kx = kWindowWidth * 0.5 * kPixel / stage.screen;
		const double ky = kWindowDepth * 0.5 * kPixel / stage.screen;
		// A scene reaches above the room: its extra height shows over the top of the window
		const double kTop = (kWindowDepth * 0.5 + (hasScene ? MAX(0.0f, -front.by) : 0.0f)) * kPixel / stage.screen;
		const double planes[4][4] = {{1, 0, -kx, 0}, {-1, 0, -kx, 0}, {0, 1, -ky, 0}, {0, -1, -kTop, 0}};
		for (int i = 0; i < 4; i++) {
			if (on) {
				glClipPlane(GL_CLIP_PLANE0 + i, planes[i]);
				glEnable(GL_CLIP_PLANE0 + i);
			} else {
				glDisable(GL_CLIP_PLANE0 + i);
			}
		}
	}
};

VrDiorama::VrDiorama() : _impl(new Impl()) {
	_impl->bindBuffer = (BindBufferProc)SDL_GL_GetProcAddress("glBindBuffer");
	_impl->useProgram = (UseProgramProc)SDL_GL_GetProcAddress("glUseProgram");
	_impl->activeTexture = (ActiveTextureProc)SDL_GL_GetProcAddress("glActiveTexture");
	_impl->clientActiveTexture = (ActiveTextureProc)SDL_GL_GetProcAddress("glClientActiveTexture");
	_impl->bindVertexArray = (BindVertexArrayProc)SDL_GL_GetProcAddress("glBindVertexArray");
	if (ConfMan.hasKey("bsvr_screen_cm"))
		_impl->stage.screen = CLIP(ConfMan.getInt("bsvr_screen_cm"), 50, 1000) / 100.0f;
	if (ConfMan.hasKey("bsvr_relief"))
		_impl->stage.relief = CLIP(ConfMan.getInt("bsvr_relief"), 0, 100) / 100.0f;
}

VrDiorama::~VrDiorama() {
	// The textures die with the OpenGL context, which outlives this object
	const GLuint textures[] = {_impl->front.texture, _impl->back.texture, _impl->foreground,
	                           _impl->menuTop, _impl->menuBottom, _impl->cursor};
	glDeleteTextures(ARRAYSIZE(textures), textures);
	if (_impl->front.list)
		glDeleteLists(_impl->front.list, 1);
	if (_impl->back.list)
		glDeleteLists(_impl->back.list, 1);
	if (!_impl->sprites.empty())
		glDeleteTextures(_impl->sprites.size(), _impl->sprites.data());
	_impl->clearScene();
	delete _impl;
}

void VrDiorama::update(const Bsvr::Scene &scene) {
	Impl &d = *_impl;
	d.stage.roomWidth = scene.roomWidth;
	d.stage.roomHeight = scene.roomHeight;
	d.stage.scrollX = scene.scrollX;
	d.stage.scrollY = scene.scrollY;
	if (scene.serial == d.serial)
		return;
	d.serial = scene.serial;
	d.pushState();

	if (scene.room != d.room || scene.roomWidth != d.roomWidth || scene.roomHeight != d.roomHeight) {
		d.room = scene.room;
		d.roomWidth = scene.roomWidth;
		d.roomHeight = scene.roomHeight;
		d.back.index.clear();
		d.back.depths.clear();
		d.replaced = d.load(scene.room);
		debug(1, "VR: room %d (%dx%d) assets %s", scene.room, scene.roomWidth, scene.roomHeight, d.replaced ? "found" : "missing");
		if (!d.replaced) {
			d.buildFlat();
			d.backgroundSerial = 0;
		}
		const bool hasBack = d.replaced && !d.back.depths.empty();
		d.buildMesh(d.front, hasBack ? kMaxJump : 2.0f);
		if (hasBack)
			d.buildMesh(d.back, kMaxJump);
		if (d.hasScene)
			d.buildScene();
	}
	if (!d.replaced && scene.background.width && scene.backgroundSerial != d.backgroundSerial) {
		d.backgroundSerial = scene.backgroundSerial;
		upload(d.front.texture, scene.background.rgba.data(), scene.background.width, scene.background.height);
	}

	if (scene.foreground.width)
		upload(d.foreground, scene.foreground.rgba.data(), scene.foreground.width, scene.foreground.height);
	if (scene.menuTop.width)
		upload(d.menuTop, scene.menuTop.rgba.data(), scene.menuTop.width, scene.menuTop.height);
	if (scene.menuBottom.width)
		upload(d.menuBottom, scene.menuBottom.rgba.data(), scene.menuBottom.width, scene.menuBottom.height);
	if (scene.cursor.width)
		upload(d.cursor, scene.cursor.rgba.data(), scene.cursor.width, scene.cursor.height);
	while (d.sprites.size() < scene.sprites.size())
		d.sprites.push_back(0);
	for (uint i = 0; i < scene.sprites.size(); i++)
		upload(d.sprites[i], scene.sprites[i].image.rgba.data(),
		       scene.sprites[i].image.width, scene.sprites[i].image.height);

	d.popState();
}

void VrDiorama::draw(const Bsvr::Scene &scene, int width, int height, const float *projection,
                     const float *view, const float *pointer, const Vec3 *ray) {
	Impl &d = *_impl;
	d.pushState();

	glViewport(0, 0, width, height);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_LIGHTING);
	glDisable(kFramebufferSrgb);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glDepthMask(GL_TRUE);
	glClearColor(0, 0, 0, 1);
	glClearDepth(1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	glMatrixMode(GL_PROJECTION);
	glLoadMatrixf(projection);
	glMatrixMode(GL_MODELVIEW);
	glLoadMatrixf(view);

	glEnable(GL_TEXTURE_2D);
	glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glEnable(GL_ALPHA_TEST);
	glAlphaFunc(GL_GREATER, 0.5f);
	glDisable(GL_BLEND);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	d.clipToWindow(true);

	const float light = d.replaced ? scene.brightness : 1.0f;
	glColor3f(light, light, light);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glPushMatrix();
	const Vec3 offset = scrollOffset(d.stage);
	Stage centred = d.stage;
	centred.scrollX = (d.roomWidth - kWindowWidth) / 2;
	centred.scrollY = (d.roomHeight - kWindowDepth) / 2;
	const Vec3 built = scrollOffset(centred);
	glTranslatef(offset.x - built.x, offset.y - built.y, 0);
	d.drawMesh(d.front);
	d.drawMesh(d.back);
	// Cut-outs of the scene, far to near, over the mesh and under the game's sprites
	glDisable(GL_DEPTH_TEST);
	for (uint i = 0; i < d.elements.size(); i++)
		d.drawElement(d.elements[i]);
	glPopMatrix();

	// Sprites are already masked by the game, so they keep its painting order
	glDisable(GL_DEPTH_TEST);
	glColor3f(1, 1, 1);
	bool foregroundDrawn = false;
	for (uint i = 0; i <= scene.sprites.size(); i++) {
		const bool isFront = i == scene.sprites.size() || scene.sprites[i].layer == Bsvr::kLayerFront;
		if (isFront && !foregroundDrawn) {
			if (d.hasScene) {
				d.clipToWindow(false); // the wall leaves the window on both sides
				d.drawSceneForeground();
				d.clipToWindow(true);
			} else if (scene.foreground.width)
				d.drawScreenRect(d.foreground, 0, kMenuDepth,
				                 scene.foregroundWidth > 0 ? scene.foregroundWidth : scene.foreground.width,
				                 scene.foregroundHeight > 0 ? scene.foregroundHeight : scene.foreground.height,
				                 distanceFor(0.9f, d.stage.screen, d.stage.relief));
			foregroundDrawn = true;
		}
		if (i < scene.sprites.size() && i < d.sprites.size())
			d.drawSprite(scene.sprites[i], d.sprites[i]);
	}
	d.clipToWindow(false);

	if (scene.menuTop.width)
		d.drawScreenRect(d.menuTop, 0, 0, kWindowWidth, kMenuDepth, d.stage.screen);
	if (scene.menuBottom.width)
		d.drawScreenRect(d.menuBottom, 0, kScreenDepth - kMenuDepth, kWindowWidth, kMenuDepth, d.stage.screen);

	// Pointer, always on top: the game's cursor placed where the eye sees what it
	// points at (the ray's end; without a ray, the relief under the game's mouse).
	// A scrolled room has slid away from the screen position of its pixels.
	if (pointer) {
		const float z = distanceFor(1, d.stage.screen, d.stage.relief) * 0.98f;
		float cx = pointer[0], cy = pointer[1];
		if (ray) {
			projectToScreen(d.stage, ray[1], cx, cy);
		} else if (cy >= kMenuDepth && cy < kScreenDepth - kMenuDepth) {
			const float px = cx + d.stage.scrollX, py = cy - kMenuDepth + d.stage.scrollY;
			projectToScreen(d.stage, roomPoint(d.stage, px, py, d.front.depthAt(px, py)), cx, cy);
		}
		if (scene.cursor.width) {
			d.drawScreenRect(d.cursor, cx - scene.cursorHotX, cy - scene.cursorHotY,
			                 scene.cursor.width, scene.cursor.height, z);
		} else {
			glDisable(GL_TEXTURE_2D);
			d.drawScreenRect(0, cx - 2, cy - 2, 4, 4, z);
			glEnable(GL_TEXTURE_2D);
		}
	}
	if (ray) {
		glDisable(GL_TEXTURE_2D);
		glColor3f(0.9f, 0.8f, 0.3f);
		glLineWidth(2);
		glBegin(GL_LINES);
		glVertex3f(ray[0].x, ray[0].y, ray[0].z);
		glVertex3f(ray[1].x, ray[1].y, ray[1].z);
		glEnd();
	}

	d.popState();
}

bool VrDiorama::pick(const Bsvr::Scene &scene, const Vec3 &origin, const Vec3 &dir,
                     float &wx, float &wy, Vec3 &hit) const {
	const Impl &d = *_impl;
	if (!hitScreenPlane(d.stage, origin, dir, wx, wy))
		return false;
	hit = screenPoint(d.stage, wx, wy, d.stage.screen);

	// Inside the room window, what is drawn on top where the ray goes: a sprite
	// standing in the room, else a cut-out of the scene, else the relief
	if (wy >= kMenuDepth && wy < kScreenDepth - kMenuDepth && wx >= 0 && wx < kWindowWidth) {
		const Vec3 offset = scrollOffset(d.stage);
		Stage centred = d.stage;
		centred.scrollX = (d.roomWidth - kWindowWidth) / 2;
		centred.scrollY = (d.roomHeight - kWindowDepth) / 2;
		const Vec3 built = scrollOffset(centred);
		const Vec3 shift = {offset.x - built.x, offset.y - built.y, 0};
		const Vec3 local = origin - shift; // the cut-outs and the relief are built centred
		float u = 0, v = 0, px = 0, py = 0, t = -1;

		for (int i = (int)scene.sprites.size() - 1; i >= 0 && t < 0; i--) {
			const Bsvr::Sprite &sprite = scene.sprites[i];
			if (sprite.layer != Bsvr::kLayerStand)
				continue;
			const float w = sprite.width > 0 ? sprite.width : sprite.image.width,
			            h = sprite.height > 0 ? sprite.height : sprite.image.height;
			const float depth = d.front.depthAt(sprite.x + w / 2, sprite.y + h - 1);
			t = hitBand(origin, dir, roomPoint(d.stage, sprite.x, sprite.y, depth), roomPoint(d.stage, sprite.x, sprite.y + h, depth),
			            roomPoint(d.stage, sprite.x + w, sprite.y, depth), roomPoint(d.stage, sprite.x + w, sprite.y + h, depth), u, v);
			if (t > 0 && opaqueAt(sprite.image, u, v)) {
				px = sprite.x + u * w;
				py = sprite.y + v * h;
			} else {
				t = -1;
			}
		}
		for (int k = (int)d.elements.size() - 1; k >= 0 && t < 0; k--) {
			const Element &e = d.elements[k];
			for (int i = 0; i < e.strips && t < 0; i++) {
				const Vertex &a = e.vertices[i], &b = e.vertices[e.strips + 1 + i];
				const Vertex &c = e.vertices[i + 1], &f = e.vertices[e.strips + 2 + i];
				const Vec3 top1 = {a.x, a.y, a.z}, bottom1 = {b.x, b.y, b.z}, top2 = {c.x, c.y, c.z}, bottom2 = {f.x, f.y, f.z};
				t = hitBand(local, dir, top1, bottom1, top2, bottom2, u, v);
				u = (i + u) / e.strips;
				if (t > 0 && e.mask.at(u, v)) {
					px = e.x0 + (e.x1 - e.x0) * u;
					py = e.y0 + (e.y1 - e.y0) * v;
				} else {
					t = -1;
				}
			}
		}
		if (t > 0) {
			hit = origin + dir * t;
			wx = px - d.stage.scrollX;
			wy = py - d.stage.scrollY + kMenuDepth;
		}

		float best = -1;
		const Layer &layer = d.front;
		for (uint i = 0; t < 0 && i + 2 < layer.index.size(); i += 3) {
			const Vertex &a = layer.vertices[layer.index[i]];
			const Vertex &b = layer.vertices[layer.index[i + 1]];
			const Vertex &c = layer.vertices[layer.index[i + 2]];
			const Vec3 pa = {a.x, a.y, a.z}, pb = {b.x, b.y, b.z}, pc = {c.x, c.y, c.z};
			const float along = intersect(local, dir, pa, pb, pc);
			if (along > 0 && (best < 0 || along < best))
				best = along;
		}
		if (best > 0) {
			hit = origin + dir * best;
			toScreen(d.stage, hit, wx, wy);
		}
	}

	wx = CLIP(wx, 0.0f, kWindowWidth - 1.0f);
	wy = CLIP(wy, 0.0f, kScreenDepth - 1.0f);
	return true;
}

void VrDiorama::preview(int width, int height) {
	const Bsvr::Scene *scene = Bsvr::current(g_system->getMillis(), 500);
	if (!scene || width <= 0 || height <= 0)
		return;
	update(*scene);

	const float eyeX = ConfMan.hasKey("bsvr_preview_x_cm") ? ConfMan.getInt("bsvr_preview_x_cm") / 100.0f : 0;
	const float eyeY = ConfMan.hasKey("bsvr_preview_y_cm") ? ConfMan.getInt("bsvr_preview_y_cm") / 100.0f : 0;
	// Frames the 640x480 screen plane vertically
	const float tanY = kScreenDepth * 0.5f * kPixel / _impl->stage.screen * 1.05f;
	const float tanX = tanY * width / height;
	const float zNear = 0.05f, zFar = 100.0f;
	const float projection[16] = {1 / tanX, 0, 0, 0,  0, 1 / tanY, 0, 0,
	                              0, 0, -(zFar + zNear) / (zFar - zNear), -1,
	                              0, 0, -2 * zFar * zNear / (zFar - zNear), 0};
	const float view[16] = {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  -eyeX, -eyeY, 0, 1};
	const Common::Point mouse = g_system->getEventManager()->getMousePos();
	const float pointer[2] = {(float)mouse.x, (float)mouse.y};
	draw(*scene, width, height, projection, view, pointer, nullptr);

	if (!ConfMan.hasKey("bsvr_preview_shot") || ++_impl->previewFrames % 60)
		return;
	Graphics::Surface surface;
	surface.create(width, height, Graphics::PixelFormat::createFormatRGBA32());
	glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glPixelStorei(GL_PACK_ROW_LENGTH, 0);
	glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, surface.getPixels());
	glPopClientAttrib();
	surface.flipVertical(Common::Rect(width, height));
	Common::DumpFile file;
	if (file.open(ConfMan.getPath("bsvr_preview_shot")))
		Image::writePNG(file, surface);
	surface.free();
}

#endif // WIN32 && _MSC_VER
