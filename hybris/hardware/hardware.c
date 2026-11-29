/*
 * Copyright (c) 2012 Simon Busch <morphis@gravedo.de>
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

#include <dlfcn.h>
#include <stddef.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <hardware/hardware.h>
#include <hybris/common/binding.h>

#pragma GCC visibility push(hidden)
HYBRIS_LIBRARY_INITIALIZE(hardware, "libhardware.so");
#pragma GCC visibility pop

/*
 * Android 16 libhardware.so routes /vendor/lib64/hw HALs through
 * android_load_sphal_library().  libhybris does not expose a "sphal" linker
 * namespace, and its hw_get_module("hwcomposer") discovery returns -ENOENT
 * even though the HAL itself loads through the Android linker.  Keep the
 * normal path first, except for hwcomposer/gralloc where Android 16 discovery
 * either fails or selects a generic HAL that cannot allocate MediaTek GPU
 * buffers.  For those two IDs the device-specific HAL is preferred directly.
 */
static int hybris_hwcomposer_fallback(const struct hw_module_t **module)
{
	static const char *paths[] = {
		"/vendor/lib64/hw/hwcomposer.mt6765.so",
		"/system/lib64/hw/hwcomposer.mt6765.so",
		"/vendor/lib64/hw/hwcomposer.default.so",
		"/system/lib64/hw/hwcomposer.default.so",
	};
	static void *handles[sizeof(paths) / sizeof(paths[0])];
	size_t i;

	if (module == NULL)
		return -EINVAL;

	for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
		void *hmi;

		if (handles[i] == NULL) {
			(void) android_dlerror();
			handles[i] = android_dlopen(paths[i], RTLD_NOW);
			if (handles[i] == NULL)
				continue;
		}

		(void) android_dlerror();
		hmi = android_dlsym(handles[i], "HMI");
		if (hmi != NULL) {
			const struct hw_module_t *hwmod = (const struct hw_module_t *) hmi;

			if (getenv("HYBRIS_DEBUG_HAL") != NULL) {
				fprintf(stderr,
					"hybris: HWC HMI path=%s tag=0x%x api=%u.%u id=%s name=%s methods=%p",
					paths[i], hwmod->tag, hwmod->module_api_version,
					hwmod->hal_api_version,
					hwmod->id != NULL ? hwmod->id : "(null)",
					hwmod->name != NULL ? hwmod->name : "(null)",
					hwmod->methods);
				if (hwmod->methods != NULL)
					fprintf(stderr, " open=%p", hwmod->methods->open);
				fprintf(stderr, "\n");
			}
			*module = hwmod;
			return 0;
		}
	}

	return -ENOENT;
}

/*
 * Android 16's hw_get_module() also fails to select the MediaTek gralloc HAL
 * here: property discovery returns the generic gralloc.default.so, which
 * rejects IMPLEMENTATION_DEFINED buffers with -EINVAL.  Prefer the vendor
 * Rogue HAL directly, using the same HMI lookup as the HWC fallback.
 */
static int hybris_gralloc_fallback(const struct hw_module_t **module)
{
	static const char *paths[] = {
		"/vendor/lib64/hw/gralloc.rogue.so",
		"/system/lib64/hw/gralloc.rogue.so",
		"/vendor/lib64/hw/gralloc.mt6765.so",
		"/system/lib64/hw/gralloc.mt6765.so",
	};
	static void *handles[sizeof(paths) / sizeof(paths[0])];
	size_t i;

	if (module == NULL)
		return -EINVAL;

	for (i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
		void *hmi;

		if (handles[i] == NULL) {
			(void) android_dlerror();
			handles[i] = android_dlopen(paths[i], RTLD_NOW);
			if (handles[i] == NULL)
				continue;
		}

		(void) android_dlerror();
		hmi = android_dlsym(handles[i], "HMI");
		if (hmi != NULL) {
			const struct hw_module_t *hwmod = (const struct hw_module_t *) hmi;

			if (getenv("HYBRIS_DEBUG_HAL") != NULL) {
				fprintf(stderr,
					"hybris: gralloc HMI path=%s tag=0x%x api=%u.%u id=%s name=%s methods=%p",
					paths[i], hwmod->tag, hwmod->module_api_version,
					hwmod->hal_api_version,
					hwmod->id != NULL ? hwmod->id : "(null)",
					hwmod->name != NULL ? hwmod->name : "(null)",
					hwmod->methods);
				if (hwmod->methods != NULL)
					fprintf(stderr, " open=%p", hwmod->methods->open);
				fprintf(stderr, "\n");
			}
			*module = hwmod;
			return 0;
		}
	}

	return -ENOENT;
}

static void hybris_hal_debug(const char *op, const char *id, int err)
{
	if (getenv("HYBRIS_DEBUG_HAL") == NULL)
		return;

	if (err == 0) {
		fprintf(stderr, "hybris: %s(%s) = 0\n", op, id != NULL ? id : "");
		return;
	}

	{
		char *loader_error = android_dlerror();
		fprintf(stderr, "hybris: %s(%s) = %d dlerror=%s\n",
			op, id != NULL ? id : "", err,
			loader_error != NULL ? loader_error : "(none)");
	}
}

int hw_get_module(const char *id, const struct hw_module_t **module)
{
	static int (*f)(const char *, const struct hw_module_t **) FP_ATTRIB = NULL;
	int err;

	HYBRIS_DLSYSM(hardware, &f, "hw_get_module");
	if (getenv("HYBRIS_DEBUG_HAL") != NULL)
		(void) android_dlerror();
	if (id != NULL && strcmp(id, "gralloc") == 0 &&
	    hybris_gralloc_fallback(module) == 0) {
		hybris_hal_debug("hw_get_module(gralloc fallback)", id, 0);
		return 0;
	}
	if (id != NULL && strcmp(id, "hwcomposer") == 0 &&
	    hybris_hwcomposer_fallback(module) == 0) {
		hybris_hal_debug("hw_get_module(HWC fallback)", id, 0);
		return 0;
	}
	err = f(id, module);
	if (err != 0 && id != NULL && strcmp(id, "hwcomposer") == 0 &&
	    hybris_hwcomposer_fallback(module) == 0)
		err = 0;
	hybris_hal_debug("hw_get_module", id, err);
	return err;
}

int hw_get_module_by_class(const char *class_id, const char *inst,
			   const struct hw_module_t **module)
{
	static int (*f)(const char *, const char *, const struct hw_module_t **) FP_ATTRIB = NULL;
	int err;

	HYBRIS_DLSYSM(hardware, &f, "hw_get_module_by_class");
	if (getenv("HYBRIS_DEBUG_HAL") != NULL)
		(void) android_dlerror();
	if (class_id != NULL && strcmp(class_id, "gralloc") == 0 &&
	    hybris_gralloc_fallback(module) == 0) {
		hybris_hal_debug("hw_get_module_by_class(gralloc fallback)", class_id, 0);
		return 0;
	}
	if (class_id != NULL && strcmp(class_id, "hwcomposer") == 0 &&
	    hybris_hwcomposer_fallback(module) == 0) {
		hybris_hal_debug("hw_get_module_by_class(HWC fallback)", class_id, 0);
		return 0;
	}
	err = f(class_id, inst, module);
	if (err != 0 && class_id != NULL && strcmp(class_id, "hwcomposer") == 0 &&
	    hybris_hwcomposer_fallback(module) == 0)
		err = 0;
	hybris_hal_debug("hw_get_module_by_class", class_id, err);
	return err;
}

// vim:ts=4:sw=4:noexpandtab
