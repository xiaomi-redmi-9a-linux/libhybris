SUBDIRS = include common properties hardware ui gralloc

if HAS_ANDROID_4_2_0
SUBDIRS += libsync
endif
if HAS_ANDROID_5_0_0
SUBDIRS += libsync
endif
SUBDIRS += platforms egl glesv1 glesv2 sf input camera vibrator media opencl wifi hwc2

if HAS_VULKAN_HEADERS
SUBDIRS += vulkan
endif

SUBDIRS += libnfc_nxp libnfc_ndef_nxp

# The test programs link against libhybris-platformcommon's optional gralloc
# symbols, which LLD correctly rejects with --no-allow-shlib-undefined.  They
# are not installed into the rootfs, so skip them during the cross build.
SUBDIRS += utils

MAINTAINERCLEANFILES = \
	aclocal.m4 compile config.guess config.sub \
	configure depcomp install-sh ltmain.sh     \
	Makefile.in missing config.h.in            \
	mkinstalldirs *~ \
	$(NULL)
