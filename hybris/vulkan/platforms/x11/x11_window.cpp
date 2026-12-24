#include <android-config.h>
#include "x11_window.h"
#include <hardware/gralloc.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef HAL_PIXEL_FORMAT_RGBA_8888
#define HAL_PIXEL_FORMAT_RGBA_8888 1
#endif

X11NativeWindowBuffer::X11NativeWindowBuffer(unsigned int w, unsigned int h, unsigned int fmt, uint64_t u)
    : busy(false)
{
    ANativeWindowBuffer::width = (int)w;
    ANativeWindowBuffer::height = (int)h;
    ANativeWindowBuffer::format = (int)fmt;
    ANativeWindowBuffer::usage = (int)u;
    ANativeWindowBuffer::handle = NULL;
    ANativeWindowBuffer::stride = 0;

    uint32_t allocated_stride = 0;
    buffer_handle_t hnd = NULL;
    int err = hybris_gralloc_allocate(w, h, fmt, (uint32_t)u, &hnd, &allocated_stride);
    if (err == 0 && hnd != NULL) {
        ANativeWindowBuffer::handle = hnd;
        ANativeWindowBuffer::stride = (int)allocated_stride;
    }
}

X11NativeWindowBuffer::~X11NativeWindowBuffer()
{
    if (ANativeWindowBuffer::handle != NULL) {
        hybris_gralloc_release(ANativeWindowBuffer::handle, 1);
        ANativeWindowBuffer::handle = NULL;
    }
}

X11NativeWindow::X11NativeWindow(xcb_connection_t *conn, xcb_window_t win)
    : m_conn(conn),
      m_win(win),
      m_gc(0),
      m_depth(24),
      m_width(720),
      m_height(1600),
      m_format(HAL_PIXEL_FORMAT_RGBA_8888),
      m_usage(GRALLOC_USAGE_HW_RENDER | GRALLOC_USAGE_SW_READ_OFTEN),
      m_bufferCount(4),
      m_nextIdx(0)
{
    pthread_mutex_init(&m_mutex, NULL);
    queryGeometry();
    m_gc = xcb_generate_id(m_conn);
    xcb_create_gc(m_conn, m_gc, m_win, 0, NULL);
    xcb_flush(m_conn);
}

X11NativeWindow::~X11NativeWindow()
{
    pthread_mutex_lock(&m_mutex);
    destroyBuffersLocked();
    pthread_mutex_unlock(&m_mutex);
    if (m_gc != 0 && m_conn != NULL) {
        xcb_free_gc(m_conn, m_gc);
        xcb_flush(m_conn);
    }
    pthread_mutex_destroy(&m_mutex);
}

void X11NativeWindow::queryGeometry()
{
    if (m_conn == NULL || m_win == 0)
        return;
    xcb_get_geometry_cookie_t cookie = xcb_get_geometry(m_conn, m_win);
    xcb_get_geometry_reply_t *reply = xcb_get_geometry_reply(m_conn, cookie, NULL);
    if (reply != NULL) {
        if (reply->width > 0)
            m_width = reply->width;
        if (reply->height > 0)
            m_height = reply->height;
        if (reply->depth > 0)
            m_depth = reply->depth;
        free(reply);
    }
}

void X11NativeWindow::destroyBuffersLocked()
{
    for (size_t i = 0; i < m_buffers.size(); i++) {
        delete m_buffers[i];
    }
    m_buffers.clear();
    m_nextIdx = 0;
}

void X11NativeWindow::ensureBuffersLocked()
{
    if (!m_buffers.empty()) {
        X11NativeWindowBuffer *first = m_buffers[0];
        if ((unsigned int)first->width == m_width &&
            (unsigned int)first->height == m_height &&
            (unsigned int)first->format == m_format &&
            m_buffers.size() == m_bufferCount) {
            return;
        }
        destroyBuffersLocked();
    }

    for (unsigned int i = 0; i < m_bufferCount; i++) {
        X11NativeWindowBuffer *buf = new X11NativeWindowBuffer(m_width, m_height, m_format, m_usage);
        if (buf->isValid()) {
            m_buffers.push_back(buf);
        } else {
            delete buf;
        }
    }
}

int X11NativeWindow::setSwapInterval(int interval)
{
    (void)interval;
    return NO_ERROR;
}

int X11NativeWindow::dequeueBuffer(BaseNativeWindowBuffer **buffer, int *fenceFd)
{
    pthread_mutex_lock(&m_mutex);
    queryGeometry();
    ensureBuffersLocked();
    if (m_buffers.empty()) {
        pthread_mutex_unlock(&m_mutex);
        return -1;
    }

    X11NativeWindowBuffer *chosen = m_buffers[m_nextIdx % m_buffers.size()];
    m_nextIdx = (m_nextIdx + 1) % m_buffers.size();
    chosen->busy = true;
    *buffer = chosen;
    *fenceFd = -1;
    pthread_mutex_unlock(&m_mutex);
    return NO_ERROR;
}

int X11NativeWindow::lockBuffer(BaseNativeWindowBuffer *buffer)
{
    (void)buffer;
    return NO_ERROR;
}

int X11NativeWindow::queueBuffer(BaseNativeWindowBuffer *buffer, int fenceFd)
{
    if (fenceFd >= 0) {
        struct pollfd pfd;
        pfd.fd = fenceFd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        poll(&pfd, 1, 1000);
        close(fenceFd);
    }

    X11NativeWindowBuffer *xbuf = static_cast<X11NativeWindowBuffer *>(buffer);
    if (xbuf != NULL && xbuf->handle != NULL && m_conn != NULL && m_win != 0) {
        void *vaddr_buf[16];
        memset(vaddr_buf, 0, sizeof(vaddr_buf));
        unsigned int w = (unsigned int)xbuf->width;
        unsigned int h = (unsigned int)xbuf->height;
        int stride = xbuf->stride > 0 ? xbuf->stride : (int)w;

        if (hybris_gralloc_lock(xbuf->handle, GRALLOC_USAGE_SW_READ_OFTEN, 0, 0, w, h, &vaddr_buf[0]) == 0 &&
            vaddr_buf[0] != NULL) {
            const uint8_t *src = static_cast<const uint8_t *>(vaddr_buf[0]);
            size_t row_bytes = (size_t)w * 4;
            size_t total_bytes = row_bytes * h;
            if (m_scratch.size() < total_bytes)
                m_scratch.resize(total_bytes);

            for (unsigned int y = 0; y < h; y++) {
                const uint8_t *s = src + (size_t)y * (size_t)stride * 4;
                uint8_t *d = m_scratch.data() + (size_t)y * row_bytes;
                for (unsigned int x = 0; x < w; x++) {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = 0xff;
                    s += 4;
                    d += 4;
                }
            }
            hybris_gralloc_unlock(xbuf->handle);

            /* Split large frames into XCB-safe row chunks (<64KB/request). */
            unsigned int max_rows = 60000u / (unsigned int)row_bytes;
            if (max_rows == 0) max_rows = 1;
            for (unsigned int y = 0; y < h; y += max_rows) {
                unsigned int chunk_h = (y + max_rows <= h) ? max_rows : (h - y);
                xcb_put_image(m_conn, XCB_IMAGE_FORMAT_Z_PIXMAP, m_win, m_gc,
                              (uint16_t)w, (uint16_t)chunk_h, 0, (int16_t)y, 0, m_depth,
                              (uint32_t)(chunk_h * row_bytes),
                              m_scratch.data() + (size_t)y * row_bytes);
            }
            xcb_flush(m_conn);
        }
    }

    if (xbuf != NULL)
        xbuf->busy = false;
    return NO_ERROR;
}

int X11NativeWindow::cancelBuffer(BaseNativeWindowBuffer *buffer, int fenceFd)
{
    if (fenceFd >= 0)
        close(fenceFd);
    X11NativeWindowBuffer *xbuf = static_cast<X11NativeWindowBuffer *>(buffer);
    if (xbuf != NULL)
        xbuf->busy = false;
    return NO_ERROR;
}

unsigned int X11NativeWindow::type() const { return NATIVE_WINDOW_SURFACE; }
unsigned int X11NativeWindow::width() const { return m_width; }
unsigned int X11NativeWindow::height() const { return m_height; }
unsigned int X11NativeWindow::format() const { return m_format; }
unsigned int X11NativeWindow::defaultWidth() const { return m_width; }
unsigned int X11NativeWindow::defaultHeight() const { return m_height; }
unsigned int X11NativeWindow::queueLength() const { return m_bufferCount; }
unsigned int X11NativeWindow::transformHint() const { return 0; }
unsigned int X11NativeWindow::getUsage() const { return (unsigned int)m_usage; }

int X11NativeWindow::setUsage(uint64_t usage)
{
    m_usage = usage | GRALLOC_USAGE_SW_READ_OFTEN;
    return NO_ERROR;
}

int X11NativeWindow::setBuffersFormat(int format)
{
    if (format != 0)
        m_format = (unsigned int)format;
    return NO_ERROR;
}

int X11NativeWindow::setBuffersDimensions(int width, int height)
{
    if (width > 0 && height > 0) {
        m_width = (unsigned int)width;
        m_height = (unsigned int)height;
    }
    return NO_ERROR;
}

int X11NativeWindow::setBufferCount(int cnt)
{
    if (cnt > 0 && cnt <= 8)
        m_bufferCount = (unsigned int)cnt;
    return NO_ERROR;
}
