/*
 * frontend_resmgr.c - /dev/llm as a QNX Neutrino resource manager.
 *
 * STATUS: UNTESTED. Written against the QNX 8.0 resource-manager docs before
 * the SDP was installed; not yet compiled. See PLAN.md milestone M3.
 *
 * Design:
 *   - resmgr_attach() registers /dev/llm (S_IFCHR, 0666) in the path space.
 *   - A custom OCB (one per open()) carries a devllm_session, so every open file
 *     descriptor gets its own prompt/response exchange.
 *   - io_write appends to the session's prompt (resmgr_msgget pulls the payload).
 *   - io_read submits the prompt on first call, then blocks until the generator
 *     produces more text. The attribute lock is dropped while blocked so other
 *     clients (and writers) are not serialised behind a slow reader.
 *   - A dispatch thread pool serves concurrent clients. QNX message passing
 *     gives priority inheritance: a pool thread runs at the priority of the
 *     client it is serving.
 *   - The llama.cpp generator thread runs at normal priority on a runmask that
 *     excludes the control core (set in devllm_main.c via the platform layer).
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct llm_ocb;
#define IOFUNC_OCB_T struct llm_ocb
/* Thread-pool callbacks are the generic dispatch_* ones, so the pool's
 * context type must be dispatch_context_t (the QNX-documented idiom). */
#define THREAD_POOL_PARAM_T dispatch_context_t
#include <sys/iofunc.h>
#include <sys/dispatch.h>

#include "frontend.h"

struct llm_ocb {
    iofunc_ocb_t hdr; /* must be first */
    devllm_session *s;
};

static devllm *g_d;
static iofunc_attr_t g_attr;

static IOFUNC_OCB_T *llm_ocb_calloc(resmgr_context_t *ctp, IOFUNC_ATTR_T *attr)
{
    (void)ctp;
    (void)attr;
    struct llm_ocb *o = calloc(1, sizeof *o);
    if (!o)
        return NULL;
    o->s = devllm_session_open(g_d);
    if (!o->s) {
        free(o);
        return NULL;
    }
    return o;
}

static void llm_ocb_free(IOFUNC_OCB_T *o)
{
    devllm_session_close(o->s); /* write-only opens submit their prompt here */
    free(o);
}

static iofunc_funcs_t g_ocb_funcs = {
    .nfuncs = _IOFUNC_NFUNCS, .ocb_calloc = llm_ocb_calloc, .ocb_free = llm_ocb_free,
};
static iofunc_mount_t g_mount = { .funcs = &g_ocb_funcs };

const char *frontend_default_path(void) { return "/dev/llm"; }

static int llm_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int nonblock = 0;
    int status = iofunc_read_verify(ctp, msg, (void *)ocb, &nonblock);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    char buf[4096];
    size_t want = _IO_READ_GET_NBYTES(msg);
    if (want > sizeof buf)
        want = sizeof buf;

    /* Don't hold the attribute lock while waiting for tokens. */
    iofunc_attr_unlock(&g_attr);
    ssize_t r = devllm_session_read(ocb->s, buf, want, nonblock);
    iofunc_attr_lock(&g_attr);

    if (r == -EAGAIN)
        return EAGAIN;
    if (r < 0)
        return EIO;
    ocb->hdr.offset += r;
    if (r > 0)
        ocb->hdr.attr->flags |= IOFUNC_ATTR_ATIME;
    MsgReply(ctp->rcvid, r, buf, (size_t)r);
    return _RESMGR_NOREPLY;
}

static int llm_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, (void *)ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    char *buf = malloc(nbytes ? nbytes : 1);
    if (!buf)
        return ENOMEM;
    if (nbytes && resmgr_msgget(ctp, buf, nbytes, sizeof(msg->i)) == -1) {
        int e = errno;
        free(buf);
        return e;
    }
    int rc = devllm_session_write(ocb->s, buf, nbytes);
    free(buf);
    if (rc < 0)
        return -rc;
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    if (nbytes)
        ocb->hdr.attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return _RESMGR_NPARTS(0);
}

int frontend_run(devllm *d, const char *path)
{
    g_d = d;
    static resmgr_connect_funcs_t connect_funcs;
    static resmgr_io_funcs_t io_funcs;

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 4096;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = llm_read;
    io_funcs.write = llm_write;

    iofunc_attr_init(&g_attr, S_IFCHR | 0666, NULL, NULL);
    g_attr.mount = &g_mount;

    int id = resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &g_attr);
    if (id == -1) {
        fprintf(stderr, "[devllm] resmgr_attach(%s): %s\n", path, strerror(errno));
        return 1;
    }
    fprintf(stderr, "[devllm] resource manager attached at %s\n", path);

    thread_pool_attr_t tpa;
    memset(&tpa, 0, sizeof tpa);
    tpa.handle = dpp;
    tpa.context_alloc = dispatch_context_alloc;
    tpa.block_func = dispatch_block;
    tpa.unblock_func = dispatch_unblock;
    tpa.handler_func = dispatch_handler;
    tpa.context_free = dispatch_context_free;
    tpa.lo_water = 2;
    tpa.increment = 1;
    tpa.hi_water = 8;
    tpa.maximum = 32; /* each blocked reader holds one pool thread */

    thread_pool_t *tp = thread_pool_create(&tpa, POOL_FLAG_USE_SELF);
    if (!tp) {
        perror("thread_pool_create");
        return 1;
    }
    thread_pool_start(tp); /* does not return with POOL_FLAG_USE_SELF */
    return 0;
}
