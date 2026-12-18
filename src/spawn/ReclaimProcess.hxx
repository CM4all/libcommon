// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#pragma once

#include "net/UniqueSocketDescriptor.hxx"

class FileDescriptor;

/**
 * Start the "reclaim" process which writes to the "memory.reclaim"
 * file of the specified cgroup on behalf of the client.  It receives
 * uint_least64_t values (the number of bytes to be reclaimed) on the
 * socket and sends an "int" response for each (0 on success or an
 * errno value).  It exits when the socket is closed or when the
 * calling process exits.
 *
 * Throws on error.
 *
 * @return the client side of the socket or an undefined socket if
 * the "memory.reclaim" file of the cgroup could not be opened
 */
UniqueSocketDescriptor
StartReclaimProcess(FileDescriptor group_fd);
