// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ReclaimProcess.hxx"
#include "spawn/config.h"
#include "system/linux/clone3.h"
#include "system/linux/CloseRange.hxx"
#include "system/Error.hxx"
#include "system/ProcessName.hxx"
#include "net/SocketPair.hxx"
#include "io/FileAt.hxx"
#include "io/UniqueFileDescriptor.hxx"
#include "util/Sanitizer.hxx"
#include "util/SpanCast.hxx"

#ifdef HAVE_LIBCAP
#include "lib/cap/State.hxx"
#endif

#ifdef HAVE_LIBSECCOMP
#include "SeccompFilter.hxx"
#endif

#include <fmt/format.h> // for fmt::format_int

#include <cassert>
#include <cerrno>
#include <cstdint>

#include <fcntl.h> // for O_WRONLY
#include <limits.h> // for UINT_MAX
#include <signal.h>
#include <sys/prctl.h>
#include <sys/socket.h> // for SOCK_SEQPACKET
#include <unistd.h>

static void
DropCapabilities()
{
#ifdef HAVE_LIBCAP
	CapabilityState state = CapabilityState::Empty();
	state.Install();
#endif // HAVE_LIBCAP
}

/**
 * Install a very strict seccomp filter which allows only reading
 * from the socket (STDIN_FILENO), writing to the socket and to
 * "memory.reclaim" (STDOUT_FILENO) and exiting.
 */
static void
LimitSysCalls()
{
#ifdef HAVE_LIBSECCOMP
	using Seccomp::Arg;

	Seccomp::Filter sf{SCMP_ACT_KILL};

	sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(read), Arg(0) == STDIN_FILENO);
	sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(write), Arg(0) == STDIN_FILENO);
	sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(write), Arg(0) == STDOUT_FILENO);
	sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(exit_group));
	sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(exit));

	/* seccomp_load() may call free(), which may attempt to give
	   heap memory back to the kernel using brk() - this rule
	   ignores this (to prevent SIGKILL) */
	sf.AddRule(SCMP_ACT_ERRNO(ENOMEM), SCMP_SYS(brk));

	if constexpr (HaveAddressSanitizer()) {
		/* needed by libasan (if AddressSanitizer is
		   enabled) */
		sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(sigaltstack));
		sf.AddRule(SCMP_ACT_ALLOW, SCMP_SYS(mmap));
	}

	sf.Load();
#endif // HAVE_LIBSECCOMP
}

[[noreturn]]
static void
RunReclaimProcess() noexcept
{
	const FileDescriptor socket{STDIN_FILENO}, reclaim_fd{STDOUT_FILENO};

	while (true) {
		uint_least64_t amount;
		if (socket.Read(ReferenceAsWritableBytes(amount)) != sizeof(amount))
			/* EOF or error */
			break;

		const fmt::format_int s{amount};
		const int error = reclaim_fd.Write(AsBytes(std::string_view{s.data(), s.size()})) < 0
			? errno
			: 0;

		if (socket.Write(ReferenceAsBytes(error)) < 0)
			break;
	}

	_exit(EXIT_SUCCESS);
}

UniqueSocketDescriptor
StartReclaimProcess(FileDescriptor group_fd)
{
	UniqueFileDescriptor reclaim_fd;
	if (!reclaim_fd.Open({group_fd, "memory.reclaim"}, O_WRONLY))
		/* requires Linux 5.19 (and write permission) */
		return {};

	auto [for_client, for_process] = CreateSocketPair(SOCK_SEQPACKET);

	const pid_t parent_pid = getpid();

	/* no exit_signal: like the "scope" process, this one is not
	   reaped by the spawner's zombie reaper */
	const struct clone_args clone_args{};

	const int pid = clone3(&clone_args, sizeof(clone_args));
	if (pid < 0)
		throw MakeErrno("clone() failed");

	if (pid == 0) {
		SetProcessName("reclaim");

		/* get killed when the spawner exits, even while
		   writing to "memory.reclaim" */
		prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);
		if (getppid() != parent_pid)
			_exit(EXIT_FAILURE);

		DropCapabilities();

		assert(for_process.Get() > STDERR_FILENO);
		assert(reclaim_fd.Get() > STDERR_FILENO);

		for_process.ToFileDescriptor().CheckDuplicate(FileDescriptor{STDIN_FILENO});
		reclaim_fd.CheckDuplicate(FileDescriptor{STDOUT_FILENO});
		sys_close_range(3, UINT_MAX, 0);

		LimitSysCalls();

		RunReclaimProcess();
	}

	return std::move(for_client);
}
