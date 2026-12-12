/* SPDX-License-Identifier: MIT */
#ifndef CT_FRONTEND_H
#define CT_FRONTEND_H

#include "devllm.h"

/* Default path served by this front end ("/dev/llm" on QNX). */
const char *frontend_default_path(void);

/* Serve `d` at `path` until SIGINT/SIGTERM. Returns a process exit code. */
int frontend_run(devllm *d, const char *path);

#endif
