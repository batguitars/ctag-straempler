/* Copyright 2016, Ableton AG, Berlin. All rights reserved.
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 *  If you would like to incorporate Link into a proprietary software application,
 *  please contact <link-devs@ableton.com>.
 */

#pragma once

#include <ableton/discovery/AsioTypes.hpp>
#include <ableton/util/SafeAsyncHandler.hpp>
#include <array>
#include <cassert>

// Straempler: packets with sound go to link_sync.cpp from here, in batches of 10 ms
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
extern "C" bool link_sound(const uint8_t* p, size_t n);

namespace ableton
{
namespace platforms
{
namespace asio
{

template <std::size_t MaxPacketSize>
struct Socket
{
  Socket(::asio::io_context& io, ::asio::ip::udp protocol)
    : mpImpl(std::make_shared<Impl>(io, protocol))
  {
  }

  Socket(const Socket&) = delete;
  Socket& operator=(const Socket&) = delete;

  Socket(Socket&& rhs)
    : mpImpl(std::move(rhs.mpImpl))
  {
  }

  std::size_t send(const uint8_t* const pData,
                   const size_t numBytes,
                   const discovery::UdpEndpoint& to)
  {
    assert(numBytes <= MaxPacketSize);
    return mpImpl->mSocket.send_to(::asio::buffer(pData, numBytes), to);
  }

  template <typename Handler>
  void receive(Handler handler)
  {
    mpImpl->mHandler = std::move(handler);
    mpImpl->mSocket.async_receive_from(
      ::asio::buffer(mpImpl->mReceiveBuffer, MaxPacketSize),
      mpImpl->mSenderEndpoint,
      util::makeAsyncSafe(mpImpl));
  }

  discovery::UdpEndpoint endpoint() const { return mpImpl->mSocket.local_endpoint(); }

  struct Impl : std::enable_shared_from_this<Impl>
  {
    Impl(::asio::io_context& io, ::asio::ip::udp protocol)
      : mSocket(io, protocol)
    {
    }

    ~Impl()
    {
      // Ignore error codes in shutdown and close as the socket may
      // have already been forcibly closed
      ::asio::error_code ec;
      mSocket.shutdown(::asio::ip::udp::socket::shutdown_both, ec);
      mSocket.close(ec);
    }

    void operator()(const ::asio::error_code& error, std::size_t numBytes)
    {
      if (!error && link_sound(mReceiveBuffer.data(), numBytes))
      {
        vTaskDelay(1); // (one turn of the io_context costs more than ten packets)
        for (;;)
        {
          socklen_t size = static_cast<socklen_t>(mSenderEndpoint.capacity());
          const int got = ::recvfrom(mSocket.native_handle(), mReceiveBuffer.data(),
            MaxPacketSize, MSG_DONTWAIT,
            reinterpret_cast<sockaddr*>(mSenderEndpoint.data()), &size);
          if (got < 0)
          {
            mSocket.async_receive_from(::asio::buffer(mReceiveBuffer, MaxPacketSize),
              mSenderEndpoint, util::makeAsyncSafe(this->shared_from_this()));
            return;
          }
          mSenderEndpoint.resize(size);
          numBytes = static_cast<std::size_t>(got);
          if (numBytes > 0 && !link_sound(mReceiveBuffer.data(), numBytes))
          {
            break; // (another message: Link's own way, which listens again)
          }
        }
      }
      if (!error && numBytes > 0 && numBytes <= MaxPacketSize)
      {
        const auto bufBegin = begin(mReceiveBuffer);
        mHandler(mSenderEndpoint, bufBegin, bufBegin + static_cast<ptrdiff_t>(numBytes));
      }
    }

    discovery::UdpSocket mSocket;
    discovery::UdpEndpoint mSenderEndpoint;
    using Buffer = std::array<uint8_t, MaxPacketSize>;
    Buffer mReceiveBuffer;
    using ByteIt = typename Buffer::const_iterator;
    std::function<void(const discovery::UdpEndpoint&, ByteIt, ByteIt)> mHandler;
  };

  std::shared_ptr<Impl> mpImpl;
};

} // namespace asio
} // namespace platforms
} // namespace ableton
