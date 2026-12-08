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
#include "backends/graphics/openglsdl/vropenxr.h"

// The loader is only linked for MSVC, see the pragma below
#if defined(WIN32) && defined(_MSC_VER) && defined(__has_include)
#if __has_include(<openxr/openxr.h>)
#define BSVR_OPENXR
#endif
#endif

#ifdef BSVR_OPENXR

#include <windows.h>
#include <GL/gl.h>
#include <unknwn.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "backends/platform/sdl/sdl-sys.h"
#include "common/array.h"
#include "common/textconsole.h"

#ifdef _DEBUG
#pragma comment(lib, "openxr_loaderd.lib")
#else
#pragma comment(lib, "openxr_loader.lib")
#endif

namespace {

// OpenGL 3.0 tokens missing from the Windows GL 1.1 header
const GLenum kReadFramebuffer = 0x8CA8;
const GLenum kDrawFramebuffer = 0x8CA9;
const GLenum kReadFramebufferBinding = 0x8CAA;
const GLenum kDrawFramebufferBinding = 0x8CA6;
const GLenum kColorAttachment0 = 0x8CE0;
const GLenum kFramebufferSrgb = 0x8DB9;
const int64_t kSrgb8Alpha8 = 0x8C43;

typedef void (APIENTRY *GenFramebuffersProc)(GLsizei, GLuint *);
typedef void (APIENTRY *DeleteFramebuffersProc)(GLsizei, const GLuint *);
typedef void (APIENTRY *BindFramebufferProc)(GLenum, GLuint);
typedef void (APIENTRY *FramebufferTexture2DProc)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void (APIENTRY *BlitFramebufferProc)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);

const float kPanelWidth = 1.6f;    // metres
const float kPanelDistance = 1.8f; // metres

} // End of anonymous namespace

struct VrOpenXR::Impl {
	XrInstance instance = XR_NULL_HANDLE;
	XrSession session = XR_NULL_HANDLE;
	XrSpace space = XR_NULL_HANDLE;
	XrSwapchain swapchain = XR_NULL_HANDLE;
	Common::Array<XrSwapchainImageOpenGLKHR> images;
	int width = 0, height = 0;
	bool running = false;
	bool hasImage = false;
	GLuint fbo = 0;

	GenFramebuffersProc genFramebuffers = nullptr;
	DeleteFramebuffersProc deleteFramebuffers = nullptr;
	BindFramebufferProc bindFramebuffer = nullptr;
	FramebufferTexture2DProc framebufferTexture2D = nullptr;
	BlitFramebufferProc blitFramebuffer = nullptr;

	bool check(XrResult result, const char *what) const {
		if (XR_SUCCEEDED(result))
			return true;
		warning("OpenXR: %s failed (%d)", what, (int)result);
		return false;
	}

	bool init() {
		genFramebuffers = (GenFramebuffersProc)SDL_GL_GetProcAddress("glGenFramebuffers");
		deleteFramebuffers = (DeleteFramebuffersProc)SDL_GL_GetProcAddress("glDeleteFramebuffers");
		bindFramebuffer = (BindFramebufferProc)SDL_GL_GetProcAddress("glBindFramebuffer");
		framebufferTexture2D = (FramebufferTexture2DProc)SDL_GL_GetProcAddress("glFramebufferTexture2D");
		blitFramebuffer = (BlitFramebufferProc)SDL_GL_GetProcAddress("glBlitFramebuffer");
		if (!genFramebuffers || !deleteFramebuffers || !bindFramebuffer || !framebufferTexture2D || !blitFramebuffer) {
			warning("OpenXR: OpenGL framebuffer functions not available");
			return false;
		}

		const char *extension = XR_KHR_OPENGL_ENABLE_EXTENSION_NAME;
		XrInstanceCreateInfo instanceInfo = {XR_TYPE_INSTANCE_CREATE_INFO};
		strcpy(instanceInfo.applicationInfo.applicationName, "ScummVM");
		// 1.0 so that runtimes without OpenXR 1.1 accept the instance
		instanceInfo.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
		instanceInfo.enabledExtensionCount = 1;
		instanceInfo.enabledExtensionNames = &extension;
		if (!check(xrCreateInstance(&instanceInfo, &instance), "xrCreateInstance"))
			return false;

		XrSystemGetInfo systemInfo = {XR_TYPE_SYSTEM_GET_INFO};
		systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
		XrSystemId system;
		if (!check(xrGetSystem(instance, &systemInfo, &system), "xrGetSystem"))
			return false;

		// The specification requires this query before creating the session
		PFN_xrGetOpenGLGraphicsRequirementsKHR getRequirements = nullptr;
		xrGetInstanceProcAddr(instance, "xrGetOpenGLGraphicsRequirementsKHR", (PFN_xrVoidFunction *)&getRequirements);
		XrGraphicsRequirementsOpenGLKHR requirements = {XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
		if (!getRequirements || !check(getRequirements(instance, system, &requirements), "xrGetOpenGLGraphicsRequirementsKHR"))
			return false;

		XrGraphicsBindingOpenGLWin32KHR binding = {XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR};
		binding.hDC = wglGetCurrentDC();
		binding.hGLRC = wglGetCurrentContext();
		XrSessionCreateInfo sessionInfo = {XR_TYPE_SESSION_CREATE_INFO};
		sessionInfo.next = &binding;
		sessionInfo.systemId = system;
		if (!check(xrCreateSession(instance, &sessionInfo, &session), "xrCreateSession"))
			return false;

		XrReferenceSpaceCreateInfo spaceInfo = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
		spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
		if (!check(xrCreateReferenceSpace(session, &spaceInfo, &space), "xrCreateReferenceSpace"))
			return false;

		genFramebuffers(1, &fbo);
		return true;
	}

	void deinit() {
		if (fbo)
			deleteFramebuffers(1, &fbo);
		// Destroying the instance destroys its session, space and swapchain
		if (instance != XR_NULL_HANDLE)
			xrDestroyInstance(instance);
		fbo = 0;
		instance = XR_NULL_HANDLE;
		session = XR_NULL_HANDLE;
		space = XR_NULL_HANDLE;
		swapchain = XR_NULL_HANDLE;
		running = hasImage = false;
	}

	bool createSwapchain(int w, int h) {
		if (swapchain != XR_NULL_HANDLE)
			xrDestroySwapchain(swapchain);
		swapchain = XR_NULL_HANDLE;
		hasImage = false;
		width = w;
		height = h;

		uint32_t count = 0;
		xrEnumerateSwapchainFormats(session, 0, &count, nullptr);
		if (!count)
			return false;
		Common::Array<int64_t> formats(count);
		xrEnumerateSwapchainFormats(session, count, &count, formats.data());

		// The window already holds sRGB encoded colours
		int64_t format = formats[0];
		for (uint i = 0; i < formats.size(); i++) {
			if (formats[i] == kSrgb8Alpha8)
				format = kSrgb8Alpha8;
		}

		XrSwapchainCreateInfo info = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
		info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
		info.format = format;
		info.sampleCount = 1;
		info.width = w;
		info.height = h;
		info.faceCount = 1;
		info.arraySize = 1;
		info.mipCount = 1;
		if (!check(xrCreateSwapchain(session, &info, &swapchain), "xrCreateSwapchain"))
			return false;

		xrEnumerateSwapchainImages(swapchain, 0, &count, nullptr);
		XrSwapchainImageOpenGLKHR empty = {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR};
		images.clear();
		for (uint i = 0; i < count; i++)
			images.push_back(empty);
		if (check(xrEnumerateSwapchainImages(swapchain, count, &count,
				(XrSwapchainImageBaseHeader *)images.data()), "xrEnumerateSwapchainImages"))
			return true;
		xrDestroySwapchain(swapchain);
		swapchain = XR_NULL_HANDLE;
		return false;
	}

	void capture(int w, int h) {
		if (!running || w <= 0 || h <= 0)
			return;
		if ((swapchain == XR_NULL_HANDLE || w != width || h != height) && !createSwapchain(w, h))
			return;

		uint32_t index = 0;
		XrSwapchainImageAcquireInfo acquireInfo = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		if (!check(xrAcquireSwapchainImage(swapchain, &acquireInfo, &index), "xrAcquireSwapchainImage"))
			return;
		XrSwapchainImageWaitInfo waitInfo = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
		waitInfo.timeout = XR_INFINITE_DURATION;
		if (!check(xrWaitSwapchainImage(swapchain, &waitInfo), "xrWaitSwapchainImage"))
			return;

		GLint oldRead = 0, oldDraw = 0;
		glGetIntegerv(kReadFramebufferBinding, &oldRead);
		glGetIntegerv(kDrawFramebufferBinding, &oldDraw);
		const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
		const GLboolean srgb = glIsEnabled(kFramebufferSrgb);
		glDisable(GL_SCISSOR_TEST);
		glDisable(kFramebufferSrgb);

		bindFramebuffer(kReadFramebuffer, 0);
		bindFramebuffer(kDrawFramebuffer, fbo);
		framebufferTexture2D(kDrawFramebuffer, kColorAttachment0, GL_TEXTURE_2D, images[index].image, 0);
		blitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);

		bindFramebuffer(kReadFramebuffer, oldRead);
		bindFramebuffer(kDrawFramebuffer, oldDraw);
		if (scissor)
			glEnable(GL_SCISSOR_TEST);
		if (srgb)
			glEnable(kFramebufferSrgb);

		XrSwapchainImageReleaseInfo releaseInfo = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		hasImage = check(xrReleaseSwapchainImage(swapchain, &releaseInfo), "xrReleaseSwapchainImage");
	}

	bool pollEvents() {
		bool started = false;
		XrEventDataBuffer event = {XR_TYPE_EVENT_DATA_BUFFER};
		while (instance != XR_NULL_HANDLE && xrPollEvent(instance, &event) == XR_SUCCESS) {
			if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
				deinit();
			} else if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
				const XrSessionState state = ((const XrEventDataSessionStateChanged *)&event)->state;
				if (state == XR_SESSION_STATE_READY) {
					XrSessionBeginInfo beginInfo = {XR_TYPE_SESSION_BEGIN_INFO};
					beginInfo.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
					running = started = check(xrBeginSession(session, &beginInfo), "xrBeginSession");
				} else if (state == XR_SESSION_STATE_STOPPING) {
					xrEndSession(session);
					running = false;
				} else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
					deinit();
				}
			}
			event = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		return started;
	}

	void submitFrame() {
		XrFrameState frameState = {XR_TYPE_FRAME_STATE};
		XrFrameWaitInfo waitInfo = {XR_TYPE_FRAME_WAIT_INFO};
		if (!check(xrWaitFrame(session, &waitInfo, &frameState), "xrWaitFrame"))
			return;
		XrFrameBeginInfo beginInfo = {XR_TYPE_FRAME_BEGIN_INFO};
		if (!check(xrBeginFrame(session, &beginInfo), "xrBeginFrame"))
			return;

		XrCompositionLayerQuad quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
		const XrCompositionLayerBaseHeader *layer = (const XrCompositionLayerBaseHeader *)&quad;
		const bool visible = hasImage && frameState.shouldRender;
		if (visible) {
			quad.space = space;
			quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
			quad.subImage.swapchain = swapchain;
			quad.subImage.imageRect.extent.width = width;
			quad.subImage.imageRect.extent.height = height;
			quad.pose.orientation.w = 1.0f;
			quad.pose.position.z = -kPanelDistance;
			quad.size.width = kPanelWidth;
			quad.size.height = kPanelWidth * height / width;
		}

		XrFrameEndInfo endInfo = {XR_TYPE_FRAME_END_INFO};
		endInfo.displayTime = frameState.predictedDisplayTime;
		endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		endInfo.layerCount = visible ? 1 : 0;
		endInfo.layers = &layer;
		check(xrEndFrame(session, &endInfo), "xrEndFrame");
	}
};

VrOpenXR::VrOpenXR() : _impl(new Impl()) {
	if (!_impl->init())
		_impl->deinit();
}

VrOpenXR::~VrOpenXR() {
	_impl->deinit();
	delete _impl;
}

void VrOpenXR::capture(int width, int height) {
	_impl->capture(width, height);
}

bool VrOpenXR::isRunning() const {
	return _impl->running;
}

bool VrOpenXR::tick() {
	const bool started = _impl->pollEvents();
	if (_impl->running)
		_impl->submitFrame();
	return started;
}

#else // BSVR_OPENXR

#include "common/textconsole.h"

struct VrOpenXR::Impl {};

VrOpenXR::VrOpenXR() : _impl(nullptr) {
	warning("This build has no OpenXR support");
}

VrOpenXR::~VrOpenXR() {}
void VrOpenXR::capture(int, int) {}
bool VrOpenXR::isRunning() const { return false; }
bool VrOpenXR::tick() { return false; }

#endif // BSVR_OPENXR
