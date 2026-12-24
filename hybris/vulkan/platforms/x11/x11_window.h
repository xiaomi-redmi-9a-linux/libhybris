#ifndef X11_VULKAN_WINDOW_H
#define X11_VULKAN_WINDOW_H

#include "nativewindowbase.h"
#include <hybris/gralloc/gralloc.h>
#include <xcb/xcb.h>
#include <xcb/shm.h>
#include <pthread.h>
#include <vector>
#include <stdint.h>

class X11NativeWindowBuffer : public BaseNativeWindowBuffer {
public:
    X11NativeWindowBuffer(unsigned int w, unsigned int h, unsigned int fmt, uint64_t usage);
    ~X11NativeWindowBuffer();
    bool isValid() const { return handle != NULL; }
    bool busy;
    xcb_pixmap_t dri_pixmap;
    bool dri_checked;
    bool dri_ok;
};

class X11NativeWindow : public BaseNativeWindow {
public:
    X11NativeWindow(xcb_connection_t *conn, xcb_window_t win);
    ~X11NativeWindow();

    virtual int setSwapInterval(int interval);

protected:
    virtual int dequeueBuffer(BaseNativeWindowBuffer **buffer, int *fenceFd);
    virtual int lockBuffer(BaseNativeWindowBuffer *buffer);
    virtual int queueBuffer(BaseNativeWindowBuffer *buffer, int fenceFd);
    virtual int cancelBuffer(BaseNativeWindowBuffer *buffer, int fenceFd);
    virtual unsigned int type() const;
    virtual unsigned int width() const;
    virtual unsigned int height() const;
    virtual unsigned int format() const;
    virtual unsigned int defaultWidth() const;
    virtual unsigned int defaultHeight() const;
    virtual unsigned int queueLength() const;
    virtual unsigned int transformHint() const;
    virtual unsigned int getUsage() const;
    virtual int setUsage(uint64_t usage);
    virtual int setBuffersFormat(int format);
    virtual int setBuffersDimensions(int width, int height);
    virtual int setBufferCount(int cnt);

private:
    void queryGeometry();
    void initExtensions();
    bool ensureDrihybrisPixmap(X11NativeWindowBuffer *xbuf);
    bool ensureDri3Pixmap(X11NativeWindowBuffer *xbuf);
    bool ensureShm(size_t needed_bytes);
    void destroyShm();
    void ensureBuffersLocked();
    void destroyBuffersLocked();

    xcb_connection_t *m_conn;
    xcb_window_t m_win;
    xcb_gcontext_t m_gc;
    uint8_t m_depth;
    uint8_t m_drihybris_opcode;
    bool m_drihybris_supported;
    bool m_dri3_supported;
    bool m_present_supported;
    bool m_shm_supported;
    int m_shmid;
    xcb_shm_seg_t m_shmseg;
    uint8_t *m_shmaddr;
    size_t m_shmsize;
    unsigned int m_width;
    unsigned int m_height;
    unsigned int m_format;
    uint64_t m_usage;
    unsigned int m_bufferCount;
    unsigned int m_nextIdx;
    uint32_t m_serial;
    pthread_mutex_t m_mutex;
    std::vector<X11NativeWindowBuffer *> m_buffers;
    std::vector<uint8_t> m_scratch;
};

#endif
