/*
 * Minimal Android 16 libui compatibility layer for libhybris.
 *
 * Android 16 no longer exports the C entry points that libhybris' old
 * libui_compat_layer.so expected, and the legacy gralloc HAL path rejects
 * IMPLEMENTATION_DEFINED buffers with -EINVAL.  This shim calls the exported
 * C++ methods in libui.so directly so libhybris can use the normal
 * GraphicBufferAllocator/GraphicBufferMapper route.
 *
 * It is loaded through the host (musl) dynamic linker by libhybris' ui.c.
 * Android libraries are reached through android_dlopen/android_dlsym, which
 * are exported by the already-loaded libhybris-common.so.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct AndroidString {
	unsigned char bytes[24];
};

typedef void *(*AndroidDlopenFn)(const char *, int);
typedef void *(*AndroidDlsymFn)(void *, const char *);
typedef void (*CtorFn)(void *);
typedef void *(*GetInstanceFn)(void);
typedef void (*DtorFn)(void *);
typedef void (*StringInitFn)(AndroidString *, const char *, size_t, size_t);
typedef int32_t (*AllocFn)(void *, uint32_t, uint32_t, int32_t, uint32_t,
			   uint64_t, const void **, uint32_t *, uint64_t,
			   AndroidString *);
typedef int32_t (*FreeFn)(void *, const void *);
typedef int32_t (*ImportFn)(void *, const void *, const void **);
typedef int32_t (*LockFn)(void *, const void *, uint32_t, const void *, void **);
typedef int32_t (*UnlockFn)(void *, const void *, void *);

static AndroidDlopenFn p_android_dlopen;
static AndroidDlsymFn p_android_dlsym;
static void *ui_handle;
static void *alloc_obj;
static void *mapper_obj;

static void init_linker(void)
{
	if (p_android_dlopen && p_android_dlsym)
		return;

	p_android_dlopen = (AndroidDlopenFn)dlsym(RTLD_DEFAULT, "android_dlopen");
	p_android_dlsym = (AndroidDlsymFn)dlsym(RTLD_DEFAULT, "android_dlsym");

	if (!p_android_dlopen || !p_android_dlsym) {
		void *h = dlopen("/usr/lib/libhybris-common.so.1", RTLD_LAZY | RTLD_NOLOAD);
		if (h) {
			if (!p_android_dlopen)
				p_android_dlopen = (AndroidDlopenFn)dlsym(h, "android_dlopen");
			if (!p_android_dlsym)
				p_android_dlsym = (AndroidDlsymFn)dlsym(h, "android_dlsym");
		}
	}

	if (!p_android_dlopen || !p_android_dlsym)
		fprintf(stderr, "ui_compat16: android linker entry points unavailable\n");
}

static void *ui_sym(const char *name)
{
	void *sym;

	init_linker();
	if (!p_android_dlopen || !p_android_dlsym)
		return NULL;

	if (!ui_handle) {
		/* 1 == RTLD_LAZY in both bionic and musl. */
		ui_handle = p_android_dlopen("libui.so", 1);
		if (!ui_handle) {
			fprintf(stderr, "ui_compat16: cannot load libui.so\n");
			return NULL;
		}
	}

	sym = p_android_dlsym(ui_handle, name);
	if (!sym)
		sym = p_android_dlsym(NULL, name);
	return sym;
}

static void *alloc_object(void)
{
	static int initialized;
	GetInstanceFn get_instance;

	if (initialized)
		return alloc_obj;
	get_instance = (GetInstanceFn)ui_sym(
		"_ZN7android9SingletonINS_22GraphicBufferAllocatorEE11getInstanceEv");
	if (!get_instance)
		return NULL;
	alloc_obj = get_instance();
	initialized = alloc_obj != NULL;
	return alloc_obj;
}

static void *mapper_object(void)
{
	static int initialized;
	CtorFn ctor;

	if (initialized)
		return mapper_obj;
	ctor = (CtorFn)ui_sym("_ZN7android19GraphicBufferMapperC1Ev");
	if (!ctor)
		return NULL;
	mapper_obj = calloc(1, 512);
	if (!mapper_obj)
		return NULL;
	ctor(mapper_obj);
	initialized = 1;
	return mapper_obj;
}

static int make_request_name(AndroidString *out, const char *name)
{
	static StringInitFn init;
	static int resolved;
	const char *value = name ? name : "hybris-gralloc";

	if (!resolved) {
		init = (StringInitFn)ui_sym(
			"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6__initEPKcmm");
		resolved = 1;
	}
	if (!init)
		return -1;
	memset(out, 0, sizeof(*out));
	init(out, value, strlen(value), 0);
	return 0;
}

static void destroy_request_name(AndroidString *name)
{
	static DtorFn dtor;
	static int resolved;

	if (!resolved) {
		dtor = (DtorFn)ui_sym(
			"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev");
		resolved = 1;
	}
	if (dtor)
		dtor(name);
}

extern "C" int32_t graphic_buffer_allocator_allocate(uint32_t width,
	uint32_t height, int32_t format, uint32_t layerCount, uint64_t usage,
	const void **handle, uint32_t *stride, uint64_t graphicBufferId,
	const char *requestorName)
{
	static AllocFn fn;
	static int resolved;
	void *self;
	AndroidString name;
	int32_t ret;

	self = alloc_object();
	if (!resolved) {
		fn = (AllocFn)ui_sym(
			"_ZN7android22GraphicBufferAllocator8allocateEjjijmPPK13native_handlePjmNSt3__112basic_stringIcNS6_11char_traitsIcEENS6_9allocatorIcEEEE");
		resolved = 1;
	}
	if (!fn || !self || make_request_name(&name, requestorName) != 0)
		return -1;

	ret = fn(self, width, height, format, layerCount, usage, handle, stride,
		 graphicBufferId, &name);
	destroy_request_name(&name);
	return ret;
}

extern "C" int32_t graphic_buffer_allocator_free(const void *handle)
{
	static FreeFn fn;
	static int resolved;
	void *self = alloc_object();

	if (!resolved) {
		fn = (FreeFn)ui_sym("_ZN7android22GraphicBufferAllocator4freeEPK13native_handle");
		resolved = 1;
	}
	if (!fn || !self)
		return -1;
	return fn(self, handle);
}

extern "C" int32_t graphic_buffer_mapper_import_buffer_no_size(const void *rawHandle,
	const void **outHandle)
{
	static ImportFn fn;
	static int resolved;
	void *self = mapper_object();

	if (!resolved) {
		fn = (ImportFn)ui_sym(
			"_ZN7android19GraphicBufferMapper20importBufferNoValidateEPK13native_handlePS3_");
		resolved = 1;
	}
	if (!fn || !self)
		return -1;
	return fn(self, rawHandle, outHandle);
}

extern "C" int32_t graphic_buffer_mapper_free_buffer(const void *handle)
{
	static FreeFn fn;
	static int resolved;
	void *self = mapper_object();

	if (!resolved) {
		fn = (FreeFn)ui_sym("_ZN7android19GraphicBufferMapper10freeBufferEPK13native_handle");
		resolved = 1;
	}
	if (!fn || !self)
		return -1;
	return fn(self, handle);
}

extern "C" int32_t graphic_buffer_mapper_lock(const void *handle, uint32_t usage,
	const void *bounds, void **vaddr, int32_t *outBytesPerPixel,
	int32_t *outBytesPerStride)
{
	static LockFn fn;
	static int resolved;
	void *self = mapper_object();
	int32_t ret;

	if (!resolved) {
		fn = (LockFn)ui_sym(
			"_ZN7android19GraphicBufferMapper4lockEPK13native_handlejRKNS_4RectEPPv");
		resolved = 1;
	}
	if (outBytesPerPixel)
		*outBytesPerPixel = -1;
	if (outBytesPerStride)
		*outBytesPerStride = -1;
	if (!fn || !self)
		return -1;
	ret = fn(self, handle, usage, bounds, vaddr);
	return ret;
}

extern "C" int32_t graphic_buffer_mapper_unlock(const void *handle)
{
	static UnlockFn fn;
	static int resolved;
	void *self = mapper_object();

	if (!resolved) {
		fn = (UnlockFn)ui_sym(
			"_ZN7android19GraphicBufferMapper6unlockEPK13native_handlePNS_4base14unique_fd_implINS4_13DefaultCloserEEE");
		resolved = 1;
	}
	if (!fn || !self)
		return -1;
	return fn(self, handle, NULL);
}
