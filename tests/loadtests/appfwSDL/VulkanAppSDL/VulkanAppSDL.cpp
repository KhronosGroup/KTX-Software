/* -*- tab-width: 4; -*- */
/* vi: set sw=2 ts=4 expandtab: */

/*
 * Copyright 2017-2020 Mark Callow.
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @internal
 * @class VulkanAppSDL
 * @~English
 *
 * @brief Framework for Vulkan apps using SDL windows.
 *
 * @author Mark Callow, github.com/MarkCallow.
 */


#if defined(_WIN32)
  #if _MSC_VER < 1900
    #define snprintf _snprintf
  #endif
  #define _CRT_SECURE_NO_WARNINGS
#endif

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <iomanip>
#include <string>
#include <sstream>
#include <unordered_map>

#include "VulkanAppSDL.h"
#include "ltexceptions.h"

// Include this when vulkantools is removed.
//#include "vulkancheckres.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof(a[0]))

#define ERROR_RETURN(msg) \
      (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName, msg, NULL); \
      return false;

#define WARNING(msg) \
      (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, szName, msg, NULL);

#define GET_INSTANCE_PROC_ADDR(inst, entrypoint)                              \
  {                                                                           \
    pfn##entrypoint =                                                         \
        (PFN_vk##entrypoint)vkGetInstanceProcAddr(inst, "vk" #entrypoint);    \
    if (pfn##entrypoint == NULL) {                                            \
        ERROR_RETURN("vkGetInstanceProcAddr: unable to find vk" #entrypoint); \
    }                                                                         \
  }

#define GET_DEVICE_PROC_ADDR(device, entrypoint)                            \
  {                                                                         \
    pfn##entrypoint =                                                       \
        (PFN_vk##entrypoint)vkGetDeviceProcAddr(device, "vk" #entrypoint);  \
    if (pfn##entrypoint == NULL) {                                          \
        ERROR_RETURN("vkGetDeviceProcAddr: unable to find vk" #entrypoint); \
    }                                                                       \
  }

#if SDL_PLATFORM_WINDOWS
void setWindowsIcon(SDL_Window *sdlWindow);
#endif

VulkanAppSDL::~VulkanAppSDL()
{

}

bool
VulkanAppSDL::initialize(Args& args)
{
    // Currently this app supports only linear HDR and non-linear (sRGB) LDR
    // color spaces. All others are commented out. As the app does not do
    // primaries or transfer-function conversion and input data, most
    // likely, uses BT709 primaries, in truth only sRGB and extended sRGB
    // formats will give correct results. The other uncommented spaces will
    // give approximately correct results. This infrastructure has been put
    // in place to enable work with color spaces.
    static const std::unordered_map<std::string, VulkanSwapchain::csInfo> csValues {
        // LDR
//        {"adobergb", {vk::ColorSpaceKHR::eAdobergbLinearEXT, false, true}}, // Not on Apple
//        {"bt2020", {vk::ColorSpaceKHR::eBt2020LinearEXT, false, true}},
//        {"bt709", {vk::ColorSpaceKHR::eBt709LinearEXT, false, true}},
        {"adobergb-nl", {vk::ColorSpaceKHR::eAdobergbNonlinearEXT, false, true}},
        {"bt709-nl", {vk::ColorSpaceKHR::eBt709NonlinearEXT, false, false}},
        {"dci-p3-nl", {vk::ColorSpaceKHR::eDciP3NonlinearEXT, false, false}},
        {"display-p3-nl", {vk::ColorSpaceKHR::eDisplayP3NonlinearEXT, false, false}},
        {"srgb-nl", {vk::ColorSpaceKHR::eSrgbNonlinear, false, false}},
        // HDR
        // MoltenVK and KosmicKrisp (Apple) apparently map this to kCGColorSpaceLinearDisplayP3
        // which does not clamp values of 16F components so is effectively HDR, the same as
        // kCGColorSpaceExtendedLinearDisplayP3, which has no vk::ColorSpaceKHR equivalent.
        {"display-p3", {vk::ColorSpaceKHR::eDisplayP3LinearEXT, true, true}},
        {"extended-srgb", {vk::ColorSpaceKHR::eExtendedSrgbLinearEXT, true, true}},
        //{"dolby", {vk::ColorSpaceKHR::eDolbyvisionEXT, true, false}}, // deprecated
//        {"extended-srgb-nl", {vk::ColorSpaceKHR::eExtendedSrgbNonlinearEXT, true, false}},
//        {"r2100-pq-nl", {vk::ColorSpaceKHR::eHdr10St2084EXT, true, false}},
//        {"r2100-hlg-nl", {vk::ColorSpaceKHR::eHdr10HlgEXT, true, false}},
    };

#if SDL_PLATFORM_APPLE
    static const std::unordered_map<std::string, vk::DriverId> selectableDrivers {
        { "kk", vk::DriverId::eMesaKosmickrisp },
        { "mvk", vk::DriverId::eMoltenvk }
    };
#endif

    std::string colorSpaceStr;
#if !SDL_PLATFORM_APPLE || SDL_PLATFORM_MACOS
    // Apple locked systems have no way to pass environment variables to bundled apps.
    const char* use_hdr_surface = SDL_GetEnvironmentVariable(SDL_GetEnvironment(),
                                                         "KTX_VK_LT_USE_HDR_SURFACE");
    if (use_hdr_surface != nullptr && !SDL_strncasecmp(use_hdr_surface, "YES", 3))
        hdr = true;
    const char* css = SDL_GetEnvironmentVariable(SDL_GetEnvironment(),
                                                 "KTX_VK_LT_SURFACE_COLOR_SPACE");
    if (css != nullptr) colorSpaceStr = css;
#else
    // iOS, etc. No way to provide CLI options or environment variables so ...
    hdr = true;
#endif

    // Apple locked systems also have no way to pass command-line options to
    // bundled apps. CLI opts are not disabled for these platforms so that they
    // can be changed when debugging.

    // Passing arguments in the form opt=val down to the application must be supported.
    // Don't do anything here to break that.
    for (uint32_t i = 1; i < args.size(); i++) {
        if (args[i].compare("--validate") == 0) {
            validate = true;
            args.erase(args.begin() + i--);
            continue;
        }
        if (args[i].compare("--hdr") == 0) {
            hdr = true;
            args.erase(args.begin() + i--);
            continue;
        }
#if SDL_PLATFORM_APPLE && !SDL_PLATFORM_MACOS
        // So hdr can be disabled when debugging ios, etc., if necessary.
        if (args[i].compare("++hdr") == 0) {
            hdr = false;
            args.erase(args.begin() + i--);
            continue;
        }
#endif
        if (args[i].compare("--cs") == 0) {
            if (args.size() < i + 2) {
                (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                               "Missing color space for --cs", NULL);
                return false;
            }

            colorSpaceStr = args[i+1];
            args.erase(args.begin() + i, args.begin() + i + 2);
            i--;
            continue;
        }
#if SDL_PLATFORM_APPLE
        if (args[i].compare("--driver") == 0) {
            if (args.size() < i + 2) {
                (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                               "Missing driver name for --driver", NULL);
                return false;
            }
            const auto it = selectableDrivers.find(args[i+1]);
            if (it != selectableDrivers.end()) {
                requestedDriver = it->second;
            } else {
                std::stringstream msg;
                msg << "Unrecognized driver name, " << args[i+1]
                    << " specified for --driver";
                (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                               msg.str().c_str(), NULL);
                return false;
            }
            args.erase(args.begin() + i, args.begin() + i + 2);
            i--;
            continue;
        }
#endif
    }
    bool colorSpaceSet = false;
    std::string specMethods = ", specified via --cs or KTX_VK_LT_SURFACE_COLOR_SPACE";
    if (colorSpaceStr.size() > 0) {
        const auto it = csValues.find(colorSpaceStr);
        if (it != csValues.end()) {
             colorSpace = it->second;
             colorSpaceSet = true;
        } else {
            std::stringstream msg;
            msg << "Unknown color space, " << colorSpaceStr
                << specMethods;
            (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                           msg.str().c_str(), NULL);
            return false;
        }
    }

    if (!colorSpaceSet && hdr) {
        colorSpace = defaultHdrColorSpace;
    }
    if (colorSpaceSet) {
        // TODO: redo these checks if non-linear HDR and linear LDR support is added to app.
        if (hdr && !colorSpace.isHDR) {
            std::stringstream msg;
            msg << "HDR is set but color space, " << colorSpaceStr
                << specMethods
                << " is not an HDR color space.";
            (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                           msg.str().c_str(), NULL);
            return false;
        } else if (!hdr && colorSpace.isHDR) {
            std::stringstream msg;
            msg << "HDR is not set but color space, " << colorSpaceStr
                << specMethods
                << " is an HDR color space.";
            (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                           msg.str().c_str(), NULL);
            return false;
        }
    }

    if (!AppBaseSDL::initialize(args))
        return false;

    SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "1");
    // CAUTION: Setting this to 0 (the default) on macOS causes loss of all touch events
    // from a trackpad not just those corresponding to mouse clicks.
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");
    // Create window.
    // Vulkan samples do not pass any information from Vulkan initialization
    // to window creation so creating the window first should be ok...
    pswMainWindow = SDL_CreateWindow(
                        szName,
                        w_width, w_height,
                        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY
                    );

    if (pswMainWindow == NULL) {
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
                                       SDL_GetError(), NULL);
        return false;
    }

#if SDL_PLATFORM_WINDOWS
    // Set the application's own icon in place of the Windows default set by SDL.
    // Needs to be done here to avoid change being visible.
    setWindowsIcon(pswMainWindow);
#endif
#if SDL_PLATFORM_MACOS
    // Prevent duplicate layer and library warnings which occur if the user has
    // created a global SDK installation, i.e. run `install_vulkan.py` in the SDK.
    // Must be set before vk::createInstance is called.
    // "unsafe" refers to thread safety which is not an issue at this point in the app.
    SDL_setenv_unsafe("VK_LOADER_SEARCH_ONLY_IN_BUNDLE", "1", 1 /*overwrite*/);
#endif

    if (!initializeVulkan()) {
        return false;
    }

    initializeFPSTimer();
    return true;
}


void
VulkanAppSDL::finalize()
{
    if (vkctx.descriptorPool)
    {
        vkctx.device.destroyDescriptorPool(vkctx.descriptorPool, nullptr);
    }
    vkDestroyPipelineCache((VkDevice)vkctx.device, vkctx.pipelineCache, nullptr);

    vkctx.swapchain.cleanup();
    for (auto& shaderModule : shaderModules)
    {
        vkctx.device.destroyShaderModule(shaderModule);
    }
    if (enableTextOverlay)
    {
        delete textOverlay;
    }

    vkctx.device.destroyCommandPool(vkctx.commandPool);
    //vkctx.device.destroy();
    if (vsSurface != VK_NULL_HANDLE) {
        // Destroy
    }
    //vkctx.instance.destroy();
}


bool
VulkanAppSDL::doEvent(SDL_Event* event)
{
    switch (event->type) {
      case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        resizeWindow(event->window.data1, event->window.data2);
        return 0;
        break;
    }
    return AppBaseSDL::doEvent(event);
}

void
VulkanAppSDL::drawFrame(uint32_t /*msTicks*/)
{
    if (!prepared)
        return;

    VkResult result = acquireNextImage();

    if (result != VK_SUCCESS) {
        if (!acquireNextImageErrorWarned) {
            std::stringstream msg;
            msg << "Failed to acquire swapchain image: VK_RESULT = " << result;
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, szName,
                                     msg.str().c_str(), NULL);
            acquireNextImageErrorWarned = true;
        }
        return;
    }

    // Submit post present image barrier to transform the image back to a
    // color attachment that our render pass can write to
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.pNext = NULL;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &vkctx.postPresentCmdBuffers[currentImage];
    VkPipelineStageFlags waitFlags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    // Must wait for presentComplete before transforming the image.
    submitInfo.waitSemaphoreCount   = 1;
    submitInfo.pWaitSemaphores      = &vkctx.perFb[currentImage].semaphores.presentComplete;
    submitInfo.pWaitDstStageMask    = &waitFlags;
    VK_CHECK_RESULT(vkQueueSubmit(vkctx.queue, 1,
                                  &submitInfo, VK_NULL_HANDLE));

	// Submit draw command to the queue with a renderComplete semaphore.
	if (vkctx.perFb[currentImage].semaphores.renderComplete == VK_NULL_HANDLE) {
		VkSemaphoreCreateInfo semaphore_info {
            VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            NULL,
            0
        };
		VK_CHECK_RESULT(vkCreateSemaphore(vkctx.device, &semaphore_info, nullptr,
                        &vkctx.perFb[currentImage].semaphores.renderComplete));
	}
    vkctx.drawCmdSubmitInfo.signalSemaphoreCount = 1;
    vkctx.drawCmdSubmitInfo.pSignalSemaphores
                 = &vkctx.perFb[currentImage].semaphores.renderComplete;
    vkctx.drawCmdSubmitInfo.commandBufferCount = 1;
    vkctx.drawCmdSubmitInfo.pCommandBuffers = &vkctx.drawCmdBuffers[currentImage];

    VK_CHECK_RESULT(vkQueueSubmit(vkctx.queue, 1,
                                  &vkctx.drawCmdSubmitInfo, VK_NULL_HANDLE));

    submitFrame();
}


void
VulkanAppSDL::windowResized()
{
    // Derived class can override as necessary.
}

#define GUARD_UNSET_SURFACE_SIZE 1
#define LOG_RESIZE 0
#define LOG_SAFE_AREA 0
void
VulkanAppSDL::resizeWindow(int width, int height)
{
    VkSurfaceCapabilitiesKHR surface_properties;
	vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vkctx.gpu, vkctx.swapchain.getSurface(),
                                              &surface_properties);
#if LOG_RESIZE
    std::cerr << "width = " << width << ", height = " << height
              << ", surface properties width = " << surface_properties.currentExtent.width
              << ", surface properties height = " << surface_properties.currentExtent.height
              << std::endl;
#endif
    uint32_t nw, nh;
    // Set width & height from surface properties not passed
    // arguments so this can be called from places other than
    // the resize event handler.
    nw = surface_properties.currentExtent.width;
    nh = surface_properties.currentExtent.height;
#if GUARD_UNSET_SURFACE_SIZE
    // Observed on Ubuntu 24.04 with SDL_VIDEODRIVER=wayland, or if built
    // without the SDL x11 feature, using Intel open-source Mesa driver,
    // seemingly on every resize event. The first resize event has the size
    // of a maximized window. The window is also drawn without decorations,
    // a problem also suffered by gl3loadtests.
    if (nw == UINT32_MAX) nw = width;
    if (nh == UINT32_MAX) nh = height;
#else
    // Keep compilers happy
    (void)width;
    (void)height;
#endif
	// Only re-create the swapchain if the dimensions have changed.
	if (nw == w_width && nh == w_height) {
		return;
	}

    w_width = nw;
    w_height = nh;
#if LOG_RESIZE
    std::cerr << "Recreating swapchain: w_width = " << w_width
              << ", w_height = " << w_height << std::endl;
#endif
    // In-flight rendering must be complete before any images can be deleted.
    VK_CHECK_RESULT(vkQueueWaitIdle(vkctx.queue));

    // This destroys any existing swapchain and makes a new one.
    createSwapchain();

    vkDestroyImageView(vkctx.device, vkctx.depthBuffer.view, nullptr);
    vkDestroyImage(vkctx.device, vkctx.depthBuffer.image, nullptr);
    vkFreeMemory(vkctx.device, vkctx.depthBuffer.mem, nullptr);

    // Recreate the frame buffers
    for (uint32_t i = 0; i < vkctx.framebuffers.size(); i++) {
        vkDestroyFramebuffer(vkctx.device, vkctx.framebuffers[i], nullptr);
    }

    vkctx.destroyPresentCommandBuffers();
    (void)(prepareDepthBuffer() // XXX Call it DepthStencil?
        && vkctx.createPresentCommandBuffers()
        && preparePresentCommandBuffers()
        && prepareFramebuffers());

    flushInitialCommands();
    if (enableTextOverlay) {
        VkRect2D safeRenderArea; // Avoid status bars or other on-screen gizmos.
#if !WORKAROUND_SDL_SAFE_AREA_BUGS
        safeRenderArea.offset.x = safeRenderArea.offset.y = 0;
        safeRenderArea.extent.width = w_width;
        safeRenderArea.extent.height = w_height;
        SDL_Rect safeWindowArea;
        float pixelDensity = SDL_GetWindowPixelDensity(pswMainWindow);
        if (pixelDensity == 0.0f) pixelDensity = 1.0f;
        if (SDL_GetWindowSafeArea(pswMainWindow, &safeWindowArea)) {
            // safeWindowArea is in nebulous "window coordinates". pixelDensity is
            // the multiplier to convert to pixel size. If we want to make the text
            // larger for high DPI displays, it should be scaled by the value from
            // SDL_GetWindowDisplayScale.
            safeRenderArea.extent.width = safeWindowArea.w * pixelDensity;
            safeRenderArea.extent.height = safeWindowArea.h * pixelDensity;
            safeRenderArea.offset.x = safeWindowArea.x * pixelDensity;
            safeRenderArea.offset.y = safeWindowArea.y * pixelDensity;
        }
#else
        // Workaround two apparent SDL bugs:
        // 1. On iOS after rotating the device, the reported safeWindowArea is sized for
        //    the pre-rotate orientation.
        // 2. On macOS safeWindowArea.[wh] differ from the size reported in the event
        //    by tens of pixels even though the full window can be safely used.
        safeRenderArea.offset.x = 0;
        safeRenderArea.offset.y = topBarHeight;
        safeRenderArea.extent.width = w_width;
        safeRenderArea.extent.height = w_height - topBarHeight - bottomBarHeight;
#endif
        textOverlay->resize(safeRenderArea);
        updateTextOverlay();
#if LOG_SAFE_AREA
        std::cerr << "resize: w_width = " << w_width << ", w_height = " << w_height
                  << ", event.width = " << width << ", event.height = " << height
                  << ", sRA.w = " << safeRenderArea.extent.width
                  << ", sRA.h = " << safeRenderArea.extent.height
                  << ", sRA.x = " << safeRenderArea.offset.x
                  << ", sRA.y = " << safeRenderArea.offset.y << std::endl;
#endif
    }
    // Notify derived class.
    windowResized();
}


void
VulkanAppSDL::onFPSUpdate()
{
    if (!enableTextOverlay) {
        setWindowTitle();
    }
    updateTextOverlay();
    // Using onFPSUpdate avoids rewriting the title every frame.
}


//----------------------------------------------------------------------
//  Frame draw utilities
//----------------------------------------------------------------------

#if !defined(RECREATE_SWAPCHAIN_ON_SUBOPTIMAL)
  #define RECREATE_SWAPCHAIN_ON_SUBOPTIMAL 0
#endif

VkResult
VulkanAppSDL::acquireNextImage()
{
    VkResult result;
    VkSemaphore presentCompleteSemaphore;
    // Since we don't know which image will be acquired we cannot pass a
    // semaphore associated with a particular image. Make a new one which
    // we will associate with the image later.
	if (vkctx.recycledSemaphores.empty()) {
		VkSemaphoreCreateInfo semaphore_info {
            VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            NULL,
            0
        };
        VK_CHECK_RESULT(vkCreateSemaphore(vkctx.device, &semaphore_info,
                                          nullptr,
                                          &presentCompleteSemaphore));
	} else {
		presentCompleteSemaphore = vkctx.recycledSemaphores.back();
		vkctx.recycledSemaphores.pop_back();
	}
    // Acquire the next image from the swap chain
    result = vkctx.swapchain.acquireNextImage(presentCompleteSemaphore,
                                              &currentImage);

    if (!RECREATE_SWAPCHAIN_ON_SUBOPTIMAL && result == VK_SUBOPTIMAL_KHR)
        result = VK_SUCCESS;

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        if (result == VK_SUBOPTIMAL_KHR) {
            // Implementations can signal the semaphore in this case. Since
            // passing a signaled semaphore to acquireNextImage is invalid
            // we cannot recycle it.
            vkDestroySemaphore(vkctx.device, presentCompleteSemaphore, nullptr);
        } else {
		    vkctx.recycledSemaphores.push_back(presentCompleteSemaphore);
        }
        resizeWindow(w_width, w_height);
        result = acquireNextImage();
        if (result == VK_SUCCESS)
            return result; // The recursive call sets the semaphore on the FB.
	}
	if (result != VK_SUCCESS) {
		vkQueueWaitIdle(vkctx.queue);
		return result;
	}

	// Recycle the image's old semaphore back into the semaphore manager.
	VkSemaphore oldSemaphore = vkctx.perFb[currentImage].semaphores.presentComplete;

	if (oldSemaphore != VK_NULL_HANDLE) {
		vkctx.recycledSemaphores.push_back(oldSemaphore);
	}

	vkctx.perFb[currentImage].semaphores.presentComplete = presentCompleteSemaphore;

	return result;
}


void
VulkanAppSDL::submitFrame()
{
    bool submitTextOverlay = enableTextOverlay && textOverlay->visible;

    if (submitTextOverlay)
    {
        // Wait for color attachment output to finish before rendering the
        // text overlay
        VkPipelineStageFlags stageFlags
                               = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        vkctx.drawCmdSubmitInfo.pWaitDstStageMask = &stageFlags;

        // Set semaphores
        // Wait for render complete semaphore
        vkctx.drawCmdSubmitInfo.waitSemaphoreCount = 1;
        vkctx.drawCmdSubmitInfo.pWaitSemaphores
                = &vkctx.perFb[currentImage].semaphores.renderComplete;
        // Signal ready with text overlay complete semaphore
        if (vkctx.perFb[currentImage].semaphores.textOverlayComplete == VK_NULL_HANDLE) {
            VkSemaphoreCreateInfo semaphore_info {
                VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                NULL,
                0
            };
            VK_CHECK_RESULT(vkCreateSemaphore(vkctx.device, &semaphore_info, nullptr,
                            &vkctx.perFb[currentImage].semaphores.textOverlayComplete));
        }
        vkctx.drawCmdSubmitInfo.signalSemaphoreCount = 1;
        vkctx.drawCmdSubmitInfo.pSignalSemaphores
                                  = &vkctx.perFb[currentImage].semaphores.textOverlayComplete;

        // Submit current text overlay command buffer
        vkctx.drawCmdSubmitInfo.commandBufferCount = 1;
        vkctx.drawCmdSubmitInfo.pCommandBuffers
                                     = &textOverlay->cmdBuffers[currentImage];
        VK_CHECK_RESULT(vkQueueSubmit(vkctx.queue, 1, &vkctx.drawCmdSubmitInfo,
                                      VK_NULL_HANDLE));

        // Reset stage mask
        vkctx.drawCmdSubmitInfo.pWaitDstStageMask = &vkctx.submitPipelineStages;
        // Reset wait semaphores for rendering next frame
        vkctx.drawCmdSubmitInfo.waitSemaphoreCount = 0;
        vkctx.drawCmdSubmitInfo.pWaitSemaphores = nullptr;
    }
    // Submit pre-present image barrier to transform the image from color
    // attachment to present(khr) for presenting to the swap chain.
    VkSubmitInfo submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.pNext = NULL;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &vkctx.prePresentCmdBuffers[currentImage];
    VK_CHECK_RESULT(vkQueueSubmit(vkctx.queue, 1, &submitInfo, VK_NULL_HANDLE));

    VkResult result =
            vkctx.swapchain.queuePresent(vkctx.queue, currentImage,
               submitTextOverlay
                   ? vkctx.perFb[currentImage].semaphores.textOverlayComplete
                   : vkctx.perFb[currentImage].semaphores.renderComplete);

	// Handle error in present.
    if (!RECREATE_SWAPCHAIN_ON_SUBOPTIMAL && result == VK_SUBOPTIMAL_KHR) {
        result = VK_SUCCESS;
    }

	if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        resizeWindow(w_width, w_height);
    } else if (result != VK_SUCCESS) {
        if (!presentSwapchainErrorWarned) {
            std::stringstream msg;
            msg << "Failed to present swapchain image: VK_RESULT = " << result;
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, szName,
                                     msg.str().c_str(), NULL);
            presentSwapchainErrorWarned = true;
        }
    }
    // This is necessary because the text overlay's command buffer changes
    // every frame and the other command buffers aren't marked for
    // simultaneous use. although they are the same every frame.
    VK_CHECK_RESULT(vkQueueWaitIdle(vkctx.queue));
}


//----------------------------------------------------------------------
//  Vulkan Initialization
//----------------------------------------------------------------------

bool
VulkanAppSDL::initializeVulkan()
{
    if (createInstance()
            && findGpu()
            && setupDebugReporting()
            && vkctx.swapchain.connectInstance(vkctx.instance, vkctx.gpu)
            && createSurface()
            && createDevice()
            && vkctx.swapchain.connectDevice(vkctx.device)
            && createSemaphores()
            && createSwapchain()
            && prepareDepthBuffer()
            && vkctx.createPresentCommandBuffers()
            && preparePresentCommandBuffers()
            && prepareRenderPass()
            && createPipelineCache()
            && prepareFramebuffers()) {
        // Functions above most likely generate pipeline commands
        // that need to be flushed before beginning the render loop.
        flushInitialCommands();
        prepareTextOverlay();

        return true;
    } else {
        return false;
    }
}


bool
VulkanAppSDL::createInstance()
{
    MAYBE_UNUSED VkResult result;
    uint32_t instanceLayerCount = 0;
    std::vector<const char *> instanceValidationLayers;

    std::vector<const char *> instanceValidationLayers_alt1 = {
        "VK_LAYER_KHRONOS_validation"
    };

    std::vector<const char *> instanceValidationLayers_alt2 = {
        "VK_LAYER_LUNARG_standard_validation"
    };

    // Look for validation layers.
    bool validationFound = 0;
    if (validate) {
        result = vkEnumerateInstanceLayerProperties(&instanceLayerCount, NULL);
        assert(result == VK_SUCCESS);

        if (instanceLayerCount > 0) {
            VkLayerProperties* instanceLayers
                = new VkLayerProperties[instanceLayerCount];
            result = vkEnumerateInstanceLayerProperties(&instanceLayerCount,
                                                     instanceLayers);
            assert(result == VK_SUCCESS);

            validationFound = checkLayers(
                                (uint32_t)instanceValidationLayers_alt1.size(),
                                instanceValidationLayers_alt1.data(),
                                instanceLayerCount,
                                instanceLayers);
            if (validationFound) {
                instanceValidationLayers = instanceValidationLayers_alt1;
            } else {
                // Use alternative set of validation layers.
                validationFound = checkLayers(
                                (uint32_t)instanceValidationLayers_alt2.size(),
                                instanceValidationLayers_alt2.data(),
                                instanceLayerCount,
                                instanceLayers);
                if (validationFound) {
                    instanceValidationLayers = instanceValidationLayers_alt2;
                }
            }
            delete [] instanceLayers;
        }

        if (!validationFound) {
            WARNING("vkEnumerateInstanceLayerProperties failed to find "
                    "requested validation layers.\n");
        }
    }


    /* Build list of needed extensions */
    uint32_t rec;
    const char* const* requiredExtensionNames = SDL_Vulkan_GetInstanceExtensions(&rec);
    if (requiredExtensionNames == nullptr) {
        std::string title;
        std::stringstream msg;
        title = szName;
        title += ": SDL_Vulkan_GetInstanceExtensions Failure";
        msg << "Could not retrieve instance extensions: "
            << SDL_GetError();

        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                                       msg.str().c_str(), NULL);
        return false;
    }

    // Find out if device_properties2 is available. If so, enable it
    // as it is required for ASTC HDR and also if we later find we
    // are running on a Portability Subset device.
    std::vector<vk::ExtensionProperties> availableExtensions =
        vk::enumerateInstanceExtensionProperties(nullptr);
    for (auto& extension : availableExtensions) {
        if (!strncmp(extension.extensionName,
                     VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
                     VK_MAX_EXTENSION_NAME_SIZE)) {
            extensionNames.push_back(
                VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME
            );
            vkctx.enabledInstanceExtensions.physicalDeviceProps2 = true;
        }
        if (!strncmp(extension.extensionName,
                        VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME,
                        VK_MAX_EXTENSION_NAME_SIZE)) {
            extensionNames.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
            vkctx.enabledInstanceExtensions.swapchainColorSpace = true;
        }

#if VK_KHR_portability_subset
        if (!strncmp(extension.extensionName,
                     VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME,
                     VK_MAX_EXTENSION_NAME_SIZE)) {
            extensionNames.push_back(
                VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
            );
            vkctx.enabledInstanceExtensions.portabilityEnumeration = true;
        }
#endif
    }

    if (validate)
        extensionNames.push_back(VK_EXT_DEBUG_REPORT_EXTENSION_NAME);

    for (uint32_t i = 0; i < rec; i++) {
        extensionNames.push_back(requiredExtensionNames[i]);
    }

    const vk::ApplicationInfo app(szName, 0, szName, 0, vkVersion);

    vk::InstanceCreateInfo instanceInfo(
                            {},
                            &app,
                            (uint32_t)instanceValidationLayers.size(),
                            (const char *const *)instanceValidationLayers.data(),
                            (uint32_t)extensionNames.size(),
                            (const char *const *)extensionNames.data());
#if VK_KHR_portability_subset
    instanceInfo.setFlags(vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR);
#endif

    /*
     * This is info for a temp callback to use during CreateInstance.
     * After the instance is created, we use the instance-based
     * function to register the final callback.
     */
    VkDebugReportCallbackCreateInfoEXT dbgCreateInfo = { };
    if (validate) {
        dbgCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CREATE_INFO_EXT;
        dbgCreateInfo.pNext = NULL;
        dbgCreateInfo.pfnCallback = debugFunc;
        dbgCreateInfo.pUserData = this;
        dbgCreateInfo.flags =
            VK_DEBUG_REPORT_ERROR_BIT_EXT | VK_DEBUG_REPORT_WARNING_BIT_EXT
            | VK_DEBUG_REPORT_PERFORMANCE_WARNING_BIT_EXT;
            //| VK_DEBUG_REPORT_INFORMATION_BIT_EXT
            //| VK_DEBUG_REPORT_DEBUG_BIT_EXT;
        instanceInfo.pNext = &dbgCreateInfo;
    }

    vk::Result cresult;
    cresult = vk::createInstance(&instanceInfo, nullptr, &vkctx.instance);

    if (cresult != vk::Result::eSuccess) {
        std::string title;
        std::stringstream msg;
        title = szName;
        title += ": vkCreateInstance Failure";
      if (cresult == vk::Result::eErrorIncompatibleDriver) {
            msg << "Cannot find a compatible Vulkan installable client "
                   "driver (ICD).";
      } else if (cresult == vk::Result::eErrorExtensionNotPresent) {
            // Figure out which extension(s) are missing.
            uint32_t instanceExtensionCount = 0;

            result = vkEnumerateInstanceExtensionProperties(
                                                        NULL,
                                                        &instanceExtensionCount,
                                                        NULL);
            VkExtensionProperties* instanceExtensions
                = new VkExtensionProperties[instanceExtensionCount];

            assert(result == VK_SUCCESS);
            if (instanceExtensionCount > 0) {
                result = vkEnumerateInstanceExtensionProperties(
                                                        NULL,
                                                        &instanceExtensionCount,
                                                        instanceExtensions);
                assert(result == VK_SUCCESS);
            }
            msg << "Cannot find the following extensions:\n";
            for (uint32_t j = 0; j < extensionNames.size(); j++) {
                uint32_t k;
                for (k = 0; k < instanceExtensionCount; k++) {
                    if (!strcmp(extensionNames[j],
                                instanceExtensions[k].extensionName))
                        break;
                }
                if (k == instanceExtensionCount) {
                    // Not found
                    msg << "    " << extensionNames[j] << "\n";
                    if (!strncmp(extensionNames[j],
                                 VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
                                 VK_MAX_EXTENSION_NAME_SIZE)) {
                        vkctx.enabledInstanceExtensions.physicalDeviceProps2 = false;
                    }
                    if (!strncmp(extensionNames[j],
                                 VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME,
                                 VK_MAX_EXTENSION_NAME_SIZE)) {
                        vkctx.enabledInstanceExtensions.swapchainColorSpace = false;
                    }
#if VK_KHR_portability_subset
                    if (!strncmp(extensionNames[j],
                                 VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME,
                                 VK_MAX_EXTENSION_NAME_SIZE)) {
                        vkctx.enabledInstanceExtensions.portabilityEnumeration = false;
                    }
#endif
                }
            }
            delete [] instanceExtensions;
        } else if (cresult == vk::Result::eErrorLayerNotPresent) {
           msg << "Cannot find validation layers."
               << " Make sure your layers path is set appropriately.";
       } else {
            msg << "vkCreateInstance: unexpected failure, code = "
                << cresult << ".\n\nDo you have a compatible Vulkan "
                  "installable client driver (ICD) installed?";
       }
       (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                                      msg.str().c_str(), NULL);
       return false;
    }
    return true;
} // createInstance


bool
VulkanAppSDL::findGpu()
{
    MAYBE_UNUSED vk::Result result;
    uint32_t gpuCount;

    // Make initial call to query gpu_count, then second call for gpu info.
    result = vkctx.instance.enumeratePhysicalDevices(&gpuCount,
                                                  (vk::PhysicalDevice*)nullptr);
    assert(result == vk::Result::eSuccess);

    if (gpuCount == 0) {
        ERROR_RETURN(
            "vkEnumeratePhysicalDevices reported zero accessible devices.\n\n"
            "Do you have a compatible Vulkan installable client driver (ICD) "
            "installed?");
    }

    std::vector<vk::PhysicalDevice> gpus;
    gpus.resize(gpuCount);
    result = vkctx.instance.enumeratePhysicalDevices(&gpuCount, gpus.data());
    assert(result == vk::Result::eSuccess);
#if (SDL_PLATFORM_APPLE)
    if (gpuCount > 1) {
        // KosmicKrisp only advertises a VkPhysicalDevice when running on an OS
        // it supports, if this block has been entered, KosmicKrisp is supported.
        vk::PhysicalDevice chosenGpu = nullptr;
        for (vk::PhysicalDevice gpu : gpus) {
            gpu.getProperties2(&vkctx.gpuPropertiesChain.get<vk::PhysicalDeviceProperties2>());
            if (vkctx.gpuDriverProperties.driverID == requestedDriver) {
                chosenGpu = gpu;
                break;
            }
        }
        if (!chosenGpu) {
            std::string msg = "VulkanAppSDL::findGpu: Requested driver ";
            msg += vk::to_string(requestedDriver);
            msg += " not found in Vulkan Instance";
            ERROR_RETURN(msg.c_str());
        }
        vkctx.setGpu(chosenGpu);
    } else
#endif
    {
        // For non-macos with multiple gpu's, for now grab the first available.
        vkctx.setGpu(gpus[0]);
        vkctx.gpu.getProperties2(&vkctx.gpuPropertiesChain.get<vk::PhysicalDeviceProperties2>());
    }

    return true;
} // findGpu


bool
VulkanAppSDL::setupDebugReporting()
{
    if (validate) {
        GET_INSTANCE_PROC_ADDR(vkctx.instance, CreateDebugReportCallbackEXT);
        GET_INSTANCE_PROC_ADDR(vkctx.instance, DestroyDebugReportCallbackEXT);
        GET_INSTANCE_PROC_ADDR(vkctx.instance, DebugReportMessageEXT);
        VkDebugReportCallbackCreateInfoEXT dbgCreateInfo;
        dbgCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CREATE_INFO_EXT;
        dbgCreateInfo.pNext = NULL;
        dbgCreateInfo.pfnCallback = debugFunc;
        dbgCreateInfo.pUserData = this;
        dbgCreateInfo.flags =
            VK_DEBUG_REPORT_ERROR_BIT_EXT | VK_DEBUG_REPORT_WARNING_BIT_EXT;
        VkResult result = pfnCreateDebugReportCallbackEXT(vkctx.instance,
                                                       &dbgCreateInfo, NULL,
                                                       &msgCallback);
        switch (result) {
          case VK_SUCCESS:
            return true;
            break;
          case VK_ERROR_OUT_OF_HOST_MEMORY:
            ERROR_RETURN("CreateDebugReportCallback: out of host memory.");
            break;
          default:
          {
            std::stringstream msg;
            msg << "CreateDebugReportCallback: unexpected failure, result code "
                << result << ".";
            ERROR_RETURN(msg.str().c_str());
            break;
          }
        }
    }
    return true;
} // setupDebugReporting


bool
VulkanAppSDL::createSurface()
{
    try {
        vkctx.swapchain.createSurface(pswMainWindow);
        vkctx.swapchain.findGraphicsPresentQueue();
    } catch(std::runtime_error& e) {
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, theApp->name(),
                                       e.what(), NULL);
        return false;
    }

    if (!vkctx.enabledInstanceExtensions.swapchainColorSpace) {
        if (colorSpace.cs != defaultLdrColorSpace.cs) {
            std::string msg = "VulkanSwapchain::initSurface: ";
            msg += "Implementation does not support ";
            msg += VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
            msg += " which is needed for " + vk::to_string(colorSpace.cs);
            msg += " Reverting to " + vk::to_string(defaultLdrColorSpace.cs) + ".";
            (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, theApp->name(),
                                           msg.c_str(), NULL);
            hdr = false;
            colorSpace = defaultLdrColorSpace;
        }
    }

    for (;;) {
        try {
            vkctx.swapchain.initSurface(
                        hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_SRGB,
                        colorSpace,
                        false);
            break;
        } catch(unsupported_surface_format& e) {
            std::string msg = e.what();
            if (hdr) {
                msg += " Reverting to LDR.";
                hdr = false;
            } else if (colorSpace.cs != defaultLdrColorSpace.cs) {
                msg += " Reverting to " + vk::to_string(defaultLdrColorSpace.cs);
            }
            (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, theApp->name(),
                                           msg.c_str(), NULL);
            if (colorSpace.cs != defaultLdrColorSpace.cs) {
                colorSpace = defaultLdrColorSpace;
            } else {
                vkctx.swapchain.destroySurface();
                return false;
            }
        }
    }
    return true;
} // createSurface


bool
VulkanAppSDL::createDevice()
{
    typedef enum { optional, required } ext_need;
    struct extension {
        std::string name;
        ext_need need;
    };
    std::vector<extension> wantedExtensions;
    std::vector<const char*> extensionsToEnable;

    wantedExtensions.push_back({VK_KHR_SWAPCHAIN_EXTENSION_NAME, required});
    wantedExtensions.push_back({VK_KHR_MAINTENANCE1_EXTENSION_NAME, required});
#if VK_KHR_portability_subset
    // Portability must be enabled, if present.
    wantedExtensions.push_back({VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME, optional});
#endif
    // And if present and enabled it requires this to be enabled.
    wantedExtensions.push_back({VK_IMG_FORMAT_PVRTC_EXTENSION_NAME, optional});
#if VK_EXT_texture_compression_astc_hdr
    wantedExtensions.push_back(
        {VK_EXT_TEXTURE_COMPRESSION_ASTC_HDR_EXTENSION_NAME, optional}
    );
#endif
    if (hdr)
        wantedExtensions.push_back({VK_EXT_HDR_METADATA_EXTENSION_NAME, optional});
#if VK_EXT_texture_compression_astc_3d
    wantedExtensions.push_back({VK_EXT_TEXTURE_COMPRESSION_ASTC_3D_EXTENSION_NAME, optional});
#endif

    vk::Result err;

    // Figure out if we have the required extensions and remove missing
    // optional extensions from the list. If anyone wonders why we don't
    // just request enablement and ignore the eErrorExtensionNotPresent
    // for optional extensions, 2 answers: the debug layer and (some?) Vulkan
    // implementations crash when you create a command buffer on the affected
    // device.
    uint32_t deviceExtensionCount = 0;

    err = vkctx.gpu.enumerateDeviceExtensionProperties(
                                            NULL,
                                            &deviceExtensionCount,
                                            (vk::ExtensionProperties*)nullptr);
    assert(err == vk::Result::eSuccess);

    std::vector<vk::ExtensionProperties> deviceExtensions;
    deviceExtensions.resize(deviceExtensionCount);

    if (deviceExtensionCount > 0) {
        err = vkctx.gpu.enumerateDeviceExtensionProperties(
                                                NULL,
                                                &deviceExtensionCount,
                                                deviceExtensions.data());
        assert(err == vk::Result::eSuccess);
    }

    std::vector<std::string> missingExtensions;
    for (uint32_t i = 0; i < wantedExtensions.size(); i++) {
        uint32_t j;
        for (j = 0; j < deviceExtensions.size(); j++) {
            if (!wantedExtensions[i].name.compare(static_cast<const char*>(deviceExtensions[j].extensionName))) {
                extensionsToEnable.push_back(wantedExtensions[i].name.c_str());
                if (!wantedExtensions[i].name.compare(VK_IMG_FORMAT_PVRTC_EXTENSION_NAME)) {
                    vkctx.enabledDeviceExtensions.pvrtc = true;
                }
                if (hdr && !!wantedExtensions[i].name.compare(VK_EXT_HDR_METADATA_EXTENSION_NAME)) {
                    vkctx.enabledDeviceExtensions.hdr_metadata = true;
                }
#if VK_KHR_portability_subset
                if (!wantedExtensions[i].name.compare(VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME)) {
                    vkctx.enabledDeviceExtensions.portability = true;
                }
#endif
                break;
            }
        }
        if (j == deviceExtensionCount) {
            // Not found
            if (wantedExtensions[i].need == required) {
                missingExtensions.push_back(wantedExtensions[i].name);
            }
        }
    }

    if (missingExtensions.size() > 0) {
        std::string title;
        std::stringstream msg;
        std::vector<std::string>::const_iterator it;

        title = szName;
        title += ": Vulkan Extensions not Found";
        msg << "The following required device extensions were not found:\n";
        for (it = missingExtensions.begin(); it < missingExtensions.end(); it++)
            msg << "    " << *it << "\n";

        msg << "\n\nDo you have a compatible Vulkan "
               "installable client driver (ICD) installed?";
       (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                                      msg.str().c_str(), NULL);
       return false;
    }

    float queue_priorities[1] = {0.0};
    const vk::DeviceQueueCreateInfo queueInfo(
        {},
        vkctx.swapchain.queueIndex,
        1,
        queue_priorities
    );

    vk::PhysicalDeviceFeatures& deviceFeaturesToEnable =
              vkctx.gpuFeaturesChain.get<vk::PhysicalDeviceFeatures2>().features;
    // Reusing gpuFeaturesChain, which holds the output of getFeatures2 queried in findGpu,
    // is convenient as we want to set all the features reported available by extension
    // and other queried features. However we only need a few of the standard
    // PhysicalDevice features. Therefore clear the reported set, a copy of which has
    // been saved in vkctx.gpuFeatures, prior to setting those needed.
    deviceFeaturesToEnable = vk::PhysicalDeviceFeatures {};
    // Enable specific required and available features here.
    if (vkctx.gpuFeatures.samplerAnisotropy)
        deviceFeaturesToEnable.samplerAnisotropy = true;
    if (vkctx.gpuFeatures.textureCompressionASTC_LDR)
        deviceFeaturesToEnable.textureCompressionASTC_LDR = true;
    if (vkctx.gpuFeatures.textureCompressionBC)
        deviceFeaturesToEnable.textureCompressionBC = true;
    if (vkctx.gpuFeatures.textureCompressionETC2)
        deviceFeaturesToEnable.textureCompressionETC2 = true;
    // There appears to be no feature to enable for pvrtc.

    vk::DeviceCreateInfo deviceInfo(
            {},
            1,
            &queueInfo,
            0, // enabledLayerCount
            nullptr,
            (uint32_t)extensionsToEnable.size(),
            (const char *const *)extensionsToEnable.data(),
            nullptr);

    // Enable the features set above in the base vk::PhysicalDeviceFeatures and all
    // other features reported available by getFeatures2. Use the structure chain
    // where getFeatures2 saved them.
#if VK_HEADER_VERSION < 304 // Rough estimate. Don't know which version fixed vulkan.hpp.
    deviceInfo.pNext = (const void*)&vkctx.gpuFeaturesChain.get<vk::PhysicalDeviceFeatures2>();
#else
    deviceInfo.pNext = vkctx.gpuFeaturesChain.get<vk::PhysicalDeviceFeatures2>();
#endif

    err = vkctx.gpu.createDevice(&deviceInfo, NULL, &vkctx.device);
    if (err != vk::Result::eSuccess) {
        assert(err != vk::Result::eErrorExtensionNotPresent);

        std::string title;
        std::stringstream msg;
        title = szName;
        title += ": vkCreateDevice Failure";
            msg << "vkCreateDevice: unexpected failure: ";
            msg << to_string(err) << ".";
        (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                                       msg.str().c_str(), NULL);
        return false;
    }

    const vk::CommandPoolCreateInfo cmdPoolInfo(
        vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
        vkctx.swapchain.queueIndex
    );
    err = vkctx.device.createCommandPool(&cmdPoolInfo,
                              nullptr, &vkctx.commandPool);
    assert(err == vk::Result::eSuccess);

    vkctx.device.getQueue(vkctx.swapchain.queueIndex, 0, &vkctx.queue);

    return true;
} // createDevice


// Create synchronization objects
bool
VulkanAppSDL::createSemaphores()
{
    vkctx.createSemaphores();
    return true;
}


bool
VulkanAppSDL::createSwapchain()
{
    vkctx.createSwapchain(w_width, w_height, enableVSync);
#if SDL_PLATFORM_APPLE && !SDL_PLATFORM_MACOS
    extern void setWantsExtendedDynamicRangeContent(SDL_Window* window, bool enable);
    // Workaround MoltenVK bug. Not needed with KosmicKrisp but it is easier to always
    // set the value rather than detect which driver is in use.
    if (hdr)
        setWantsExtendedDynamicRangeContent(pswMainWindow, hdr);
#endif
    return true;
} // createSwapchain


bool
VulkanAppSDL::prepareDepthBuffer()
{
    vk::Format depthFormat;
    vk::ImageAspectFlags aspectMask;
  
    if (!getSupportedDepthFormat(vkctx.gpu, eNoStencil, e24bits,
                                 vk::ImageTiling::eOptimal,
                                 depthFormat, aspectMask))
        return false;
    vkctx.depthBuffer.format = static_cast<VkFormat>(depthFormat);

    VkImageCreateInfo image = {};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.pNext = NULL;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = static_cast<VkFormat>(depthFormat);
    image.extent.width = w_width;
    image.extent.height = w_height;
    image.extent.depth = 1;
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                            | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.flags = 0;

    VkImageViewCreateInfo view = { };
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.pNext = NULL;
    view.image = VK_NULL_HANDLE;
    view.format = static_cast<VkFormat>(depthFormat);
    // Set just DEPTH_BIT as we're not using stencil. This is okay even if a
    // packed depth-stencil format was selected by getSupportedDepthFormat.
    view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    view.subresourceRange.baseMipLevel = 0;
    view.subresourceRange.levelCount = 1;
    view.subresourceRange.baseArrayLayer = 0;
    view.subresourceRange.layerCount = 1;
    view.flags = 0;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;

    VkMemoryRequirements mem_reqs;
    U_ASSERT_ONLY VkResult err;
    U_ASSERT_ONLY bool pass;

    /* create image */
    err = vkCreateImage(vkctx.device, &image, NULL, &vkctx.depthBuffer.image);
    assert(!err);

    vkGetImageMemoryRequirements(vkctx.device, vkctx.depthBuffer.image,
                                 &mem_reqs);

    vkctx.depthBuffer.memAlloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    vkctx.depthBuffer.memAlloc.pNext = NULL;
    vkctx.depthBuffer.memAlloc.allocationSize = mem_reqs.size;
    vkctx.depthBuffer.memAlloc.memoryTypeIndex = 0;

    pass = vkctx.getMemoryType(mem_reqs.memoryTypeBits,
                               vk::MemoryPropertyFlagBits::eDeviceLocal,
                               &vkctx.depthBuffer.memAlloc.memoryTypeIndex);
    assert(pass);

    /* allocate memory */
    err = vkAllocateMemory(vkctx.device, &vkctx.depthBuffer.memAlloc, NULL,
                           &vkctx.depthBuffer.mem);
    assert(!err);

    /* bind memory */
    err =
        vkBindImageMemory(vkctx.device, vkctx.depthBuffer.image,
                          vkctx.depthBuffer.mem, 0);
    assert(!err);

    setImageLayout(vkctx.depthBuffer.image,
                   static_cast<VkImageAspectFlags>(aspectMask),
                   VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   (VkAccessFlags)0);

    /* create image view */
    view.image = vkctx.depthBuffer.image;
    err = vkCreateImageView(vkctx.device, &view, NULL, &vkctx.depthBuffer.view);
    assert(!err);

    return true;
} // prepareDepthBuffer


bool
VulkanAppSDL::preparePresentCommandBuffers()
{
    VkCommandBufferBeginInfo cmdBufferBeginInfo = {};
    cmdBufferBeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cmdBufferBeginInfo.pNext = NULL;

    for (uint32_t i = 0; i < vkctx.swapchain.imageCount; i++)
    {
        // Command buffer for post present barrier

        // Insert a post present image barrier to transform the image back to a
        // color attachment that our render pass can write to. We always use
        // undefined image layout as the source as it doesn't actually matter
        // what is done with the previous image contents

        VK_CHECK_RESULT(vkBeginCommandBuffer(vkctx.postPresentCmdBuffers[i],
                                             &cmdBufferBeginInfo));

        VkImageMemoryBarrier postPresentBarrier = { };
        postPresentBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        postPresentBarrier.pNext = NULL;
        postPresentBarrier.srcAccessMask = 0;
        postPresentBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        postPresentBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        postPresentBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        postPresentBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postPresentBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postPresentBarrier.subresourceRange =
                                     { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        postPresentBarrier.image = vkctx.swapchain.buffers[i].image;

        vkCmdPipelineBarrier(
            vkctx.postPresentCmdBuffers[i],
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0,
            0, nullptr,
            0, nullptr,
            1, &postPresentBarrier);

        VK_CHECK_RESULT(vkEndCommandBuffer(vkctx.postPresentCmdBuffers[i]));

        // Command buffer for pre present barrier

        // Submit a pre present image barrier to the queue.
        // Transforms the (framebuffer) image layout from color attachment to
        // present(khr) for presenting to the swap chain.

        VK_CHECK_RESULT(vkBeginCommandBuffer(vkctx.prePresentCmdBuffers[i],
                                             &cmdBufferBeginInfo));

        VkImageMemoryBarrier prePresentBarrier = { };
        prePresentBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        prePresentBarrier.pNext = NULL;
        prePresentBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        prePresentBarrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
        prePresentBarrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        prePresentBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        prePresentBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        prePresentBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        prePresentBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        prePresentBarrier.image = vkctx.swapchain.buffers[i].image;

        vkCmdPipelineBarrier(
            vkctx.prePresentCmdBuffers[i],
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0,
            0, nullptr, // No memory barriers,
            0, nullptr, // No buffer barriers,
            1, &prePresentBarrier);

        VK_CHECK_RESULT(vkEndCommandBuffer(vkctx.prePresentCmdBuffers[i]));
    }
    return true;
}


bool
VulkanAppSDL::prepareDescriptorLayout()
{
    return true;
}


bool
VulkanAppSDL::prepareRenderPass()
{
    VkAttachmentDescription attachments[2] = { };
      attachments[0].format = vkctx.swapchain.colorFormat;
      attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
      attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

      attachments[1].format = vkctx.depthBuffer.format;
      attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
      attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
      attachments[1].initialLayout =
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      attachments[1].finalLayout =
                     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    const VkAttachmentReference color_reference = {
        0,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    const VkAttachmentReference depth_reference = {
        1,
        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };
    const VkSubpassDescription subpass = {
        0,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        0,
        NULL,
        1,
        &color_reference,
        NULL,
        &depth_reference,
        0,
        NULL,
    };
    const VkRenderPassCreateInfo rp_info = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        NULL,
        0,
        2,
        attachments,
        1,
        &subpass,
        0,
        NULL,
    };
    U_ASSERT_ONLY VkResult err;

    err = vkCreateRenderPass(vkctx.device, &rp_info, NULL, &vkctx.renderPass);
    assert(!err);
    return true;
}


bool
VulkanAppSDL::createPipelineCache()
{
    VkPipelineCacheCreateInfo pipelineCacheCreateInfo = {};
    pipelineCacheCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    VK_CHECK_RESULT(vkCreatePipelineCache(vkctx.device,
                                          &pipelineCacheCreateInfo,
                                          nullptr, &vkctx.pipelineCache));
    return true;
}


bool
VulkanAppSDL::preparePipeline()
{
    return true;
}


bool
VulkanAppSDL::prepareDescriptorSet()
{
    return true;
}


bool
VulkanAppSDL::prepareFramebuffers()
{
    vkctx.createFramebuffers(w_width, w_height);
    return true;
}


void
VulkanAppSDL::flushInitialCommands()
{
    U_ASSERT_ONLY VkResult err;

    if (setupCmdBuffer == VK_NULL_HANDLE)
        return;

    err = vkEndCommandBuffer(setupCmdBuffer);
    assert(!err);

    const VkCommandBuffer cmd_bufs[] = { setupCmdBuffer };
    VkFence nullFence = VK_NULL_HANDLE;
    VkSubmitInfo sInfo;
    sInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    sInfo.pNext = NULL;
    sInfo.waitSemaphoreCount = 0;
    sInfo.pWaitSemaphores = NULL;
    sInfo.pWaitDstStageMask = NULL;
    sInfo.commandBufferCount = 1;
    sInfo.pCommandBuffers = cmd_bufs;
    sInfo.signalSemaphoreCount = 0;
    sInfo.pSignalSemaphores = NULL;

    err = vkQueueSubmit(vkctx.queue, 1, &sInfo, nullFence);
    assert(!err);

    err = vkQueueWaitIdle(vkctx.queue);
    assert(!err);

    vkFreeCommandBuffers(vkctx.device, vkctx.commandPool, 1, cmd_bufs);
    setupCmdBuffer = VK_NULL_HANDLE;

}


//----------------------------------------------------------------------
//  Window title and text overlay functions
//----------------------------------------------------------------------


void
VulkanAppSDL::setWindowTitle()
{
    if (!enableTextOverlay) {
        std::stringstream ss;
        std::string wt;

        ss << std::fixed << std::setprecision(2)
           << lastFrameTime << "ms (" << fpsCounter.lastFPS << " fps)" << " ";
        wt = ss.str();
        wt += appTitle;
        SDL_SetWindowTitle(pswMainWindow, wt.c_str());
    } else {
        SDL_SetWindowTitle(pswMainWindow, appTitle.c_str());
    }
}


void
VulkanAppSDL::prepareTextOverlay()
{
    if (enableTextOverlay) {
        // Load the text rendering shaders
        std::vector<VkPipelineShaderStageCreateInfo> shaderStages;
        VkPipelineShaderStageCreateInfo shaderStage;
        std::string filepath = getAssetPath() + "textoverlay.vert.spv";
        shaderStage = static_cast<VkPipelineShaderStageCreateInfo>(vkctx.loadShader(filepath, vk::ShaderStageFlagBits::eVertex));
        shaderStages.push_back(shaderStage);
        shaderModules.push_back(shaderStage.module);
        filepath = getAssetPath() + "textoverlay.frag.spv";
        shaderStage = static_cast<VkPipelineShaderStageCreateInfo>(vkctx.loadShader(filepath, vk::ShaderStageFlagBits::eFragment));
        shaderStages.push_back(shaderStage);
        shaderModules.push_back(shaderStage.module);

        VkRect2D safeRenderArea;  // Avoids any status area such as that on iPad.
        safeRenderArea.offset.x = safeRenderArea.offset.y = 0;
        safeRenderArea.extent.width = w_width;
        safeRenderArea.extent.height = w_height;
        SDL_Rect safeWindowArea;
        float pixelDensity = SDL_GetWindowPixelDensity(pswMainWindow);
        if (pixelDensity == 0.0f) pixelDensity = 1.0f;
        if (SDL_GetWindowSafeArea(pswMainWindow, &safeWindowArea)) {
            // safeWindowArea is in nebulous "window coordinates". pixelDensity is
            // the multiplier to convert to pixel size. If we want to make the text
            // larger for high DPI displays, it should be scaled by the value from
            // SDL_GetWindowDisplayScale.
            safeRenderArea.extent.width = (uint32_t)(safeWindowArea.w * pixelDensity);
            safeRenderArea.extent.height = (uint32_t)(safeWindowArea.h * pixelDensity);
            safeRenderArea.offset.x = (uint32_t)(safeWindowArea.x * pixelDensity);
            safeRenderArea.offset.y = (uint32_t)(safeWindowArea.y * pixelDensity);
        }
#if WORKAROUND_SDL_SAFE_AREA_BUGS
        // See resizeWindow for explanation. Here SDL returns the correct safe area.
        topBarHeight = safeRenderArea.offset.y;
        bottomBarHeight = w_height - safeRenderArea.offset.y - safeRenderArea.extent.height;
#endif

        textOverlay = new VulkanTextOverlay(
            vkctx.gpu,
            vkctx.device,
            vkctx.queue,
            vkctx.framebuffers,
            vkctx.swapchain.colorFormat,
            vkctx.depthBuffer.format,
            safeRenderArea,
            shaderStages
            );
        updateTextOverlay();
    }
}


void VulkanAppSDL::updateTextOverlay()
{
    if (!enableTextOverlay)
        return;

    float x = 10.0f, y = 5.0f;

    textOverlay->beginTextUpdate();

    textOverlay->addText(appTitle, x, y, VulkanTextOverlay::alignLeft);

    std::stringstream ss;
    ss << std::fixed << std::setprecision(2)
       << lastFrameTime << "ms (" << fpsCounter.lastFPS << " fps)";
    textOverlay->addText(ss.str(), x, y += 20.0f, VulkanTextOverlay::alignLeft);

    ss.str("");
    ss << vkctx.gpuProperties.deviceName << " with "
       << vkctx.gpuDriverProperties.driverName << " version "
       << vkctx.gpuDriverProperties.driverInfo;
    textOverlay->addText(ss.str(), x, y+=20.0f,
                         VulkanTextOverlay::alignLeft);

    // Leave a blank line between us and the derived class's text.
    getOverlayText(x, y+= 40.0f);

    textOverlay->endTextUpdate();
}


void VulkanAppSDL::getOverlayText(float /*xOffset*/, float /*yOffset*/)
{
    // Can be overriden in derived class
}


//----------------------------------------------------------------------
//  Utility functions
//----------------------------------------------------------------------

// @brief Find suitable depth format to use.
//
// All depth formats are optional. This finds a supported format with at
// least the required number of bits and without stencil, if possible and
// not required.
bool
VulkanAppSDL::getSupportedDepthFormat(vk::PhysicalDevice gpu,
                                      stencilRequirement requiredStencil,
                                      depthRequirement requiredDepth,
                                      vk::ImageTiling tiling,
                                      vk::Format& depthFormat,
                                      vk::ImageAspectFlags& aspectMask)
{
    struct depthFormatDescriptor {
        stencilRequirement stencil;
        depthRequirement depth;
        vk::Format vkformat;
    };
    std::vector<depthFormatDescriptor> depthFormats = {
      { eNoStencil, e16bits, vk::Format::eD16Unorm },
      { eStencil, e16bits, vk::Format::eD16UnormS8Uint },
      { eStencil, e24bits, vk::Format::eD24UnormS8Uint },
      { eNoStencil, e32bits, vk::Format::eD32Sfloat },
      { eStencil, e32bits, vk::Format::eD32SfloatS8Uint }
    };

    for (auto& format : depthFormats)
    {
        if (format.depth >= requiredDepth
            && format.stencil >= requiredStencil) {
            vk::FormatProperties formatProps;
            gpu.getFormatProperties(format.vkformat, &formatProps);
            // Format must support depth stencil attachment for tiling
            vk::FormatFeatureFlags features;
            if (tiling == vk::ImageTiling::eOptimal)
                features = formatProps.optimalTilingFeatures;
            else
                features = formatProps.linearTilingFeatures;
            if (features & vk::FormatFeatureFlagBits::eDepthStencilAttachment) {
                depthFormat = format.vkformat;
                if (format.stencil == eStencil)
                    aspectMask = vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil;
                else
                    aspectMask = vk::ImageAspectFlagBits::eDepth;
                return true;
            }
        }
    }
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, szName,
            "The VkPhysicalDevice does not support a suitable depth buffer.",
                                   NULL);
    return false;
}

void
VulkanAppSDL::setImageLayout(VkImage image, VkImageAspectFlags aspectMask,
        VkImageLayout old_image_layout,
        VkImageLayout new_image_layout,
        VkImageAspectFlags srcAccessMask)
{
    U_ASSERT_ONLY VkResult err;

    if (setupCmdBuffer == VK_NULL_HANDLE) {
        const VkCommandBufferAllocateInfo cbaInfo = {
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            NULL,
            vkctx.commandPool,
            VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            1,
        };

        err = vkAllocateCommandBuffers(vkctx.device, &cbaInfo,
                                       &setupCmdBuffer);
        assert(!err);

        VkCommandBufferInheritanceInfo cmdBufHInfo = { };
        cmdBufHInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
        cmdBufHInfo.pNext = NULL;
        cmdBufHInfo.renderPass = VK_NULL_HANDLE;
        cmdBufHInfo.subpass = 0;
        cmdBufHInfo.framebuffer = VK_NULL_HANDLE;
        cmdBufHInfo.occlusionQueryEnable = VK_FALSE;
        cmdBufHInfo.queryFlags = 0;
        cmdBufHInfo.pipelineStatistics = 0;

        VkCommandBufferBeginInfo cmdBufInfo = { };
        cmdBufInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        cmdBufInfo.pNext = NULL;
        cmdBufInfo.flags = 0;
        cmdBufInfo.pInheritanceInfo = &cmdBufHInfo;

        err = vkBeginCommandBuffer(setupCmdBuffer, &cmdBufInfo);
        assert(!err);
    }

    VkImageMemoryBarrier imageMemoryBarrier = { };
    imageMemoryBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageMemoryBarrier.pNext = NULL;
    imageMemoryBarrier.srcAccessMask = srcAccessMask;
    imageMemoryBarrier.dstAccessMask = 0;
    imageMemoryBarrier.oldLayout = old_image_layout;
    imageMemoryBarrier.newLayout = new_image_layout;
    imageMemoryBarrier.image = image;
    imageMemoryBarrier.subresourceRange.aspectMask = aspectMask;
    imageMemoryBarrier.subresourceRange.baseMipLevel = 0;
    imageMemoryBarrier.subresourceRange.levelCount = 1;
    imageMemoryBarrier.subresourceRange.baseArrayLayer = 0;
    imageMemoryBarrier.subresourceRange.layerCount = 1;

    VkPipelineStageFlags src_stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkPipelineStageFlags dest_stages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

    if (new_image_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        /* Make sure anything that was copying from this image has completed */
        imageMemoryBarrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    }

    if (new_image_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        imageMemoryBarrier.dstAccessMask =
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    }

    if (new_image_layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) {
        imageMemoryBarrier.dstAccessMask =
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }

    if (new_image_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        /* Make sure any Copy or CPU writes to image are flushed */
        imageMemoryBarrier.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
        dest_stages = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    }

    vkCmdPipelineBarrier(setupCmdBuffer, src_stages, dest_stages, 0, 0,
                         NULL, 0, NULL, 1, &imageMemoryBarrier);
} // setImageLayout


/*
 * @internal
 * @~English
 * @brief Check if all layer names specified in @p names can be
 *        found in the given layer properties.
 *
 * @return true if all layer names can be found, false otherwise.
 */
bool
VulkanAppSDL::checkLayers(uint32_t nameCount, const char **names,
                      uint32_t layerCount,
                      VkLayerProperties *layers)
{
    for (uint32_t i = 0; i < nameCount; i++) {
        bool found = 0;
        for (uint32_t j = 0; j < layerCount; j++) {
            if (!strcmp(names[i], layers[j].layerName)) {
                found = 1;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "Cannot find layer: %s\n", names[i]);
            return 0;
        }
    }
    return 1;
}


VKAPI_ATTR VkBool32 VKAPI_CALL
VulkanAppSDL::debugFunc(VkDebugReportFlagsEXT msgFlags,
                    VkDebugReportObjectTypeEXT objType,
                    uint64_t srcObject, size_t location, int32_t msgCode,
                    const char *pLayerPrefix, const char *pMsg,
                    void *pUserData)
{
    VulkanAppSDL* app = (VulkanAppSDL*)pUserData;
    return app->debugFunc(msgFlags, objType, srcObject, location, msgCode,
                          pLayerPrefix, pMsg);
}


VKAPI_ATTR VkBool32 VKAPI_CALL
VulkanAppSDL::debugFunc(VkDebugReportFlagsEXT msgFlags,
                    VkDebugReportObjectTypeEXT /*objType*/,
                    uint64_t /*srcObject*/, size_t /*location*/, int32_t msgCode,
                    const char *pLayerPrefix, const char *pMsg)
{

    std::string title = szName;
    std::string text(pMsg);
    std::string prefix("");
    std::stringstream message;
    uint32_t mbFlags = SDL_MESSAGEBOX_INFORMATION;

    // Errors may cause undefined behaviour or a crash.
    if (msgFlags & VK_DEBUG_REPORT_ERROR_BIT_EXT) {
        mbFlags = SDL_MESSAGEBOX_ERROR;
        prefix += "ERROR:";
    }
    // Warnings indicate use of Vulkan that may expose an app bug
    if (msgFlags & VK_DEBUG_REPORT_WARNING_BIT_EXT) {
        // We know that we're submitting queues without fences, ignore this
        // warning
        // XXX Check this
        if (strstr(pMsg,
                   "vkQueueSubmit parameter, VkFence fence, is null pointer")) {
            return false;
        }
        mbFlags = SDL_MESSAGEBOX_WARNING;
        prefix += "WARNING:";
    }
    // Performance warnings indicate sub-optimal usage of the API
    if (msgFlags & VK_DEBUG_REPORT_PERFORMANCE_WARNING_BIT_EXT)
    {
        mbFlags = SDL_MESSAGEBOX_WARNING;
        prefix += "PERFORMANCE:";
    };
    // Information that may be handy during debugging.
    if (msgFlags & VK_DEBUG_REPORT_INFORMATION_BIT_EXT)
    {
        mbFlags = SDL_MESSAGEBOX_INFORMATION;
        prefix += "INFO:";
    }
    // Diagnostic info from the Vulkan loader and layers.
#if 0
    // Usually not helpful in terms of API usage, but may help to debug layer
    // and loader problems
    if (msgFlags & VK_DEBUG_REPORT_DEBUG_BIT_EXT)
    {
        mbFlags = SDL_MESSAGEBOX_INFORMATION;
        prefix += "DEBUG:";
    }
#endif
    message << prefix << " [" << pLayerPrefix << "] Code "
            << std::showbase << std::internal << std::setfill('0') << std::hex
            << std::setw(8) << msgCode << ": " << std::endl << text;

    title += " Debug Report";
    if (showDebugReport(mbFlags, title, message.str(), prepared)) {
        SDL_Event sdlevent;
        sdlevent.type = SDL_EVENT_QUIT;
        sdlevent.quit.timestamp = SDL_GetTicks();

        (void)SDL_PushEvent(&sdlevent);
    }

    /*
     * false indicates that layer should not bail-out of an
     * API call that had validation failures. This may mean that the
     * app dies inside the driver due to invalid parameter(s).
     * That's what would happen without validation layers, so we'll
     * keep that behavior here.
     */
    return false;
}


std::string&
VulkanAppSDL::wrapText(std::string& source, size_t width,
                       const std::string& whitespace)
{
    if (source.length() <= width)
        return source;

    // Find the longest "word" and possibly set @a width to that. The
    // message box width is set from the longest line and many of
    // the debug messages contain a long URL reference which could
    // easily be wider than @a width.
    size_t ws = source.find_first_not_of(whitespace);
    size_t we = 0;
    size_t maxWordLength = 0;
    for (; ws < source.length(); ws = we + 1) {
        size_t wl;
        we = source.find_first_of(whitespace, ws);
        if (we == std::string::npos) we = source.length();
        wl = we - ws;
        if (wl > maxWordLength) maxWordLength = wl;
    }
    if (maxWordLength > width)
        width = maxWordLength;

    // If the string is one long word, nothing further to do.
    if (source.length() == width)
        return source;

    size_t  endPos = width, startPos = 0;
    while (startPos < source.length())
    {
        size_t  breakPos, sizeToElim;

        endPos = source.find_last_of(whitespace, endPos);
        if (endPos == std::string::npos)
            break;
        if (endPos > startPos) {
            breakPos = source.find_last_not_of(whitespace, endPos) + 1;
            if (breakPos == std::string::npos)
                break;
            endPos = source.find_first_not_of(whitespace, ++endPos);
            sizeToElim = endPos - breakPos;
            source.replace( breakPos, sizeToElim , "\n");
            startPos = endPos;
        } else { // have to tolerate a long line
            startPos += width;
        }
        endPos += width;
    }
    return source;
}


uint32_t
VulkanAppSDL::showDebugReport(uint32_t mbFlags, const std::string title,
                              std::string message, bool enableAbort)
{
    const SDL_MessageBoxButtonData buttons[] = {
        /* .flags, .buttonid, .text */
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Continue" },
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, "Abort" },
    };
#if 0
    const SDL_MessageBoxColorScheme colorScheme = {
        { /* .colors (.r, .g, .b) */
            /* [SDL_MESSAGEBOX_COLOR_BACKGROUND] */
            { 255,   0,   0 },
            /* [SDL_MESSAGEBOX_COLOR_TEXT] */
            {   0, 255,   0 },
            /* [SDL_MESSAGEBOX_COLOR_BUTTON_BORDER] */
            { 255, 255,   0 },
            /* [SDL_MESSAGEBOX_COLOR_BUTTON_BACKGROUND] */
            {   0,   0, 255 },
            /* [SDL_MESSAGEBOX_COLOR_BUTTON_SELECTED] */
            { 255,   0, 255 }
        }
    };
#endif
    wrapText(message, 70, " \t\r");
    const SDL_MessageBoxData messageboxdata = {
        mbFlags,                                            // .flags
        NULL,                                               // .window
        title.c_str(),                                      // .title
        message.c_str(),                                    // .message
        (int)(enableAbort ? SDL_arraysize(buttons) : 1),    // .numbuttons
        buttons,                                            // .buttons
        NULL //&colorScheme                                     // .colorScheme
    };
    int buttonid;
    if (!SDL_ShowMessageBox(&messageboxdata, &buttonid)) {
        SDL_Log("error displaying message box");
        return 0;
    }
    if (buttonid == -1) {
        SDL_Log("no selection");
        return 0;
    } else {
        return buttonid;
    }
}

#if SDL_PLATFORM_WINDOWS
    // Windows specific code to use icon in module
    #define WIN32_LEAN_AND_MEAN
    #include <Windows.h>
void setWindowsIcon(SDL_Window *sdlWindow) {
    HINSTANCE handle = ::GetModuleHandle(nullptr);
    // Identify icon by name rather than IDI_ macro to avoid having to
    // include application's resource.h.
    HICON icon = ::LoadIcon(handle, "MAIN_ICON");  // MAKEINTRESOURCE(IDI_ICON1));
    if (icon != nullptr) {
        HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(sdlWindow),
                                                 SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        if (hwnd) {
            ::SetClassLongPtr(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(icon));
        }
    }
}
#endif

