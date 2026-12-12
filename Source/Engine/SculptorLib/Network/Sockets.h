#pragma once

#include "SculptorLibMacros.h"
#include "SculptorCoreTypes.h"
#include "Utility/ValueOrError.h"


namespace spt::lib::net
{

enum class ESocketError : Uint8
{
	None,
	WouldBlock,
	Closed,
	Refused,
	TimedOut,
	AddressInUse,
	InvalidAddress,
	Failed
};


struct SocketIOResult
{
	SizeType     bytes = 0;
	ESocketError error = ESocketError::None;
};


using GenericSocket = lib::GenericStorage<8u, 16u>;


class SCULPTOR_LIB_API SocketAddress
{
public:

	SocketAddress() = default;

	static ValueOrError<SocketAddress, ESocketError> TryParse(const char* host, Uint16 port);
	static SocketAddress                             Parse(const char* host, Uint16 port);
	static SocketAddress                             Loopback(Uint16 port);
	static SocketAddress                             Any(Uint16 port);

	Uint16 GetPort() const;
	Bool   IsValid() const;

private:

	friend class TcpSocket;

	GenericSocket m_socketImpl;
};


enum class ESocketPollEvent : Uint8
{
	None  = 0,
	Read  = BIT(0),
	Write = BIT(1),
	Error = BIT(2)
};


class SCULPTOR_LIB_API TcpSocket
{
public:

	TcpSocket() = default;
	~TcpSocket();

	TcpSocket(TcpSocket&& other) noexcept;
	TcpSocket& operator=(TcpSocket&& other) noexcept;

	TcpSocket(const TcpSocket&) = delete;
	TcpSocket& operator=(const TcpSocket&) = delete;

	static ValueOrError<TcpSocket, ESocketError> Connect(const SocketAddress& address);
	static ValueOrError<TcpSocket, ESocketError> Listen(const SocketAddress& address, Int32 backlog = 8);

	ValueOrError<TcpSocket, ESocketError> Accept();

	SocketIOResult Send(Span<const Byte> data);
	SocketIOResult Receive(Span<Byte> buffer);

	Bool SetNonBlocking(Bool enable);

	Uint16 GetLocalPort() const;
	void Close();
	Bool IsValid() const { return m_handle != s_invalidHandle; }

private:

	explicit TcpSocket(Uint64 handle);

	static ValueOrError<Uint64, ESocketError> CreateHandle(const SocketAddress& address);

	static constexpr Uint64 s_invalidHandle = static_cast<Uint64>(-1);
	Uint64 m_handle = s_invalidHandle;

	friend SCULPTOR_LIB_API ValueOrError<Int32, ESocketError> PollSockets(Span<struct SocketPollSlot> slots, Int32 timeoutMs);
};


inline constexpr SizeType MaxPolledSockets = 32;

struct SocketPollSlot
{
	TcpSocket*       socket   = nullptr;
	ESocketPollEvent interest = ESocketPollEvent::None;
	ESocketPollEvent ready    = ESocketPollEvent::None;
};

// timeoutMs < 0 waits until a slot is ready. Slots above MaxPolledSockets fail. No heap allocation.
SCULPTOR_LIB_API ValueOrError<Int32, ESocketError> PollSockets(Span<SocketPollSlot> slots, Int32 timeoutMs);

} // spt::lib::net
