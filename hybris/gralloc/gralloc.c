#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <fcntl.h>
/*
 * Copyright (c) 2018-2022 Jolla Ltd.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */

#ifndef ANDROID_BUILD
#include <android-config.h>
#endif
#include <stdlib.h>

#include <hardware/hardware.h>

#include <hardware/gralloc.h>
#if HAS_GRALLOC1_HEADER
#include <hybris/grallocusage/GrallocUsageConversion.h>
#include <hardware/gralloc1.h>
#endif
#include <hardware/fb.h>

#ifdef ANDROID_BUILD
#include "hybris-gralloc.h"
#else
#include <hybris/gralloc/gralloc.h>
#include <hybris/ui/ui.h>
#include <hybris/common/binding.h>
#endif

#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <assert.h>

#include <dlfcn.h>
#include "logging.h"

static int version = -1;
static hw_module_t *gralloc_hardware_module = NULL;

static framebuffer_device_t *framebuffer_device = NULL;
static gralloc_module_t *gralloc0_module;
static alloc_device_t *gralloc0_alloc;

#if HAS_GRALLOC1_HEADER
static gralloc1_device_t *gralloc1_device = NULL;
static int gralloc1_release_implies_delete = 0;
static GRALLOC1_PFN_CREATE_DESCRIPTOR gralloc1_create_descriptor = NULL;
static GRALLOC1_PFN_DESTROY_DESCRIPTOR gralloc1_destroy_descriptor = NULL;
static GRALLOC1_PFN_SET_CONSUMER_USAGE gralloc1_set_consumer_usage = NULL;
static GRALLOC1_PFN_SET_DIMENSIONS gralloc1_set_dimensions = NULL;
static GRALLOC1_PFN_SET_FORMAT gralloc1_set_format = NULL;
static GRALLOC1_PFN_SET_PRODUCER_USAGE gralloc1_set_producer_usage = NULL;
static GRALLOC1_PFN_GET_BACKING_STORE gralloc1_get_backing_store = NULL;
static GRALLOC1_PFN_GET_CONSUMER_USAGE gralloc1_get_consumer_usage = NULL;
static GRALLOC1_PFN_GET_DIMENSIONS gralloc1_get_dimensions = NULL;
static GRALLOC1_PFN_GET_FORMAT gralloc1_get_format = NULL;
static GRALLOC1_PFN_GET_PRODUCER_USAGE gralloc1_get_producer_usage = NULL;
static GRALLOC1_PFN_GET_STRIDE gralloc1_get_stride = NULL;
static GRALLOC1_PFN_ALLOCATE gralloc1_allocate = NULL;
static GRALLOC1_PFN_RETAIN gralloc1_retain = NULL;
static GRALLOC1_PFN_RELEASE gralloc1_release = NULL;
static GRALLOC1_PFN_GET_NUM_FLEX_PLANES gralloc1_get_num_flex_planes = NULL;
static GRALLOC1_PFN_LOCK gralloc1_lock = NULL;
static GRALLOC1_PFN_LOCK_FLEX gralloc1_lock_flex = NULL;
static GRALLOC1_PFN_UNLOCK gralloc1_unlock = NULL;
#ifdef GRALLOC1_PFN_SET_LAYER_COUNT
static GRALLOC1_PFN_SET_LAYER_COUNT gralloc1_set_layer_count = NULL;
static GRALLOC1_PFN_GET_LAYER_COUNT gralloc1_get_layer_count = NULL;
#endif

static void gralloc1_init(void);
#endif

// simple macros to make sure the code is only compiled if we actually have the
// header to be able to compile it.
// we could also use Gralloc1On0Adapter, but that would mean we need to import
// headers and cpp files from android 8, which may not compile against older
// android trees.
#if HAS_GRALLOC1_HEADER
#define GRALLOC0(code) (version == 0) { code }
#define GRALLOC1(code) (version == 1) { code }
#else
#define GRALLOC0(code) (version == 0) { code }
#define GRALLOC1(code) (0) {}
#endif

#if ANDROID_VERSION_MAJOR>=10
#define GRALLOC_COMPAT(code) (version == 2) { code }
#else
#define GRALLOC_COMPAT(code) (0) {}
#endif

#define NO_GRALLOC { fprintf(stderr, "%s:%d: called gralloc method without gralloc loaded\n", __func__, __LINE__); assert(NULL); }

void hybris_gralloc_deinitialize(void);

void hybris_gralloc_initialize(int framebuffer)
{
    int forced_version = -1;
    const char *force = getenv("HYBRIS_GRALLOC_VERSION");

    if (force != NULL && *force != '\0')
        forced_version = atoi(force);

    if (version == -1) {
#if ANDROID_VERSION_MAJOR>=10
        if (forced_version == -1)
            hybris_ui_initialize();
        if (forced_version == -1 &&
            hybris_ui_check_for_symbol("graphic_buffer_allocator_allocate")) {
            version = 2;
        } else
#endif
        if (hw_get_module(GRALLOC_HARDWARE_MODULE_ID, (const struct hw_module_t **)&gralloc_hardware_module) == 0) {
#if HAS_GRALLOC1_HEADER
            uint8_t majorVersion = (gralloc_hardware_module->module_api_version >> 8) & 0xFF;
            if ((forced_version != 0) && (majorVersion == 1) && (gralloc1_open(gralloc_hardware_module, &gralloc1_device) == 0) && (gralloc1_device != NULL)) {
                // success
                gralloc1_init();
                version = 1;
                atexit(hybris_gralloc_deinitialize);
            } else
#endif
            if (framebuffer) {
                if (framebuffer_open(gralloc_hardware_module, &framebuffer_device) == 0) {
                    if ((gralloc_open(gralloc_hardware_module, &gralloc0_alloc) == 0) && gralloc0_alloc != NULL) {
                        // success
                        gralloc0_module = (struct gralloc_module_t*)gralloc_hardware_module;
                        version = 0;
                        atexit(hybris_gralloc_deinitialize);
                    } else {
                        fprintf(stderr, "failed to open the gralloc 0 module (framebuffer was requested therefore defaulted to version 0)\n");
                        assert(NULL);
                    }
                } else {
                    fprintf(stderr, "failed to open the framebuffer module\n");
                    assert(NULL);
                }
            } else
            if ((gralloc_open(gralloc_hardware_module, &gralloc0_alloc) == 0) && gralloc0_alloc != NULL) {
                // success
                gralloc0_module = (struct gralloc_module_t*)gralloc_hardware_module;
                version = 0;
                atexit(hybris_gralloc_deinitialize);
            } else {
                // fail
                framebuffer_device = NULL;
#if HAS_GRALLOC1_HEADER
                gralloc1_device = NULL;
#endif
                version = -2;
                fprintf(stderr, "failed to open gralloc module with both version 0 and 1 methods\n");
                hybris_gralloc_deinitialize();
                assert(NULL);
            }
        } else {
            fprintf(stderr, "failed to find/load gralloc module\n");
            assert(NULL);
        }
    } else {
        TRACE("hybris gralloc module has been already initialized\n");
    }

}

void hybris_gralloc_deinitialize(void)
{
    if (framebuffer_device) framebuffer_close(framebuffer_device);
    framebuffer_device = NULL;

    if (gralloc0_alloc) gralloc_close(gralloc0_alloc);
    gralloc0_alloc = NULL;

#if HAS_GRALLOC1_HEADER
    if (gralloc1_device) gralloc1_close(gralloc1_device);
    gralloc1_device = NULL;
#endif

#ifdef ANDROID_BUILD
    if (gralloc_hardware_module) dlclose(gralloc_hardware_module->dso);
#else
    if (gralloc_hardware_module) android_dlclose(gralloc_hardware_module->dso);
#endif
    gralloc_hardware_module = NULL;
}

#if HAS_GRALLOC1_HEADER
static void gralloc1_init(void)
{
    uint32_t count = 0;
    gralloc1_device->getCapabilities(gralloc1_device, &count, NULL);

    if (count >= 1) {
        int32_t i;
        int32_t *gralloc1_capabilities = (int32_t*)malloc(sizeof(int32_t) * count);

        gralloc1_device->getCapabilities(gralloc1_device, &count, gralloc1_capabilities);

        // currently the only one that affects us/interests us is release imply delete.
        for (i = 0; i < count; i++) {
#if ANDROID_VERSION_MAJOR >= 8
            if (gralloc1_capabilities[i] == GRALLOC1_CAPABILITY_RELEASE_IMPLY_DELETE) {
                gralloc1_release_implies_delete = 1;
            }
#endif
        }

        free(gralloc1_capabilities);
    }

    gralloc1_create_descriptor = (GRALLOC1_PFN_CREATE_DESCRIPTOR)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_CREATE_DESCRIPTOR);
    gralloc1_destroy_descriptor = (GRALLOC1_PFN_DESTROY_DESCRIPTOR)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_DESTROY_DESCRIPTOR);
    gralloc1_set_consumer_usage = (GRALLOC1_PFN_SET_CONSUMER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_CONSUMER_USAGE);
    gralloc1_set_dimensions = (GRALLOC1_PFN_SET_DIMENSIONS)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_DIMENSIONS);
    gralloc1_set_format = (GRALLOC1_PFN_SET_FORMAT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_FORMAT);
    gralloc1_set_producer_usage = (GRALLOC1_PFN_SET_PRODUCER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_PRODUCER_USAGE);
    gralloc1_get_backing_store = (GRALLOC1_PFN_GET_BACKING_STORE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_BACKING_STORE);
    gralloc1_get_consumer_usage = (GRALLOC1_PFN_GET_CONSUMER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_CONSUMER_USAGE);
    gralloc1_get_dimensions = (GRALLOC1_PFN_GET_DIMENSIONS)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_DIMENSIONS);
    gralloc1_get_format = (GRALLOC1_PFN_GET_FORMAT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_FORMAT);
    gralloc1_get_producer_usage = (GRALLOC1_PFN_GET_PRODUCER_USAGE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_PRODUCER_USAGE);
    gralloc1_get_stride = (GRALLOC1_PFN_GET_STRIDE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_STRIDE);
    gralloc1_allocate = (GRALLOC1_PFN_ALLOCATE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_ALLOCATE);
    gralloc1_retain = (GRALLOC1_PFN_RETAIN)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_RETAIN);
    gralloc1_release = (GRALLOC1_PFN_RELEASE)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_RELEASE);
    gralloc1_get_num_flex_planes = (GRALLOC1_PFN_GET_NUM_FLEX_PLANES)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_NUM_FLEX_PLANES);
    gralloc1_lock = (GRALLOC1_PFN_LOCK)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_LOCK);
    gralloc1_lock_flex = (GRALLOC1_PFN_LOCK_FLEX)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_LOCK_FLEX);
    gralloc1_unlock = (GRALLOC1_PFN_UNLOCK)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_UNLOCK);
#ifdef GRALLOC1_PFN_SET_LAYER_COUNT
    gralloc1_set_layer_count = (GRALLOC1_PFN_SET_LAYER_COUNT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_SET_LAYER_COUNT);
    gralloc1_get_layer_count = (GRALLOC1_PFN_GET_LAYER_COUNT)gralloc1_device->getFunction(gralloc1_device, GRALLOC1_FUNCTION_GET_LAYER_COUNT);
#endif
}
#endif

int hybris_gralloc_release(buffer_handle_t handle, int was_allocated)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        if (was_allocated) {
            ret = graphic_buffer_allocator_free(handle);
        } else {
            ret = graphic_buffer_mapper_free_buffer(handle);
        }
    ) else if GRALLOC1(
        ret = gralloc1_release(gralloc1_device, handle);

        // this needs to happen if the last reference is gone, this function is
        // only called in such cases.
        if (!gralloc1_release_implies_delete) {
            native_handle_close((native_handle_t*)handle);
            native_handle_delete((native_handle_t*)handle);
        }
    ) else if GRALLOC0(
        if (was_allocated) {
            ret = gralloc0_alloc->free(gralloc0_alloc, handle);
        } else {
            ret = gralloc0_module->unregisterBuffer(gralloc0_module, handle);

            // this needs to happen if the last reference is gone, this function is
            // only called in such cases.
            native_handle_close((native_handle_t*)handle);
            native_handle_delete((native_handle_t*)handle);
        }
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_import_buffer(buffer_handle_t raw_handle, buffer_handle_t* out_handle)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_mapper_import_buffer_no_size(raw_handle, out_handle);
    ) else {
        // clone input buffer first when using gralloc 1 or 0
        // to keep same ownership semantics with HIDL HAL
        buffer_handle_t handle = NULL;
        handle = native_handle_clone((native_handle_t*)raw_handle);
        if (!handle)
            return -ENOSYS;

        ret = hybris_gralloc_retain(handle);
        *out_handle = handle;
    }

    return ret;
}

int hybris_gralloc_retain(buffer_handle_t handle)
{
    int ret = -ENOSYS;

    if GRALLOC1(
        ret = gralloc1_retain(gralloc1_device, handle);
    ) else if GRALLOC0(
        ret = gralloc0_module->registerBuffer(gralloc0_module, handle);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_allocate(int width, int height, int format, int usage, buffer_handle_t *handle_ptr, uint32_t *stride_ptr)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_allocator_allocate(width, height, format, 1 /*layerCount*/, usage,
                                                handle_ptr, stride_ptr, 0 /*graphicBufferId*/, "hybris-gralloc");
    ) else if GRALLOC1(
        gralloc1_buffer_descriptor_t desc;
        uint64_t producer_usage;
        uint64_t consumer_usage;

        android_convertGralloc0To1Usage(usage, &producer_usage, &consumer_usage);

        // create temporary description (descriptor) of buffer to allocate
        ret = gralloc1_create_descriptor(gralloc1_device, &desc);
        ret |= gralloc1_set_dimensions(gralloc1_device, desc, width, height);
        ret |= gralloc1_set_consumer_usage(gralloc1_device, desc, consumer_usage);
        ret |= gralloc1_set_producer_usage(gralloc1_device, desc, producer_usage);
        ret |= gralloc1_set_format(gralloc1_device, desc, format);

        // actual allocation
        ret |= gralloc1_allocate(gralloc1_device, 1, &desc, handle_ptr);

        // get stride and release temporary descriptor
        ret |= gralloc1_get_stride(gralloc1_device, *handle_ptr, stride_ptr);
        ret |= gralloc1_destroy_descriptor(gralloc1_device, desc);
    ) else if GRALLOC0(
        ret = gralloc0_alloc->alloc(gralloc0_alloc,
                                    width, height, format, usage,
                                    handle_ptr, (int*)stride_ptr);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_lock(buffer_handle_t handle, int usage, int l, int t, int w, int h, void **vaddr)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ARect bounds;
        int32_t outBytesPerPixel;
        int32_t outBytesPerStride;

        bounds.left = l;
        bounds.top = t;
        bounds.right = l + w;
        bounds.bottom = t + h;

        ret = graphic_buffer_mapper_lock(handle, usage, &bounds,
                                         vaddr, &outBytesPerPixel, &outBytesPerStride);
    ) else if GRALLOC1(
        uint64_t producer_usage;
        uint64_t consumer_usage;
        gralloc1_rect_t access_region;

        access_region.left = l;
        access_region.top = t;
        access_region.width = w;
        access_region.height = h;

        android_convertGralloc0To1Usage(usage, &producer_usage, &consumer_usage);

        ret = gralloc1_lock(gralloc1_device, handle, producer_usage, consumer_usage, &access_region, vaddr, -1);
    ) else if GRALLOC0(
        ret = gralloc0_module->lock(gralloc0_module, handle, usage, l, t, w, h, vaddr);
    ) else NO_GRALLOC

    return ret;
}

int hybris_gralloc_unlock(buffer_handle_t handle)
{
    int ret = -ENOSYS;

    if GRALLOC_COMPAT(
        ret = graphic_buffer_mapper_unlock(handle);
    ) else if GRALLOC1(
        int releaseFence = 0;
        ret = gralloc1_unlock(gralloc1_device, handle, &releaseFence);
        close(releaseFence);
    ) else if GRALLOC0(
        ret = gralloc0_module->unlock(gralloc0_module, handle);
    ) else NO_GRALLOC

    return ret;
}

// Linux fbdev fallback when framebuffer_device is NULL (Android 8+ Treble)
static int _fb_fd = -1;
static struct fb_var_screeninfo _fb_var;
static struct fb_fix_screeninfo _fb_fix;
static void *_fb_mmap_ptr = MAP_FAILED;

static void _ensure_fb0(void)
{
    if (_fb_fd < 0) {
        _fb_fd = open("/dev/fb0", O_RDWR);
        if (_fb_fd >= 0) {
            if (ioctl(_fb_fd, FBIOGET_VSCREENINFO, &_fb_var) == 0 &&
                ioctl(_fb_fd, FBIOGET_FSCREENINFO, &_fb_fix) == 0) {
                _fb_mmap_ptr = mmap(NULL, _fb_fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, _fb_fd, 0);
            }
        }
    }
}

int hybris_gralloc_fbdev_format(void)
{
    if (framebuffer_device)
        return framebuffer_device->format;
    return HAL_PIXEL_FORMAT_RGBA_8888;
}

int hybris_gralloc_fbdev_framebuffer_count(void)
{
    if (framebuffer_device)
        return framebuffer_device->numFramebuffers;
    return 2;
}

int hybris_gralloc_fbdev_setSwapInterval(int interval)
{
    if (framebuffer_device)
        return framebuffer_device->setSwapInterval(framebuffer_device, interval);
    return 0;
}

int hybris_gralloc_fbdev_width(void)
{
    if (framebuffer_device)
        return framebuffer_device->width;
    _ensure_fb0();
    return (_fb_fd >= 0) ? _fb_var.xres : 720;
}

int hybris_gralloc_fbdev_height(void)
{
    if (framebuffer_device)
        return framebuffer_device->height;
    _ensure_fb0();
    return (_fb_fd >= 0) ? _fb_var.yres : 1600;
}

int hybris_gralloc_fbdev_post(buffer_handle_t handle)
{
    if (framebuffer_device)
        return framebuffer_device->post(framebuffer_device, handle);

    _ensure_fb0();
    if (_fb_mmap_ptr == MAP_FAILED || _fb_fd < 0)
        return -1;

    void *vaddr_buf[16];
    memset(vaddr_buf, 0x55, sizeof(vaddr_buf));
    int w = _fb_var.xres;
    int h = _fb_var.yres;
    int ret = hybris_gralloc_lock(handle,
        GRALLOC_USAGE_SW_READ_OFTEN | GRALLOC_USAGE_SW_WRITE_OFTEN,
        0, 0, w, h, (void **)&vaddr_buf[0]);
    void *vaddr = vaddr_buf[0];

    if (ret == 0 && vaddr) {
        size_t copy_size = _fb_fix.line_length * h;
        if (copy_size > _fb_fix.smem_len)
            copy_size = _fb_fix.smem_len;
        memcpy(_fb_mmap_ptr, vaddr, copy_size);
        hybris_gralloc_unlock(handle);
        ioctl(_fb_fd, FBIOPAN_DISPLAY, &_fb_var);
        return 0;
    }
    return ret;
}
