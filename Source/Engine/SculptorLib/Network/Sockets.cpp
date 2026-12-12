#include "SculptorLibWindows.h"
#include "Sockets.h"
#include "Utility/String/InlineString.h"
#include "Assertions/Assertions.h"

#pragma comment(lib, "Ws2_32.lib")


namespace spt::lib::net
{

namespace impl
{

constexpr SizeType maxNumericHostLength = 15;

Bool EnsureWinsock()
{
	static const int startupResult = []()
	{
		WSADATA data{};
		return ::WSAStartup(MAKEWORD(2, 2), &data);
	}();

	SPT_CHECK_MSG(startupResult == 0, "Failed to initialize Winsock: {}", startupResult);
	return startupResult == 0;
}

ESocketError MapLastError()
{
	switch (::WSAGetLastError())
	{
	case WSAEWOULDBLOCK:   return ESocketError::WouldBlock;
	case WSAECONNRESET:
	case WSAECONNABORTED:
	case WSAESHUTDOWN:
	case WSAEDISCON:       return ESocketError::Closed;
	case WSAECONNREFUSED:  return ESocketError::Refused;
	case WSAETIMEDOUT:     return ESocketError::TimedOut;
	case WSAEADDRINUSE:    return ESocketError::AddressInUse;
	case WSAEAFNOSUPPORT:
	case WSAEADDRNOTAVAIL: return ESocketError::InvalidAddress;
	default:               return ESocketError::Failed;
	}
}

Uint16 ReadPort(const sockaddr_in& address)
{
	if (address.sin_family != AF_INET)
	{
		return 0;
	}

	return ::ntohs(address.sin_port);
}

Uint16 ReadPort(const GenericSocket& socket)
{
	return ReadPort(*reinterpret_cast<const sockaddr_in*>(socket.GetAddress()));
}

Bool IsValid(const GenericSocket& socket)
{
	const auto* address = reinterpret_cast<const sockaddr_in*>(socket.GetAddress());
	return address->sin_family == AF_INET;
}

struct SocketGuard
{
	SOCKET handle = INVALID_SOCKET;

	SocketGuard() = default;
	~SocketGuard()
	{
		if (handle != INVALID_SOCKET)
		{
			::closesocket(handle);
		}
	}

	SocketGuard(const SocketGuard&) = delete;
	SocketGuard& operator=(const SocketGuard&) = delete;

	Uint64 Release()
	{
		const SOCKET released = handle;
		handle = INVALID_SOCKET;
		return static_cast<Uint64>(released);
	}
};


short ToPollEvents(ESocketPollEvent interest)
{
	short events = 0;
	if (HasAnyFlag(interest, ESocketPollEvent::Read))
	{
		events |= POLLRDNORM;
	}
	if (HasAnyFlag(interest, ESocketPollEvent::Write))
	{
		events |= POLLWRNORM;
	}

	return events;
}

ESocketPollEvent FromPollEvents(short revents)
{
	ESocketPollEvent ready = ESocketPollEvent::None;
	if ((revents & (POLLRDNORM | POLLRDBAND)) != 0)
	{
		AddFlag(ready, ESocketPollEvent::Read);
	}
	if ((revents & POLLWRNORM) != 0)
	{
		AddFlag(ready, ESocketPollEvent::Write);
	}
	if ((revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
	{
		AddFlag(ready, ESocketPollEvent::Error);
	}

	return ready;
}

} // impl

//////////////////////////////////////////////////////////////////////////////////////////////////
// SocketAddress =================================================================================

ValueOrError<SocketAddress, ESocketError> SocketAddress::TryParse(const char* host, Uint16 port)
{
	static_assert(sizeof(sockaddr_in) <= sizeof(GenericSocket));

	SPT_CHECK(!!host);
	SPT_CHECK(port > 0u);

	if (strcmp(host, "localhost") == 0)
	{
		return Loopback(port);
	}

	impl::EnsureWinsock();

	sockaddr_in ipv4{};
	if (::inet_pton(AF_INET, host, &ipv4.sin_addr) != 1)
	{
		return ESocketError::InvalidAddress;
	}

	ipv4.sin_family = AF_INET;
	ipv4.sin_port   = ::htons(port);

	SocketAddress address;
	std::memcpy(&address.m_socketImpl, &ipv4, sizeof(ipv4));
	return address;
}

SocketAddress SocketAddress::Parse(const char* host, Uint16 port)
{
	const ValueOrError<SocketAddress, ESocketError> result = TryParse(host, port);
	SPT_CHECK_MSG(!!result, "Failed to parse socket address: {}:{}", host, port);
	return result.GetValue();
}

SocketAddress SocketAddress::Loopback(Uint16 port)
{
	SocketAddress address;
	auto* ipv4            = reinterpret_cast<sockaddr_in*>(&address.m_socketImpl);
	ipv4->sin_family      = AF_INET;
	ipv4->sin_port        = ::htons(port);
	ipv4->sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
	return address;
}

SocketAddress SocketAddress::Any(Uint16 port)
{
	SocketAddress address;
	auto* ipv4            = reinterpret_cast<sockaddr_in*>(&address.m_socketImpl);
	ipv4->sin_family      = AF_INET;
	ipv4->sin_port        = ::htons(port);
	ipv4->sin_addr.s_addr = ::htonl(INADDR_ANY);
	return address;
}

Uint16 SocketAddress::GetPort() const
{
	return impl::ReadPort(m_socketImpl);
}

Bool SocketAddress::IsValid() const
{
	return impl::IsValid(m_socketImpl);
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// TcpSocket =====================================================================================

TcpSocket::TcpSocket(Uint64 handle)
	: m_handle(handle)
{
	SPT_CHECK(handle != s_invalidHandle);
}

TcpSocket::~TcpSocket()
{
	Close();
}

TcpSocket::TcpSocket(TcpSocket&& other) noexcept
	: m_handle(other.m_handle)
{
	other.m_handle = s_invalidHandle;
}

TcpSocket& TcpSocket::operator=(TcpSocket&& other) noexcept
{
	if (this != &other)
	{
		Close();
		m_handle = other.m_handle;
		other.m_handle = s_invalidHandle;
	}

	return *this;
}

ValueOrError<TcpSocket, ESocketError> TcpSocket::Connect(const SocketAddress& address)
{
	const ValueOrError<Uint64, ESocketError> opened = CreateHandle(address);
	if (!opened)
	{
		return opened.GetError();
	}

	impl::SocketGuard guard;
	guard.handle = static_cast<SOCKET>(opened.GetValue());

	const auto* sockAddr = reinterpret_cast<const sockaddr*>(&address.m_socketImpl);
	if (::connect(guard.handle, sockAddr, sizeof(sockaddr_in)) == SOCKET_ERROR)
	{
		return impl::MapLastError();
	}

	return TcpSocket(guard.Release());
}

ValueOrError<TcpSocket, ESocketError> TcpSocket::Listen(const SocketAddress& address, Int32 backlog)
{
	const ValueOrError<Uint64, ESocketError> opened = CreateHandle(address);
	if (!opened)
	{
		return opened.GetError();
	}

	impl::SocketGuard guard;
	guard.handle = static_cast<SOCKET>(opened.GetValue());

	const int exclusiveUse = 1;
	if (::setsockopt(guard.handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusiveUse), sizeof(exclusiveUse)) == SOCKET_ERROR)
	{
		return ESocketError::Failed;
	}

	const auto* sockAddr = reinterpret_cast<const sockaddr*>(&address.m_socketImpl);
	if (::bind(guard.handle, sockAddr, sizeof(sockaddr_in)) == SOCKET_ERROR)
	{
		return impl::MapLastError();
	}

	if (::listen(guard.handle, static_cast<int>(backlog)) == SOCKET_ERROR)
	{
		return impl::MapLastError();
	}

	return TcpSocket(guard.Release());
}

ValueOrError<TcpSocket, ESocketError> TcpSocket::Accept()
{
	SPT_CHECK(IsValid());

	const SOCKET accepted = ::accept(static_cast<SOCKET>(m_handle), nullptr, nullptr);
	if (accepted == INVALID_SOCKET)
	{
		return impl::MapLastError();
	}

	return TcpSocket(static_cast<Uint64>(accepted));
}

SocketIOResult TcpSocket::Send(Span<const Byte> data)
{
	SPT_CHECK(!data.empty());
	SPT_CHECK(IsValid());

	const SizeType requested = data.size();
	const int sent = ::send(static_cast<SOCKET>(m_handle), reinterpret_cast<const char*>(data.data()), static_cast<int>(requested), 0);
	if (sent == SOCKET_ERROR)
	{
		return { 0, impl::MapLastError() };
	}

	return { static_cast<SizeType>(sent), ESocketError::None };
}

SocketIOResult TcpSocket::Receive(Span<Byte> buffer)
{
	SPT_CHECK(!buffer.empty());
	SPT_CHECK(IsValid());

	const SizeType requested = buffer.size();
	const int received = ::recv(static_cast<SOCKET>(m_handle), reinterpret_cast<char*>(buffer.data()), static_cast<int>(requested), 0);
	if (received == SOCKET_ERROR)
	{
		return { 0, impl::MapLastError() };
	}

	if (received == 0)
	{
		return { 0, ESocketError::Closed };
	}

	return { static_cast<SizeType>(received), ESocketError::None };
}

Bool TcpSocket::SetNonBlocking(Bool enable)
{
	SPT_CHECK(IsValid());

	u_long mode = enable ? 1u : 0u;
	return ::ioctlsocket(static_cast<SOCKET>(m_handle), FIONBIO, &mode) == 0;
}

Uint16 TcpSocket::GetLocalPort() const
{
	SPT_CHECK(IsValid());

	sockaddr_in address{};
	int length = static_cast<int>(sizeof(address));
	if (::getsockname(static_cast<SOCKET>(m_handle), reinterpret_cast<sockaddr*>(&address), &length) != 0)
	{
		return 0;
	}

	return impl::ReadPort(address);
}

void TcpSocket::Close()
{
	if (IsValid())
	{
		::closesocket(static_cast<SOCKET>(m_handle));
		m_handle = s_invalidHandle;
	}
}

ValueOrError<Uint64, ESocketError> TcpSocket::CreateHandle(const SocketAddress& address)
{
	SPT_CHECK(address.IsValid());

	impl::EnsureWinsock();

	const SOCKET handle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (handle == INVALID_SOCKET)
	{
		return impl::MapLastError();
	}

	return static_cast<Uint64>(handle);
}

//////////////////////////////////////////////////////////////////////////////////////////////////
// Polling =======================================================================================

ValueOrError<Int32, ESocketError> PollSockets(Span<SocketPollSlot> slots, Int32 timeoutMs)
{
	SPT_CHECK(slots.size() <= MaxPolledSockets);

	for (SocketPollSlot& slot : slots)
	{
		slot.ready = ESocketPollEvent::None;
	}

	if (slots.empty())
	{
		return 0;
	}

	impl::EnsureWinsock();

	WSAPOLLFD pollFds[MaxPolledSockets];
	for (SizeType index = 0; index < slots.size(); ++index)
	{
		const TcpSocket* socket = slots[index].socket;
		if (socket == nullptr || !socket->IsValid())
		{
			return ESocketError::Failed;
		}

		pollFds[index].fd      = static_cast<SOCKET>(socket->m_handle);
		pollFds[index].events  = impl::ToPollEvents(slots[index].interest);
		pollFds[index].revents = 0;
	}

	const int readyCount = ::WSAPoll(pollFds, static_cast<ULONG>(slots.size()), timeoutMs);
	if (readyCount == SOCKET_ERROR)
	{
		return impl::MapLastError();
	}

	for (SizeType index = 0; index < slots.size(); ++index)
	{
		slots[index].ready = impl::FromPollEvents(pollFds[index].revents);
	}

	return readyCount;
}

} // spt::lib::net
