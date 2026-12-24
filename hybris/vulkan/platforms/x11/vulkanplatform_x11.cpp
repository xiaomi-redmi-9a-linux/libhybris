#include <android-config.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <vector>

#define WANT_X11 1
#define VK_USE_PLATFORM_ANDROID_KHR 1
#define VK_USE_PLATFORM_XCB_KHR 1
#define VK_USE_PLATFORM_XLIB_KHR 1

#include "ws.h"
extern "C" {
#include <vulkanplatformcommon.h>
}
#include <vulkanhybris.h>
#include <vulkan/vulkan.h>
#include <X11/Xlib-xcb.h>
#include <hybris/gralloc/gralloc.h>
#include "x11_window.h"

static bool init_done = false;
static std::map<VkSurfaceKHR, X11NativeWindow *> _surface_window_map;

static VkResult (*_vkCreateAndroidSurfaceKHR)(VkInstance, const VkAndroidSurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *) = NULL;
static void (*_vkDestroySurfaceKHR)(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks *) = NULL;
static VkResult (*_vkEnumerateInstanceExtensionProperties)(const char *, uint32_t *, VkExtensionProperties *) = NULL;
static VkResult (*_vkCreateInstance)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *) = NULL;
static PFN_vkVoidFunction (*_vkGetInstanceProcAddr)(VkInstance, const char *) = NULL;

static void x11ws_init_module(struct ws_vulkan_interface *vulkan_iface)
{
    if (init_done)
        return;
    hybris_gralloc_initialize(0);
    vulkanplatformcommon_init(vulkan_iface);
    init_done = true;
}

static VkResult x11ws_vkEnumerateInstanceExtensionProperties(const char *pLayerName, uint32_t *pPropertyCount, VkExtensionProperties *pProperties)
{
    if (_vkEnumerateInstanceExtensionProperties == NULL) {
        _vkEnumerateInstanceExtensionProperties = (VkResult (*)(const char *, uint32_t *, VkExtensionProperties *))
            (*_vkGetInstanceProcAddr)(NULL, "vkEnumerateInstanceExtensionProperties");
    }

    if (pProperties == NULL) {
        uint32_t base = 0;
        VkResult res = (*_vkEnumerateInstanceExtensionProperties)(pLayerName, &base, NULL);
        if (res == VK_SUCCESS)
            *pPropertyCount = base + 2;
        return res;
    }

    uint32_t base = 0;
    VkResult res = (*_vkEnumerateInstanceExtensionProperties)(pLayerName, &base, NULL);
    if (res != VK_SUCCESS)
        return res;

    std::vector<VkExtensionProperties> all(base + 2);
    uint32_t got = base;
    res = (*_vkEnumerateInstanceExtensionProperties)(pLayerName, &got, all.data());
    if (res != VK_SUCCESS && res != VK_INCOMPLETE)
        return res;

    all.resize(got);
    VkExtensionProperties xcb_ext{};
    strncpy(xcb_ext.extensionName, VK_KHR_XCB_SURFACE_EXTENSION_NAME, VK_MAX_EXTENSION_NAME_SIZE);
    xcb_ext.specVersion = 6;
    VkExtensionProperties xlib_ext{};
    strncpy(xlib_ext.extensionName, VK_KHR_XLIB_SURFACE_EXTENSION_NAME, VK_MAX_EXTENSION_NAME_SIZE);
    xlib_ext.specVersion = 6;
    all.push_back(xcb_ext);
    all.push_back(xlib_ext);

    uint32_t to_copy = *pPropertyCount < (uint32_t)all.size() ? *pPropertyCount : (uint32_t)all.size();
    for (uint32_t i = 0; i < to_copy; i++)
        pProperties[i] = all[i];
    *pPropertyCount = to_copy;
    return (to_copy < (uint32_t)all.size()) ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult x11ws_vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkInstance *pInstance)
{
    if (_vkCreateInstance == NULL) {
        _vkCreateInstance = (VkResult (*)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *))
            (*_vkGetInstanceProcAddr)(NULL, "vkCreateInstance");
    }

    std::vector<const char *> exts;
    bool has_android = false;
    bool need_android = false;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
        const char *name = pCreateInfo->ppEnabledExtensionNames[i];
        if (strcmp(name, VK_KHR_XCB_SURFACE_EXTENSION_NAME) == 0 ||
            strcmp(name, VK_KHR_XLIB_SURFACE_EXTENSION_NAME) == 0) {
            need_android = true;
        } else {
            if (strcmp(name, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME) == 0)
                has_android = true;
            exts.push_back(name);
        }
    }
    if (need_android && !has_android)
        exts.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);

    VkInstanceCreateInfo ci = *pCreateInfo;
    ci.enabledExtensionCount = (uint32_t)exts.size();
    ci.ppEnabledExtensionNames = exts.empty() ? NULL : exts.data();
    return (*_vkCreateInstance)(&ci, pAllocator, pInstance);
}

static VkResult create_x11_surface(VkInstance instance, xcb_connection_t *conn, xcb_window_t win,
                                   const VkAllocationCallbacks *pAllocator, VkSurfaceKHR *pSurface)
{
    if (_vkCreateAndroidSurfaceKHR == NULL) {
        _vkCreateAndroidSurfaceKHR = (VkResult (*)(VkInstance, const VkAndroidSurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *))
            (*_vkGetInstanceProcAddr)(instance, "vkCreateAndroidSurfaceKHR");
    }
    if (_vkCreateAndroidSurfaceKHR == NULL)
        return VK_ERROR_EXTENSION_NOT_PRESENT;

    X11NativeWindow *nw = new X11NativeWindow(conn, win);
    nw->common.incRef(&nw->common);
    VkAndroidSurfaceCreateInfoKHR aci{};
    aci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    aci.window = static_cast<ANativeWindow *>(nw);

    VkResult res = (*_vkCreateAndroidSurfaceKHR)(instance, &aci, pAllocator, pSurface);
    if (res == VK_SUCCESS) {
        _surface_window_map[*pSurface] = nw;
    } else {
        nw->common.decRef(&nw->common);
    }
    return res;
}

static VkResult x11ws_vkCreateXcbSurfaceKHR(VkInstance instance, const VkXcbSurfaceCreateInfoKHR *pCreateInfo,
                                            const VkAllocationCallbacks *pAllocator, VkSurfaceKHR *pSurface)
{
    return create_x11_surface(instance, pCreateInfo->connection, pCreateInfo->window, pAllocator, pSurface);
}

static VkBool32 x11ws_vkGetPhysicalDeviceXcbPresentationSupportKHR(VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
                                                                   xcb_connection_t *connection, xcb_visualid_t visual_id)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)connection;
    (void)visual_id;
    return VK_TRUE;
}

static VkResult x11ws_vkCreateXlibSurfaceKHR(VkInstance instance, const VkXlibSurfaceCreateInfoKHR *pCreateInfo,
                                             const VkAllocationCallbacks *pAllocator, VkSurfaceKHR *pSurface)
{
    xcb_connection_t *conn = XGetXCBConnection(pCreateInfo->dpy);
    return create_x11_surface(instance, conn, (xcb_window_t)pCreateInfo->window, pAllocator, pSurface);
}

static VkBool32 x11ws_vkGetPhysicalDeviceXlibPresentationSupportKHR(VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex,
                                                                    Display *dpy, VisualID visualID)
{
    (void)physicalDevice;
    (void)queueFamilyIndex;
    (void)dpy;
    (void)visualID;
    return VK_TRUE;
}

static void x11ws_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *pAllocator)
{
    if (_vkDestroySurfaceKHR == NULL) {
        _vkDestroySurfaceKHR = (void (*)(VkInstance, VkSurfaceKHR, const VkAllocationCallbacks *))
            (*_vkGetInstanceProcAddr)(instance, "vkDestroySurfaceKHR");
    }
    if (_vkDestroySurfaceKHR != NULL)
        (*_vkDestroySurfaceKHR)(instance, surface, pAllocator);

    std::map<VkSurfaceKHR, X11NativeWindow *>::iterator it = _surface_window_map.find(surface);
    if (it != _surface_window_map.end()) {
        X11NativeWindow *nw = it->second;
        _surface_window_map.erase(it);
        nw->common.decRef(&nw->common);
    }
}

static void x11ws_vkSetInstanceProcAddrFunc(PFN_vkVoidFunction addr)
{
    if (_vkGetInstanceProcAddr == NULL)
        _vkGetInstanceProcAddr = (PFN_vkVoidFunction (*)(VkInstance, const char *))addr;
}

extern "C" struct ws_module ws_module_info = {
    x11ws_init_module,
    x11ws_vkEnumerateInstanceExtensionProperties,
    x11ws_vkCreateInstance,
    x11ws_vkDestroySurfaceKHR,
    x11ws_vkCreateXcbSurfaceKHR,
    x11ws_vkGetPhysicalDeviceXcbPresentationSupportKHR,
    x11ws_vkCreateXlibSurfaceKHR,
    x11ws_vkGetPhysicalDeviceXlibPresentationSupportKHR,
    x11ws_vkSetInstanceProcAddrFunc,
};
