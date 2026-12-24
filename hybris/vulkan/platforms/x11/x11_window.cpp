#include <android-config.h>
#include "x11_window.h"
#include <hardware/gralloc.h>
#include <xcb/dri3.h>
#include <xcb/present.h>
#include <xcb/shm.h>
#include <xcb/xcbext.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef HAL_PIXEL_FORMAT_RGBA_8888
#define HAL_PIXEL_FORMAT_RGBA_8888 1
#endif
#ifndef HAL_PIXEL_FORMAT_RGB_565
#define HAL_PIXEL_FORMAT_RGB_565 4
#endif
#ifndef HAL_PIXEL_FORMAT_BGRA_8888
#define HAL_PIXEL_FORMAT_BGRA_8888 5
#endif

typedef struct {
    uint8_t  reqType;
    uint8_t  drihybrisReqType;
    uint16_t length;
    uint32_t majorVersion;
    uint32_t minorVersion;
} drihybris_query_version_req_t;

typedef struct {
    uint8_t  reqType;
    uint8_t  drihybrisReqType;
    uint16_t length;
    uint32_t pixmap;
    uint32_t drawable;
    uint32_t size;
    uint16_t width;
    uint16_t height;
    uint16_t stride;
    uint8_t  depth;
    uint8_t  bpp;
    uint16_t numInts;
    uint16_t numFds;
} drihybris_pixmap_from_buffer_req_t;

X11NativeWindowBuffer::X11NativeWindowBuffer(unsigned int w, unsigned int h, unsigned int fmt, uint64_t u)
    : busy(false),
      dri_pixmap(0),
      dri_checked(false),
      dri_ok(false)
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
      m_drihybris_opcode(0),
      m_drihybris_supported(false),
      m_dri3_supported(false),
      m_present_supported(false),
      m_shm_supported(false),
      m_shmid(-1),
      m_shmseg(0),
      m_shmaddr(NULL),
      m_shmsize(0),
      m_width(720),
      m_height(1600),
      m_format(HAL_PIXEL_FORMAT_RGBA_8888),
      m_usage(GRALLOC_USAGE_HW_RENDER | GRALLOC_USAGE_HW_TEXTURE | GRALLOC_USAGE_SW_READ_OFTEN),
      m_bufferCount(4),
      m_nextIdx(0),
      m_serial(0)
{
    pthread_mutex_init(&m_mutex, NULL);
    queryGeometry();
    initExtensions();
    m_gc = xcb_generate_id(m_conn);
    xcb_create_gc(m_conn, m_gc, m_win, 0, NULL);
    xcb_flush(m_conn);
}

X11NativeWindow::~X11NativeWindow()
{
    pthread_mutex_lock(&m_mutex);
    destroyBuffersLocked();
    destroyShm();
    pthread_mutex_unlock(&m_mutex);
    if (m_gc != 0 && m_conn != NULL) {
        xcb_free_gc(m_conn, m_gc);
        xcb_flush(m_conn);
    }
    pthread_mutex_destroy(&m_mutex);
}

void X11NativeWindow::initExtensions()
{
    if (m_conn == NULL)
        return;

    xcb_query_extension_cookie_t qec = xcb_query_extension(m_conn, 9, "DRIHYBRIS");
    xcb_query_extension_reply_t *qer = xcb_query_extension_reply(m_conn, qec, NULL);
    if (qer && qer->present) {
        m_drihybris_opcode = qer->major_opcode;
        m_drihybris_supported = true;
    }
    free(qer);

    const xcb_query_extension_reply_t *dri3_ext = xcb_get_extension_data(m_conn, &xcb_dri3_id);
    const xcb_query_extension_reply_t *pres_ext = xcb_get_extension_data(m_conn, &xcb_present_id);
    if (pres_ext && pres_ext->present) {
        xcb_present_query_version_cookie_t pc = xcb_present_query_version(m_conn, 1, 0);
        xcb_present_query_version_reply_t *pr = xcb_present_query_version_reply(m_conn, pc, NULL);
        if (pr)
            m_present_supported = true;
        free(pr);
    }
    if (dri3_ext && dri3_ext->present && m_present_supported) {
        xcb_dri3_query_version_cookie_t dc = xcb_dri3_query_version(m_conn, 1, 0);
        xcb_dri3_query_version_reply_t *dr = xcb_dri3_query_version_reply(m_conn, dc, NULL);
        if (dr)
            m_dri3_supported = true;
        free(dr);
    }

    const xcb_query_extension_reply_t *shm_ext = xcb_get_extension_data(m_conn, &xcb_shm_id);
    if (shm_ext && shm_ext->present) {
        xcb_shm_query_version_cookie_t sc = xcb_shm_query_version(m_conn);
        xcb_shm_query_version_reply_t *sr = xcb_shm_query_version_reply(m_conn, sc, NULL);
        if (sr)
            m_shm_supported = true;
        free(sr);
    }
}

void X11NativeWindow::destroyShm()
{
    if (m_shmseg != 0 && m_conn != NULL) {
        xcb_shm_detach(m_conn, m_shmseg);
        xcb_flush(m_conn);
        m_shmseg = 0;
    }
    if (m_shmaddr != NULL) {
        shmdt(m_shmaddr);
        m_shmaddr = NULL;
    }
    if (m_shmid >= 0) {
        shmctl(m_shmid, IPC_RMID, NULL);
        m_shmid = -1;
    }
    m_shmsize = 0;
}

bool X11NativeWindow::ensureShm(size_t needed_bytes)
{
    if (!m_shm_supported || m_conn == NULL)
        return false;
    if (m_shmaddr != NULL && m_shmsize >= needed_bytes)
        return true;

    destroyShm();
    m_shmid = shmget(IPC_PRIVATE, needed_bytes, IPC_CREAT | 0600);
    if (m_shmid < 0)
        return false;

    void *addr = shmat(m_shmid, NULL, 0);
    if (addr == (void *)-1 || addr == NULL) {
        shmctl(m_shmid, IPC_RMID, NULL);
        m_shmid = -1;
        return false;
    }

    m_shmaddr = static_cast<uint8_t *>(addr);
    m_shmseg = xcb_generate_id(m_conn);
    xcb_void_cookie_t ck = xcb_shm_attach_checked(m_conn, m_shmseg, (uint32_t)m_shmid, 0);
    xcb_generic_error_t *err = xcb_request_check(m_conn, ck);
    shmctl(m_shmid, IPC_RMID, NULL);
    m_shmid = -1;
    if (err != NULL) {
        free(err);
        m_shmseg = 0;
        shmdt(m_shmaddr);
        m_shmaddr = NULL;
        m_shm_supported = false;
        return false;
    }
    m_shmsize = needed_bytes;
    return true;
}

bool X11NativeWindow::ensureDrihybrisPixmap(X11NativeWindowBuffer *xbuf)
{
    if (!m_drihybris_supported || m_conn == NULL || m_win == 0 || xbuf->handle == NULL)
        return false;

    int numFds = xbuf->handle->numFds;
    int numInts = xbuf->handle->numInts;
    if (numFds <= 0 || numFds > 16 || numInts < 0 || numInts > 256)
        return false;

    int fds[16];
    for (int i = 0; i < numFds; i++) {
        fds[i] = dup(xbuf->handle->data[i]);
        if (fds[i] < 0) {
            for (int j = 0; j < i; j++) close(fds[j]);
            return false;
        }
    }

    uint32_t w = (uint32_t)xbuf->width;
    uint32_t h = (uint32_t)xbuf->height;
    uint32_t stride_px = xbuf->stride > 0 ? (uint32_t)xbuf->stride : w;
    uint32_t size = stride_px * 4u * h;

    xcb_pixmap_t pix = xcb_generate_id(m_conn);
    drihybris_pixmap_from_buffer_req_t req{};
    req.reqType = m_drihybris_opcode;
    req.drihybrisReqType = 1;
    req.length = (uint16_t)((sizeof(req) + (size_t)numInts * sizeof(int)) / 4);
    req.pixmap = pix;
    req.drawable = m_win;
    req.size = size;
    req.width = (uint16_t)w;
    req.height = (uint16_t)h;
    req.stride = (uint16_t)stride_px;
    req.depth = m_depth;
    req.bpp = 32;
    req.numInts = (uint16_t)numInts;
    req.numFds = (uint16_t)numFds;

    const xcb_protocol_request_t xcb_req = {
        .count = 2,
        .ext = NULL,
        .opcode = m_drihybris_opcode,
        .isvoid = 1
    };
    struct iovec parts[6];
    parts[2].iov_base = &req;
    parts[2].iov_len = sizeof(req);
    parts[3].iov_base = const_cast<int *>(&xbuf->handle->data[numFds]);
    parts[3].iov_len = (size_t)numInts * sizeof(int);

    xcb_void_cookie_t ck;
    ck.sequence = xcb_send_request_with_fds(m_conn, XCB_REQUEST_CHECKED, &parts[2], &xcb_req, (unsigned int)numFds, fds);
    xcb_generic_error_t *err = xcb_request_check(m_conn, ck);
    if (err != NULL) {
        fprintf(stderr, "vulkanplatform_x11: DRIHYBRIS pixmap_from_buffer failed (err=%u)\n", err->error_code);
        free(err);
        m_drihybris_supported = false;
        return false;
    }

    xbuf->dri_pixmap = pix;
    xbuf->dri_ok = true;
    return true;
}

bool X11NativeWindow::ensureDri3Pixmap(X11NativeWindowBuffer *xbuf)
{
    if (xbuf->dri_checked)
        return xbuf->dri_ok;
    xbuf->dri_checked = true;
    xbuf->dri_ok = false;

    if (ensureDrihybrisPixmap(xbuf))
        return true;

    if (!m_dri3_supported || m_conn == NULL || m_win == 0 ||
        xbuf->handle == NULL || xbuf->handle->numFds < 1 || xbuf->handle->data[0] < 0)
        return false;

    int dup_fd = dup(xbuf->handle->data[0]);
    if (dup_fd < 0)
        return false;

    uint32_t w = (uint32_t)xbuf->width;
    uint32_t h = (uint32_t)xbuf->height;
    uint32_t stride_px = xbuf->stride > 0 ? (uint32_t)xbuf->stride : w;
    uint16_t stride_bytes = (uint16_t)(stride_px * 4);
    uint32_t size = (uint32_t)stride_bytes * h;

    xcb_pixmap_t pix = xcb_generate_id(m_conn);
    xcb_void_cookie_t ck = xcb_dri3_pixmap_from_buffer_checked(
        m_conn, pix, m_win, size, (uint16_t)w, (uint16_t)h,
        stride_bytes, m_depth, 32, dup_fd);
    xcb_generic_error_t *err = xcb_request_check(m_conn, ck);
    if (err != NULL) {
        free(err);
        m_dri3_supported = false;
        return false;
    }

    xbuf->dri_pixmap = pix;
    xbuf->dri_ok = true;
    return true;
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
        if (m_buffers[i]->dri_pixmap != 0 && m_conn != NULL)
            xcb_free_pixmap(m_conn, m_buffers[i]->dri_pixmap);
        delete m_buffers[i];
    }
    if (m_conn != NULL)
        xcb_flush(m_conn);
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

static inline void rgba_to_bgrx_row(const uint32_t *src, uint32_t *dst, unsigned int w)
{
    for (unsigned int x = 0; x < w; x++) {
        uint32_t p = src[x];
        dst[x] = ((p & 0x00ff0000u) >> 16) | (p & 0x0000ff00u) | ((p & 0x000000ffu) << 16) | 0xff000000u;
    }
}

static inline void rgb565_to_bgrx_row(const uint16_t *src, uint32_t *dst, unsigned int w)
{
    for (unsigned int x = 0; x < w; x++) {
        uint16_t p = src[x];
        uint32_t r = ((p >> 11) & 0x1fu) * 255u / 31u;
        uint32_t g = ((p >> 5) & 0x3fu) * 255u / 63u;
        uint32_t b = (p & 0x1fu) * 255u / 31u;
        dst[x] = 0xff000000u | (r << 16) | (g << 8) | b;
    }
}

static void convert_rows_to_bgrx(const void *src_base, int stride, unsigned int fmt,
                                 uint8_t *dst_base, size_t dst_row_bytes,
                                 unsigned int w, unsigned int h)
{
    if (fmt == HAL_PIXEL_FORMAT_RGB_565) {
        const uint16_t *src = static_cast<const uint16_t *>(src_base);
        for (unsigned int y = 0; y < h; y++) {
            rgb565_to_bgrx_row(src + (size_t)y * (size_t)stride,
                               reinterpret_cast<uint32_t *>(dst_base + (size_t)y * dst_row_bytes), w);
        }
    } else if (fmt == HAL_PIXEL_FORMAT_BGRA_8888) {
        const uint8_t *src = static_cast<const uint8_t *>(src_base);
        if ((unsigned int)stride == w) {
            memcpy(dst_base, src, dst_row_bytes * h);
        } else {
            size_t src_stride_bytes = (size_t)stride * 4;
            for (unsigned int y = 0; y < h; y++) {
                memcpy(dst_base + (size_t)y * dst_row_bytes,
                       src + (size_t)y * src_stride_bytes, dst_row_bytes);
            }
        }
    } else {
        const uint32_t *src = static_cast<const uint32_t *>(src_base);
        for (unsigned int y = 0; y < h; y++) {
            rgba_to_bgrx_row(src + (size_t)y * (size_t)stride,
                             reinterpret_cast<uint32_t *>(dst_base + (size_t)y * dst_row_bytes), w);
        }
    }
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
        if (ensureDri3Pixmap(xbuf)) {
            if (m_present_supported) {
                xcb_present_pixmap(m_conn, m_win, xbuf->dri_pixmap, ++m_serial,
                                   0, 0, 0, 0, 0, 0, 0,
                                   XCB_PRESENT_OPTION_NONE, 0, 0, 0, 0, NULL);
            } else {
                xcb_copy_area(m_conn, xbuf->dri_pixmap, m_win, m_gc,
                              0, 0, 0, 0, (uint16_t)xbuf->width, (uint16_t)xbuf->height);
            }
            xcb_flush(m_conn);
        } else {
            void *vaddr_buf[16];
            memset(vaddr_buf, 0, sizeof(vaddr_buf));
            unsigned int w = (unsigned int)xbuf->width;
            unsigned int h = (unsigned int)xbuf->height;
            int stride = xbuf->stride > 0 ? xbuf->stride : (int)w;

            if (hybris_gralloc_lock(xbuf->handle, GRALLOC_USAGE_SW_READ_OFTEN, 0, 0, w, h, &vaddr_buf[0]) == 0 &&
                vaddr_buf[0] != NULL) {
                size_t row_bytes = (size_t)w * 4;
                size_t total_bytes = row_bytes * h;

                if (ensureShm(total_bytes)) {
                    convert_rows_to_bgrx(vaddr_buf[0], stride, (unsigned int)xbuf->format,
                                         m_shmaddr, row_bytes, w, h);
                    hybris_gralloc_unlock(xbuf->handle);
                    xcb_shm_put_image(m_conn, m_win, m_gc, (uint16_t)w, (uint16_t)h,
                                      0, 0, (uint16_t)w, (uint16_t)h, 0, 0, m_depth,
                                      XCB_IMAGE_FORMAT_Z_PIXMAP, 0, m_shmseg, 0);
                    xcb_flush(m_conn);
                } else {
                    if (m_scratch.size() < total_bytes)
                        m_scratch.resize(total_bytes);
                    convert_rows_to_bgrx(vaddr_buf[0], stride, (unsigned int)xbuf->format,
                                         m_scratch.data(), row_bytes, w, h);
                    hybris_gralloc_unlock(xbuf->handle);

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
