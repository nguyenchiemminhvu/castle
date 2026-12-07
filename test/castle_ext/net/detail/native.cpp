#include <gtest/gtest.h>

#include "castle_ext/net/detail/native.hpp"

#if CASTLE_USING_LINUX_BSD_SOCKET
    #include <errno.h>
    #include <stddef.h>
    #include <string.h>
    #include <sys/socket.h>
    #include <sys/un.h>
    #include <unistd.h>
#endif

namespace
{

using castle::net::endpoint;
using castle::net::address_family;
using castle::size_type;
namespace nd = castle::net::detail;

#if CASTLE_USING_LINUX_BSD_SOCKET

endpoint make_ipv6(uint8_t first, uint8_t second, uint16_t port)
{
    uint8_t bytes[16] = {};
    bytes[0] = first;
    bytes[1] = second;
    bytes[15] = 0x01U;
    return endpoint::ipv6(bytes, port);
}

TEST(NetNativeDetail, RejectsOversizedTransfersBeforeTouchingTheSocket)
{
    size_type sent = 99U;
    size_type received = 99U;
    bool truncated = true;
    const size_type too_large = static_cast<size_type>(-1);
    EXPECT_EQ(nd::send_bytes(-1, nullptr, too_large, nullptr, sent, nullptr), castle::status::out_of_range);
    EXPECT_EQ(sent, 0U);
    EXPECT_EQ(nd::receive_bytes(-1, nullptr, too_large, nullptr, false, received, truncated, nullptr),
              castle::status::out_of_range);
    EXPECT_EQ(received, 0U);
    EXPECT_FALSE(truncated);
}

TEST(NetNativeDetail, RejectsInvalidMembershipAndReportsDescriptorFailures)
{
    const endpoint v4_local = endpoint::loopback_ipv4(0U);
    const endpoint v4_group = endpoint::ipv4(239U, 255U, 0U, 1U, 30490U);
    const endpoint v4_unicast = endpoint::ipv4(192U, 168U, 10U, 5U, 30490U);
    const endpoint v6_local = endpoint::loopback_ipv6(0U);
    const endpoint v6_group = make_ipv6(0xFFU, 0x02U, 30490U);
    const endpoint v6_unicast = make_ipv6(0x20U, 0x01U, 30490U);
    endpoint scratch;
    int system_error = 0;

    EXPECT_EQ(nd::set_multicast_membership(-1, v4_group, v6_local, true, &system_error),
              castle::status::invalid_argument);
    EXPECT_EQ(nd::set_multicast_membership(-1, v4_unicast, v4_local, true, &system_error),
              castle::status::invalid_argument);
    EXPECT_EQ(nd::set_multicast_membership(-1, v6_unicast, v6_local, true, &system_error),
              castle::status::invalid_argument);
    EXPECT_EQ(nd::set_multicast_membership(-1, v4_group, v4_local, true, &system_error),
              castle::status::system_call_error);
    EXPECT_EQ(system_error, EBADF);
    EXPECT_EQ(nd::set_multicast_membership(-1, v6_group, v6_local, false, &system_error),
              castle::status::system_call_error);
    EXPECT_EQ(system_error, EBADF);

    EXPECT_EQ(nd::query_endpoint(-1, true, scratch, &system_error), castle::status::system_call_error);
    EXPECT_EQ(system_error, EBADF);
    EXPECT_EQ(nd::query_endpoint(-1, false, scratch, &system_error), castle::status::system_call_error);
    EXPECT_EQ(system_error, EBADF);
}

TEST(NetNativeDetail, ConfiguresMulticastOptionsOnRealSockets)
{
    int system_error = 0;
    const endpoint v4_local = endpoint::loopback_ipv4(0U);
    const endpoint v4_group = endpoint::ipv4(239U, 255U, 0U, 1U, 30490U);
    castle::io::fd::basic_fd v4_socket;
    ASSERT_EQ(nd::open_socket(address_family::ipv4, false, true, v4_socket, &system_error), castle::status::ok);
    const int v4 = v4_socket.native_handle();
    EXPECT_EQ(nd::set_multicast_membership(v4, v4_group, v4_local, true, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_membership(v4, v4_group, v4_local, false, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_loopback(v4, address_family::ipv4, true, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_ttl(v4, address_family::ipv4, 4U, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_interface(v4, v4_local, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_ttl(-1, address_family::ipv4, 4U, &system_error),
              castle::status::system_call_error);
    EXPECT_EQ(nd::set_multicast_interface(-1, v4_local, &system_error), castle::status::system_call_error);
    EXPECT_EQ(nd::set_multicast_loopback(-1, address_family::ipv4, true, &system_error),
              castle::status::system_call_error);

    const endpoint v6_local = endpoint::loopback_ipv6(0U);
    const endpoint v6_group = make_ipv6(0xFFU, 0x02U, 30490U);
    castle::io::fd::basic_fd v6_socket;
    ASSERT_EQ(nd::open_socket(address_family::ipv6, false, true, v6_socket, &system_error), castle::status::ok);
    const int v6 = v6_socket.native_handle();
    EXPECT_EQ(nd::set_multicast_loopback(v6, address_family::ipv6, true, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_ttl(v6, address_family::ipv6, 4U, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_interface(v6, v6_local, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_membership(v6, v6_group, v6_local, true, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_membership(v6, v6_group, v6_local, false, &system_error), castle::status::ok);
    EXPECT_EQ(nd::set_multicast_ttl(-1, address_family::ipv6, 4U, &system_error),
              castle::status::system_call_error);
    EXPECT_EQ(nd::set_multicast_interface(-1, v6_local, &system_error), castle::status::system_call_error);

    // Families outside the address_family enum are rejected without a system call.
    const auto unknown_family = static_cast<address_family>(0U);
    EXPECT_EQ(nd::set_multicast_loopback(v4, unknown_family, true, &system_error),
              castle::status::invalid_argument);
    EXPECT_EQ(nd::set_multicast_ttl(v4, unknown_family, 4U, &system_error), castle::status::invalid_argument);
}

TEST(NetNativeDetail, DecodesOnlyInternetFamilyAddressesWithFullLength)
{
    struct sockaddr_storage storage = {};
    endpoint decoded;
    storage.ss_family = AF_INET;
    EXPECT_EQ(nd::from_native_endpoint(storage, 2U, decoded), castle::status::parse_error);
    storage.ss_family = AF_INET6;
    EXPECT_EQ(nd::from_native_endpoint(storage, 4U, decoded), castle::status::parse_error);
    storage.ss_family = AF_UNIX;
    EXPECT_EQ(nd::from_native_endpoint(storage, sizeof(storage), decoded), castle::status::parse_error);
}

TEST(NetNativeDetail, RejectsUnixPeersOnReceiveAndAcceptAndNonSocketQueries)
{
    int system_error = 0;
    int pair[2] = {-1, -1};
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_DGRAM, 0, pair), 0);
    const char datagram[4] = {'h', 'i', '!', '!'};
    size_type sent = 0U;
    size_type received = 0U;
    bool truncated = false;
    char buffer[2]{};

    // An unnamed peer reports an address family that has no endpoint form.
    ASSERT_EQ(nd::send_bytes(pair[0], datagram, sizeof(datagram), nullptr, sent, &system_error),
              castle::status::ok);
    endpoint source;
    EXPECT_EQ(nd::receive_bytes(pair[1], buffer, sizeof(buffer), &source, true, received, truncated,
                                &system_error),
              castle::status::parse_error);

    // Without a source requested, a datagram longer than the buffer is truncated.
    ASSERT_EQ(nd::send_bytes(pair[0], datagram, sizeof(datagram), nullptr, sent, &system_error),
              castle::status::ok);
    EXPECT_EQ(nd::receive_bytes(pair[1], buffer, sizeof(buffer), nullptr, true, received, truncated,
                                &system_error),
              castle::status::ok);
    EXPECT_EQ(received, 2U);
    EXPECT_TRUE(truncated);
    ::close(pair[0]);
    ::close(pair[1]);

    // Accepting from an abstract-namespace Unix listener yields a peer that cannot be decoded.
    const int listener = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    ASSERT_GE(listener, 0);
    struct sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    const char name[] = "castle-native-accept-test";
    ::memcpy(address.sun_path + 1, name, sizeof(name) - 1U);
    const socklen_t address_length =
        static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1U + sizeof(name) - 1U);
    ASSERT_EQ(::bind(listener, reinterpret_cast<struct sockaddr*>(&address), address_length), 0);
    ASSERT_EQ(::listen(listener, 1), 0);

    castle::io::fd::basic_fd accepted;
    endpoint remote;
    EXPECT_EQ(nd::accept_socket(listener, true, accepted, remote, &system_error), castle::status::empty);

    const int client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    ASSERT_GE(client, 0);
    ASSERT_EQ(::connect(client, reinterpret_cast<struct sockaddr*>(&address), address_length), 0);
    EXPECT_EQ(nd::accept_socket(listener, true, accepted, remote, &system_error),
              castle::status::parse_error);
    ::close(client);
    ::close(listener);

    // A pipe is pollable but is not a socket, so SO_ERROR and getpeername() both fail.
    int pipe_fds[2] = {-1, -1};
    ASSERT_EQ(::pipe(pipe_fds), 0);
    EXPECT_EQ(nd::finish_connect_socket(pipe_fds[1], 0, &system_error), castle::status::system_call_error);
    EXPECT_EQ(system_error, ENOTSOCK);
    ::close(pipe_fds[0]);
    ::close(pipe_fds[1]);
}

#endif

} // namespace


