// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "spawn/SyscallFilter.hxx"
#include "spawn/SeccompFilter.hxx"

#include <gtest/gtest.h>

#include <cassert>
#include <cerrno>
#include <cstdint>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef __x86_64__
#include <linux/net.h> // for SYS_SETSOCKOPT, SYS_SOCKETPAIR
#include <sys/mman.h>
#endif

static struct ip_mreq
MakeMembershipRequest() noexcept
{
	struct ip_mreq mreq{};
	mreq.imr_multiaddr.s_addr = htonl(0xe00000fb); // 224.0.0.251
	mreq.imr_interface.s_addr = htonl(INADDR_LOOPBACK);
	return mreq;
}

/**
 * @return 0 on success, an errno value on error
 */
static int
AddMembership(int fd) noexcept
{
	const auto mreq = MakeMembershipRequest();
	return setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
			  &mreq, sizeof(mreq)) == 0
		? 0
		: errno;
}

#if __SIZEOF_LONG__ == 8

/**
 * Like AddMembership(), but pass "level" and "optname" as 64 bit
 * values to the raw system call.
 */
static int
AddMembershipRaw(int fd, long level, long optname) noexcept
{
	const auto mreq = MakeMembershipRequest();
	return syscall(SYS_setsockopt, long{fd}, level, optname,
		       &mreq, long{sizeof(mreq)}) == 0
		? 0
		: errno;
}

#endif

#ifdef __x86_64__

/**
 * Like AddMembership(), but call setsockopt() via the i386
 * socketcall() multiplexer.
 */
static int
AddMembershipSocketcall(int fd) noexcept
{
	/* the i386 ABI needs 32 bit pointers */
	void *const p = mmap(nullptr, 4096, PROT_READ|PROT_WRITE,
			     MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT, -1, 0);
	assert(p != MAP_FAILED);

	auto *const args = static_cast<uint32_t *>(p);
	auto *const mreq = reinterpret_cast<struct ip_mreq *>(args + 8);
	*mreq = MakeMembershipRequest();

	args[0] = fd;
	args[1] = IPPROTO_IP;
	args[2] = IP_ADD_MEMBERSHIP;
	args[3] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mreq));
	args[4] = sizeof(*mreq);

	int result;
	asm volatile("int $0x80"
		     : "=a"(result)
		     : "a"(102 /* __NR_socketcall on i386 */),
		       "b"(SYS_SETSOCKOPT),
		       "c"(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(args)))
		     : "r8", "r9", "r10", "r11", "memory");

	munmap(p, 4096);
	return -result;
}

#endif

/**
 * Runs in a child process.
 *
 * @return the exit status
 */
static int
CheckForbidMulticast()
{
	const int fd = socket(AF_INET, SOCK_DGRAM, 0);
	assert(fd >= 0);

	/* same order as in SpawnChildProcess() */
	Seccomp::Filter sf{SCMP_ACT_ALLOW};
	sf.AddSecondaryArchs();
	BuildSyscallFilter(sf);
	ForbidMulticast(sf);
	sf.Load();

	if (AddMembership(fd) != EPERM)
		return 1;

#if __SIZEOF_LONG__ == 8
	/* the kernel ignores the upper 32 bits of "int" parameters */
	if (AddMembershipRaw(fd, 1L << 32 | IPPROTO_IP,
			     IP_ADD_MEMBERSHIP) != EPERM)
		return 4;

	if (AddMembershipRaw(fd, IPPROTO_IP,
			     1L << 32 | IP_ADD_MEMBERSHIP) != EPERM)
		return 5;
#endif

	/* other options are still allowed */
	if (int value = 1;
	    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
		       &value, sizeof(value)) < 0)
		return 2;

#ifdef __x86_64__
	if (AddMembershipSocketcall(fd) != EPERM)
		return 3;
#endif

	return 0;
}

TEST(SyscallFilter, ForbidMulticast)
{
	EXPECT_EXIT(_exit(CheckForbidMulticast()),
		    testing::ExitedWithCode(0), "");
}

/**
 * @return 0 on success, an errno value on error
 */
static int
SocketPair(int domain) noexcept
{
	int sv[2];
	if (socketpair(domain, SOCK_DGRAM, 0, sv) < 0)
		return errno;

	close(sv[0]);
	close(sv[1]);
	return 0;
}

#ifdef __x86_64__

/**
 * Like SocketPair(), but call socketpair() via the i386 socketcall()
 * multiplexer.
 */
static int
SocketPairSocketcall(int domain) noexcept
{
	/* the i386 ABI needs 32 bit pointers */
	void *const p = mmap(nullptr, 4096, PROT_READ|PROT_WRITE,
			     MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT, -1, 0);
	assert(p != MAP_FAILED);

	auto *const args = static_cast<uint32_t *>(p);
	auto *const sv = reinterpret_cast<int *>(args + 8);

	args[0] = domain;
	args[1] = SOCK_DGRAM;
	args[2] = 0;
	args[3] = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(sv));

	int result;
	asm volatile("int $0x80"
		     : "=a"(result)
		     : "a"(102 /* __NR_socketcall on i386 */),
		       "b"(SYS_SOCKETPAIR),
		       "c"(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(args)))
		     : "r8", "r9", "r10", "r11", "memory");

	if (result == 0) {
		close(sv[0]);
		close(sv[1]);
	}

	munmap(p, 4096);
	return -result;
}

#endif

/**
 * Runs in a child process.
 *
 * @return the exit status
 */
static int
CheckSocketDomains()
{
	/* without the filter, the kernel rejects this differently */
	if (SocketPair(AF_NETLINK) == EAFNOSUPPORT)
		return 1;

	Seccomp::Filter sf{SCMP_ACT_ALLOW};
	sf.AddSecondaryArchs();
	BuildSyscallFilter(sf);
	sf.Load();

	if (const int fd = socket(AF_NETLINK, SOCK_DGRAM, 0); fd >= 0 ||
	    errno != EAFNOSUPPORT)
		return 2;

	if (SocketPair(AF_NETLINK) != EAFNOSUPPORT)
		return 3;

	if (SocketPair(AF_LOCAL) != 0)
		return 4;

#ifdef __x86_64__
	if (SocketPairSocketcall(AF_NETLINK) != EAFNOSUPPORT)
		return 5;
#endif

	return 0;
}

TEST(SyscallFilter, SocketDomains)
{
	EXPECT_EXIT(_exit(CheckSocketDomains()),
		    testing::ExitedWithCode(0), "");
}
