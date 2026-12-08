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

#include "backends/graphics/openglsdl/vrdiorama.h"
#include "backends/platform/sdl/sdl-sys.h"
#include "common/array.h"
#include "common/bsvr.h"
#include "common/events.h"
#include "common/system.h"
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
const GLenum kRenderbuffer = 0x8D41;
const GLenum kDepthAttachment = 0x8D00;
const GLenum kDepthComponent24 = 0x81A6;
const GLenum kFramebuffer = 0x8D40;

typedef void (APIENTRY *GenFramebuffersProc)(GLsizei, GLuint *);
typedef void (APIENTRY *DeleteFramebuffersProc)(GLsizei, const GLuint *);
typedef void (APIENTRY *BindFramebufferProc)(GLenum, GLuint);
typedef void (APIENTRY *FramebufferTexture2DProc)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void (APIENTRY *BlitFramebufferProc)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
typedef void (APIENTRY *GenRenderbuffersProc)(GLsizei, GLuint *);
typedef void (APIENTRY *DeleteRenderbuffersProc)(GLsizei, const GLuint *);
typedef void (APIENTRY *BindRenderbufferProc)(GLenum, GLuint);
typedef void (APIENTRY *RenderbufferStorageProc)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (APIENTRY *FramebufferRenderbufferProc)(GLenum, GLenum, GLenum, GLuint);

const float kPanelWidth = 1.6f;    // metres
const float kPanelDistance = 1.8f; // metres

BsvrGeometry::Vec3 rotate(const XrQuaternionf &q, const BsvrGeometry::Vec3 &v) {
	const BsvrGeometry::Vec3 u = {q.x, q.y, q.z};
	const BsvrGeometry::Vec3 t = BsvrGeometry::cross(u, v) * 2.0f;
	return v + t * q.w + BsvrGeometry::cross(u, t);
}

/** OpenGL projection matrix for an asymmetric OpenXR field of view. */
void projectionFor(const XrFovf &fov, float *m) {
	const float l = tanf(fov.angleLeft), r = tanf(fov.angleRight);
	const float u = tanf(fov.angleUp), d = tanf(fov.angleDown);
	const float zNear = 0.05f, zFar = 100.0f;
	memset(m, 0, 16 * sizeof(float));
	m[0] = 2 / (r - l);
	m[5] = 2 / (u - d);
	m[8] = (r + l) / (r - l);
	m[9] = (u + d) / (u - d);
	m[10] = -(zFar + zNear) / (zFar - zNear);
	m[11] = -1;
	m[14] = -2 * zFar * zNear / (zFar - zNear);
}

/** OpenGL view matrix: the inverse of the eye pose. */
void viewFor(const XrPosef &pose, float *m) {
	const XrQuaternionf inverse = {-pose.orientation.x, -pose.orientation.y, -pose.orientation.z, pose.orientation.w};
	const BsvrGeometry::Vec3 x = {1, 0, 0}, y = {0, 1, 0}, z = {0, 0, 1};
	const BsvrGeometry::Vec3 columns[3] = {rotate(inverse, x), rotate(inverse, y), rotate(inverse, z)};
	const BsvrGeometry::Vec3 position = {-pose.position.x, -pose.position.y, -pose.position.z};
	const BsvrGeometry::Vec3 t = rotate(inverse, position);
	for (int i = 0; i < 3; i++) {
		m[i * 4] = columns[i].x;
		m[i * 4 + 1] = columns[i].y;
		m[i * 4 + 2] = columns[i].z;
		m[i * 4 + 3] = 0;
	}
	m[12] = t.x;
	m[13] = t.y;
	m[14] = t.z;
	m[15] = 1;
}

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

	struct Eye {
		XrSwapchain swapchain = XR_NULL_HANDLE;
		Common::Array<XrSwapchainImageOpenGLKHR> images;
		int width = 0, height = 0;
		GLuint depth = 0;
	};
	Eye eyes[2];
	VrDiorama *diorama = nullptr;

	XrActionSet actionSet = XR_NULL_HANDLE;
	XrAction aim = XR_NULL_HANDLE, trigger = XR_NULL_HANDLE, secondary = XR_NULL_HANDLE;
	XrAction back = XR_NULL_HANDLE, menu = XR_NULL_HANDLE;
	XrPath hands[2] = {XR_NULL_PATH, XR_NULL_PATH};
	XrSpace aimSpaces[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
	int hand = 1;
	bool leftDown = false, rightDown = false, backDown = false, menuDown = false;
	Common::Point mouse;
	int gameX = 0, gameY = 0, gameWidth = 0, gameHeight = 0;

	GenRenderbuffersProc genRenderbuffers = nullptr;
	DeleteRenderbuffersProc deleteRenderbuffers = nullptr;
	BindRenderbufferProc bindRenderbuffer = nullptr;
	RenderbufferStorageProc renderbufferStorage = nullptr;
	FramebufferRenderbufferProc framebufferRenderbuffer = nullptr;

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
		genRenderbuffers = (GenRenderbuffersProc)SDL_GL_GetProcAddress("glGenRenderbuffers");
		deleteRenderbuffers = (DeleteRenderbuffersProc)SDL_GL_GetProcAddress("glDeleteRenderbuffers");
		bindRenderbuffer = (BindRenderbufferProc)SDL_GL_GetProcAddress("glBindRenderbuffer");
		renderbufferStorage = (RenderbufferStorageProc)SDL_GL_GetProcAddress("glRenderbufferStorage");
		framebufferRenderbuffer = (FramebufferRenderbufferProc)SDL_GL_GetProcAddress("glFramebufferRenderbuffer");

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
		if (genRenderbuffers && deleteRenderbuffers && bindRenderbuffer && renderbufferStorage && framebufferRenderbuffer) {
			createEyes(system);
			diorama = new VrDiorama();
		}
		createActions();
		return true;
	}

	void createEyes(XrSystemId system) {
		uint32_t count = 0;
		XrViewConfigurationView views[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
		if (!check(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
				2, &count, views), "xrEnumerateViewConfigurationViews") || count != 2)
			return;
		for (int i = 0; i < 2; i++) {
			Eye &eye = eyes[i];
			eye.width = views[i].recommendedImageRectWidth;
			eye.height = views[i].recommendedImageRectHeight;
			if (!createColorSwapchain(eye.width, eye.height, eye.swapchain, eye.images))
				return;
			genRenderbuffers(1, &eye.depth);
			bindRenderbuffer(kRenderbuffer, eye.depth);
			renderbufferStorage(kRenderbuffer, kDepthComponent24, eye.width, eye.height);
			bindRenderbuffer(kRenderbuffer, 0);
		}
	}

	XrAction createAction(const char *name, XrActionType type) {
		XrActionCreateInfo info = {XR_TYPE_ACTION_CREATE_INFO};
		strcpy(info.actionName, name);
		strcpy(info.localizedActionName, name);
		info.actionType = type;
		info.countSubactionPaths = 2;
		info.subactionPaths = hands;
		XrAction action = XR_NULL_HANDLE;
		check(xrCreateAction(actionSet, &info, &action), "xrCreateAction");
		return action;
	}

	XrPath path(const char *name) {
		XrPath result = XR_NULL_PATH;
		xrStringToPath(instance, name, &result);
		return result;
	}

	void suggest(const char *profile, const Common::Array<XrActionSuggestedBinding> &bindings) {
		XrInteractionProfileSuggestedBinding info = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
		info.interactionProfile = path(profile);
		info.countSuggestedBindings = bindings.size();
		info.suggestedBindings = bindings.data();
		check(xrSuggestInteractionProfileBindings(instance, &info), "xrSuggestInteractionProfileBindings");
	}

	void bind(Common::Array<XrActionSuggestedBinding> &bindings, XrAction action, const char *name) {
		XrActionSuggestedBinding binding = {action, path(name)};
		bindings.push_back(binding);
	}

	void createActions() {
		XrActionSetCreateInfo setInfo = {XR_TYPE_ACTION_SET_CREATE_INFO};
		strcpy(setInfo.actionSetName, "game");
		strcpy(setInfo.localizedActionSetName, "Game");
		if (!check(xrCreateActionSet(instance, &setInfo, &actionSet), "xrCreateActionSet"))
			return;
		hands[0] = path("/user/hand/left");
		hands[1] = path("/user/hand/right");
		aim = createAction("aim", XR_ACTION_TYPE_POSE_INPUT);
		trigger = createAction("click", XR_ACTION_TYPE_BOOLEAN_INPUT);
		secondary = createAction("examine", XR_ACTION_TYPE_BOOLEAN_INPUT);
		back = createAction("skip", XR_ACTION_TYPE_BOOLEAN_INPUT);
		menu = createAction("menu", XR_ACTION_TYPE_BOOLEAN_INPUT);

		Common::Array<XrActionSuggestedBinding> touch;
		bind(touch, aim, "/user/hand/left/input/aim/pose");
		bind(touch, aim, "/user/hand/right/input/aim/pose");
		bind(touch, trigger, "/user/hand/left/input/trigger/value");
		bind(touch, trigger, "/user/hand/right/input/trigger/value");
		bind(touch, secondary, "/user/hand/left/input/x/click");
		bind(touch, secondary, "/user/hand/right/input/a/click");
		bind(touch, back, "/user/hand/left/input/y/click");
		bind(touch, back, "/user/hand/right/input/b/click");
		bind(touch, menu, "/user/hand/left/input/menu/click");
		suggest("/interaction_profiles/oculus/touch_controller", touch);

		Common::Array<XrActionSuggestedBinding> simple;
		bind(simple, aim, "/user/hand/left/input/aim/pose");
		bind(simple, aim, "/user/hand/right/input/aim/pose");
		bind(simple, trigger, "/user/hand/left/input/select/click");
		bind(simple, trigger, "/user/hand/right/input/select/click");
		bind(simple, menu, "/user/hand/left/input/menu/click");
		bind(simple, menu, "/user/hand/right/input/menu/click");
		suggest("/interaction_profiles/khr/simple_controller", simple);

		XrSessionActionSetsAttachInfo attach = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
		attach.countActionSets = 1;
		attach.actionSets = &actionSet;
		if (!check(xrAttachSessionActionSets(session, &attach), "xrAttachSessionActionSets"))
			return;
		for (int i = 0; i < 2; i++) {
			XrActionSpaceCreateInfo info = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
			info.action = aim;
			info.subactionPath = hands[i];
			info.poseInActionSpace.orientation.w = 1.0f;
			check(xrCreateActionSpace(session, &info, &aimSpaces[i]), "xrCreateActionSpace");
		}
	}

	bool isDown(XrAction action, int side) {
		XrActionStateGetInfo info = {XR_TYPE_ACTION_STATE_GET_INFO};
		info.action = action;
		info.subactionPath = hands[side];
		XrActionStateBoolean state = {XR_TYPE_ACTION_STATE_BOOLEAN};
		return XR_SUCCEEDED(xrGetActionStateBoolean(session, &info, &state)) && state.isActive && state.currentState;
	}

	void pushMouse(Common::EventType type) {
		Common::Event event;
		event.type = type;
		event.mouse = mouse;
		g_system->getEventManager()->pushEvent(event);
	}

	void pushKey(Common::KeyCode code, uint16 ascii) {
		Common::Event event;
		event.kbd = Common::KeyState(code, ascii);
		event.type = Common::EVENT_KEYDOWN;
		g_system->getEventManager()->pushEvent(event);
		event.type = Common::EVENT_KEYUP;
		g_system->getEventManager()->pushEvent(event);
	}

	/** Game position under a ray aimed at the flat panel. */
	bool pickPanel(const BsvrGeometry::Vec3 &origin, const BsvrGeometry::Vec3 &dir,
	               float &x, float &y, BsvrGeometry::Vec3 &hit) const {
		if (!hasImage || gameWidth <= 0 || gameHeight <= 0 || dir.z > -1e-6f)
			return false;
		const float t = (-kPanelDistance - origin.z) / dir.z;
		if (t <= 0)
			return false;
		hit = origin + dir * t;
		const float panelHeight = kPanelWidth * height / width;
		const float px = (hit.x / kPanelWidth + 0.5f) * width;
		const float py = (0.5f - hit.y / panelHeight) * height;
		const bool overlay = g_system->isOverlayVisible();
		const int w = overlay ? g_system->getOverlayWidth() : g_system->getWidth();
		const int h = overlay ? g_system->getOverlayHeight() : g_system->getHeight();
		x = CLIP((px - gameX) * w / gameWidth, 0.0f, w - 1.0f);
		y = CLIP((py - gameY) * h / gameHeight, 0.0f, h - 1.0f);
		return true;
	}

	/**
	 * Turns the controllers into mouse and keys.
	 * @return true if ray (origin, end) holds the pointer to draw.
	 */
	bool input(XrTime time, const Bsvr::Scene *scene, float *pointer, BsvrGeometry::Vec3 *ray) {
		if (actionSet == XR_NULL_HANDLE)
			return false;
		XrActiveActionSet active = {actionSet, XR_NULL_PATH};
		XrActionsSyncInfo sync = {XR_TYPE_ACTIONS_SYNC_INFO};
		sync.countActiveActionSets = 1;
		sync.activeActionSets = &active;
		if (xrSyncActions(session, &sync) != XR_SUCCESS)
			return false; // not focused

		for (int i = 0; i < 2; i++) {
			if (isDown(trigger, i) || isDown(secondary, i))
				hand = i;
		}
		XrSpaceLocation location = {XR_TYPE_SPACE_LOCATION};
		const XrSpaceLocationFlags valid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
		bool aimed = false;
		if (aimSpaces[hand] != XR_NULL_HANDLE &&
		        XR_SUCCEEDED(xrLocateSpace(aimSpaces[hand], space, time, &location)) &&
		        (location.locationFlags & valid) == valid) {
			const XrVector3f &p = location.pose.position;
			const BsvrGeometry::Vec3 origin = {p.x, p.y, p.z}, forward = {0, 0, -1};
			const BsvrGeometry::Vec3 dir = rotate(location.pose.orientation, forward);
			float x = 0, y = 0;
			BsvrGeometry::Vec3 hit = origin;
			aimed = scene ? diorama->pick(*scene, origin, dir, x, y, hit) : pickPanel(origin, dir, x, y, hit);
			if (aimed) {
				pointer[0] = x;
				pointer[1] = y;
				ray[0] = origin;
				ray[1] = hit;
				const Common::Point position((int16)x, (int16)y);
				if (position != mouse) {
					mouse = position;
					pushMouse(Common::EVENT_MOUSEMOVE);
				}
			}
		}

		const bool left = isDown(trigger, 0) || isDown(trigger, 1);
		if (left != leftDown) {
			leftDown = left;
			pushMouse(left ? Common::EVENT_LBUTTONDOWN : Common::EVENT_LBUTTONUP);
		}
		const bool right = isDown(secondary, 0) || isDown(secondary, 1);
		if (right != rightDown) {
			rightDown = right;
			pushMouse(right ? Common::EVENT_RBUTTONDOWN : Common::EVENT_RBUTTONUP);
		}
		const bool escape = isDown(back, 0) || isDown(back, 1);
		if (escape && !backDown)
			pushKey(Common::KEYCODE_ESCAPE, Common::ASCII_ESCAPE);
		backDown = escape;
		const bool options = isDown(menu, 0) || isDown(menu, 1);
		if (options && !menuDown)
			pushKey(Common::KEYCODE_F5, Common::ASCII_F5);
		menuDown = options;
		return aimed;
	}

	/** Renders both eyes and fills the projection views. */
	bool renderEyes(XrTime time, const Bsvr::Scene &scene, XrCompositionLayerProjectionView *layerViews,
	                const float *pointer, const BsvrGeometry::Vec3 *ray) {
		XrViewLocateInfo locate = {XR_TYPE_VIEW_LOCATE_INFO};
		locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
		locate.displayTime = time;
		locate.space = space;
		XrViewState state = {XR_TYPE_VIEW_STATE};
		XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
		uint32_t count = 0;
		if (!check(xrLocateViews(session, &locate, &state, 2, &count, views), "xrLocateViews") || count != 2)
			return false;
		if (!(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))
			return false;

		BsvrGeometry::Vec3 beam[2];
		if (ray) {
			// Only the first stretch of the ray, the cursor marks its end
			beam[0] = ray[0];
			beam[1] = ray[0] + (ray[1] - ray[0]) * 0.8f;
		}

		GLint oldRead = 0, oldDraw = 0;
		glGetIntegerv(kReadFramebufferBinding, &oldRead);
		glGetIntegerv(kDrawFramebufferBinding, &oldDraw);
		bool ok = true;
		for (int i = 0; i < 2 && ok; i++) {
			Eye &eye = eyes[i];
			uint32_t index = 0;
			if (!acquire(eye.swapchain, index)) {
				ok = false;
				break;
			}
			bindFramebuffer(kFramebuffer, fbo);
			framebufferTexture2D(kFramebuffer, kColorAttachment0, GL_TEXTURE_2D, eye.images[index].image, 0);
			framebufferRenderbuffer(kFramebuffer, kDepthAttachment, kRenderbuffer, eye.depth);
			float projection[16], view[16];
			projectionFor(views[i].fov, projection);
			viewFor(views[i].pose, view);
			diorama->draw(scene, eye.width, eye.height, projection, view, pointer, ray ? beam : nullptr);
			framebufferRenderbuffer(kFramebuffer, kDepthAttachment, kRenderbuffer, 0);
			ok = release(eye.swapchain);

			layerViews[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
			layerViews[i].pose = views[i].pose;
			layerViews[i].fov = views[i].fov;
			layerViews[i].subImage.swapchain = eye.swapchain;
			layerViews[i].subImage.imageRect.extent.width = eye.width;
			layerViews[i].subImage.imageRect.extent.height = eye.height;
		}
		bindFramebuffer(kReadFramebuffer, oldRead);
		bindFramebuffer(kDrawFramebuffer, oldDraw);
		return ok;
	}

	bool acquire(XrSwapchain chain, uint32_t &index) {
		XrSwapchainImageAcquireInfo acquireInfo = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
		if (!check(xrAcquireSwapchainImage(chain, &acquireInfo, &index), "xrAcquireSwapchainImage"))
			return false;
		XrSwapchainImageWaitInfo waitInfo = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
		waitInfo.timeout = XR_INFINITE_DURATION;
		return check(xrWaitSwapchainImage(chain, &waitInfo), "xrWaitSwapchainImage");
	}

	bool release(XrSwapchain chain) {
		XrSwapchainImageReleaseInfo releaseInfo = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
		return check(xrReleaseSwapchainImage(chain, &releaseInfo), "xrReleaseSwapchainImage");
	}

	void deinit() {
		delete diorama;
		diorama = nullptr;
		for (int i = 0; i < 2; i++) {
			if (eyes[i].depth)
				deleteRenderbuffers(1, &eyes[i].depth);
			eyes[i] = Eye();
			aimSpaces[i] = XR_NULL_HANDLE;
		}
		actionSet = XR_NULL_HANDLE;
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
		return createColorSwapchain(w, h, swapchain, images);
	}

	bool createColorSwapchain(int w, int h, XrSwapchain &chain, Common::Array<XrSwapchainImageOpenGLKHR> &list) {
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
		if (!check(xrCreateSwapchain(session, &info, &chain), "xrCreateSwapchain"))
			return false;

		xrEnumerateSwapchainImages(chain, 0, &count, nullptr);
		XrSwapchainImageOpenGLKHR empty = {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR};
		list.clear();
		for (uint i = 0; i < count; i++)
			list.push_back(empty);
		if (check(xrEnumerateSwapchainImages(chain, count, &count,
				(XrSwapchainImageBaseHeader *)list.data()), "xrEnumerateSwapchainImages"))
			return true;
		xrDestroySwapchain(chain);
		chain = XR_NULL_HANDLE;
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

		const Bsvr::Scene *scene = nullptr;
		if (diorama && eyes[1].depth)
			scene = Bsvr::current(g_system->getMillis(), 500);
		if (scene)
			diorama->update(*scene);
		float pointer[2] = {0, 0};
		BsvrGeometry::Vec3 ray[2];
		const bool aimed = input(frameState.predictedDisplayTime, scene, pointer, ray);

		XrCompositionLayerProjectionView layerViews[2];
		XrCompositionLayerProjection projection = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
		projection.space = space;
		projection.viewCount = 2;
		projection.views = layerViews;
		const bool stereo = scene && frameState.shouldRender &&
		        renderEyes(frameState.predictedDisplayTime, *scene, layerViews,
		                   aimed ? pointer : nullptr, aimed ? ray : nullptr);

		XrCompositionLayerQuad quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
		const XrCompositionLayerBaseHeader *layer = stereo ?
		        (const XrCompositionLayerBaseHeader *)&projection : (const XrCompositionLayerBaseHeader *)&quad;
		const bool visible = !stereo && hasImage && frameState.shouldRender;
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
		endInfo.layerCount = (visible || stereo) ? 1 : 0;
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

void VrOpenXR::capture(int width, int height, int gameX, int gameY, int gameWidth, int gameHeight) {
	_impl->gameX = gameX;
	_impl->gameY = gameY;
	_impl->gameWidth = gameWidth;
	_impl->gameHeight = gameHeight;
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
void VrOpenXR::capture(int, int, int, int, int, int) {}
bool VrOpenXR::isRunning() const { return false; }
bool VrOpenXR::tick() { return false; }

#endif // BSVR_OPENXR
