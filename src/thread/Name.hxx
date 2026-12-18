// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include <sys/prctl.h>

static inline void
SetThreadName(const char *name) noexcept
{
	prctl(PR_SET_NAME, (unsigned long)name, 0, 0, 0);
}

