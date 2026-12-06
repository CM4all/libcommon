// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

/*
 * This test runs in a new user and network namespace, where it may
 * use raw sockets to forge ICMP echo replies.
 */

#include "event/net/PingClient.hxx"
#include "event/FineTimerEvent.hxx"
#include "event/Loop.hxx"
#include "net/IPv4Address.hxx"
#include "net/InetChecksum.hxx"

#include <gtest/gtest.h>

#include <array>
#include <cstring>

#include <fcntl.h>
#include <net/if.h>
#include <netinet/ip.h>
#include <netinet/ip_icmp.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

struct Handler final : PingClientHandler {
	EventLoop &event_loop;

	unsigned n_responses = 0, n_errors = 0;

	explicit Handler(EventLoop &_event_loop) noexcept
		:event_loop(_event_loop) {}

	void PingResponse() noexcept override {
		++n_responses;
		event_loop.Break();
	}

	void PingError(std::exception_ptr) noexcept override {
		++n_errors;
		event_loop.Break();
	}
};

struct Breaker {
	EventLoop &event_loop;
	FineTimerEvent timer{event_loop, BIND_THIS_METHOD(OnTimer)};

	explicit Breaker(EventLoop &_event_loop) noexcept
		:event_loop(_event_loop) {}

	void Run(Event::Duration d) noexcept {
		timer.Schedule(d);
		event_loop.Run();
		timer.Cancel();
	}

private:
	void OnTimer() noexcept {
		event_loop.Break();
	}
};

struct EchoRequest {
	uint32_t source_be;
	uint16_t id, sequence;
};

} // anonymous namespace

static bool
WriteFile(const char *path, const char *value) noexcept
{
	const int fd = open(path, O_WRONLY);
	if (fd < 0)
		return false;

	const ssize_t length = strlen(value);
	const bool success = write(fd, value, length) == length;
	close(fd);
	return success;
}

/**
 * Enter a new user and network namespace, with the loopback
 * interface up.
 */
static bool
EnterNamespace() noexcept
{
	const uid_t uid = getuid();
	const gid_t gid = getgid();

	if (unshare(CLONE_NEWUSER|CLONE_NEWNET) < 0)
		return false;

	char buffer[64];
	snprintf(buffer, sizeof(buffer), "0 %u 1", (unsigned)uid);
	if (!WriteFile("/proc/self/setgroups", "deny") ||
	    !WriteFile("/proc/self/uid_map", buffer))
		return false;

	snprintf(buffer, sizeof(buffer), "0 %u 1", (unsigned)gid);
	if (!WriteFile("/proc/self/gid_map", buffer))
		return false;

	const int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return false;

	struct ifreq ifr{};
	strcpy(ifr.ifr_name, "lo");
	bool success = ioctl(fd, SIOCGIFFLAGS, &ifr) == 0;
	if (success) {
		ifr.ifr_flags |= IFF_UP;
		success = ioctl(fd, SIOCSIFFLAGS, &ifr) == 0;
	}

	close(fd);
	if (!success)
		return false;

	/* allow ICMP datagram sockets for our (only) group */
	return WriteFile("/proc/sys/net/ipv4/ping_group_range", "0 0");
}

/**
 * Wait for an echo request on the given raw ICMP socket.
 */
static bool
ReceiveEchoRequest(int fd, EchoRequest &request) noexcept
{
	while (true) {
		std::byte buffer[256];
		const ssize_t nbytes = recv(fd, buffer, sizeof(buffer), 0);
		if (nbytes < (ssize_t)sizeof(struct iphdr))
			return false;

		struct iphdr ip;
		memcpy(&ip, buffer, sizeof(ip));

		const std::size_t ip_size = ip.ihl * 4;
		struct icmphdr icmp;
		if ((std::size_t)nbytes < ip_size + sizeof(icmp))
			return false;

		memcpy(&icmp, buffer + ip_size, sizeof(icmp));
		if (icmp.type != ICMP_ECHO)
			continue;

		request.source_be = ip.saddr;
		request.id = icmp.un.echo.id;
		request.sequence = icmp.un.echo.sequence;
		return true;
	}
}

/**
 * Send an echo reply with a forged source address.
 */
static bool
SendEchoReply(int fd, const EchoRequest &request,
	      uint32_t source_be) noexcept
{
	struct Packet {
		struct iphdr ip;
		struct icmphdr icmp;
		std::array<std::byte, 8> payload;
	} packet{};

	static_assert(sizeof(packet) == 20 + 8 + 8);

	packet.ip.version = 4;
	packet.ip.ihl = 5;
	packet.ip.ttl = 64;
	packet.ip.protocol = IPPROTO_ICMP;
	packet.ip.tot_len = htons(sizeof(packet));
	packet.ip.saddr = source_be;
	packet.ip.daddr = request.source_be;

	packet.icmp.type = ICMP_ECHOREPLY;
	packet.icmp.un.echo.id = request.id;
	packet.icmp.un.echo.sequence = request.sequence;
	packet.icmp.checksum = InetChecksum{}.UpdateT(packet.icmp)
		.Update(packet.payload).Finish();

	struct sockaddr_in sin{};
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = request.source_be;

	return sendto(fd, &packet, sizeof(packet), 0,
		      (const struct sockaddr *)&sin, sizeof(sin)) == sizeof(packet);
}

/**
 * Runs in a child process.
 *
 * @return the exit status; 77 means "skip"
 */
static int
CheckForgedSource() noexcept
{
	if (!EnterNamespace())
		return 77;

	/* answer echo requests only with our forged replies */
	if (!WriteFile("/proc/sys/net/ipv4/icmp_echo_ignore_all", "1"))
		return 1;

	const int icmp_fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
	const int raw_fd = socket(AF_INET, SOCK_RAW, IPPROTO_RAW);
	if (icmp_fd < 0 || raw_fd < 0)
		return 2;

	const struct timeval timeout{.tv_sec = 1, .tv_usec = 0};
	setsockopt(icmp_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

	EventLoop event_loop;
	Handler handler{event_loop};
	Breaker breaker{event_loop};
	PingClient client{event_loop, handler};

	client.Start(IPv4Address{127, 0, 0, 2, 0});

	EchoRequest request;
	if (!ReceiveEchoRequest(icmp_fd, request))
		return 3;

	/* a reply from another host must be ignored */
	if (!SendEchoReply(raw_fd, request, IPv4Address{127, 0, 0, 3, 0}.GetNumericAddressBE()))
		return 4;

	breaker.Run(std::chrono::milliseconds{100});
	if (handler.n_responses != 0 || handler.n_errors != 0)
		return 5;

	/* a reply from the pinged host is accepted */
	if (!SendEchoReply(raw_fd, request, IPv4Address{127, 0, 0, 2, 0}.GetNumericAddressBE()))
		return 6;

	breaker.Run(std::chrono::seconds{1});
	if (handler.n_responses != 1 || handler.n_errors != 0)
		return 7;

	return 0;
}

TEST(PingClient, ForgedSource)
{
	const pid_t pid = fork();
	ASSERT_GE(pid, 0);

	if (pid == 0)
		_exit(CheckForgedSource());

	int status;
	ASSERT_EQ(waitpid(pid, &status, 0), pid);
	ASSERT_TRUE(WIFEXITED(status));

	if (WEXITSTATUS(status) == 77)
		GTEST_SKIP() << "Namespaces not available";

	EXPECT_EQ(WEXITSTATUS(status), 0);
}
