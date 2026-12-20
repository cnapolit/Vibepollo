// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace platf::dualsense_usbip_microphone {
  // A stream session's microphone (the client's, decoded), which the session's composite DualSenses play as their
  // own microphones: Windows hears the client through "Headset Microphone (DualSense Wireless Controller)".
  // Portable, like dualsense_usbip_protocol, so it is testable on Linux.
  class source {
  public:
    // A reader plays from this far behind the newest sample (two 20 ms packets), waiting for that much again after
    // it runs dry, and is pulled back to it once a stall or the clocks' drift leaves it further behind.
    static constexpr std::uint64_t prebuffer_frames = 1920;
    static constexpr std::uint64_t max_lag_frames = 5760;

    struct reader {
      std::uint64_t position = UINT64_MAX;
      bool buffering = true;
    };

    // Mono float samples at 48 kHz, from the control stream's thread.
    void write(const float *mono, std::size_t frames);
    // The next samples for one microphone, as its isochronous transfer takes them: stereo S16LE at 48 kHz; silence
    // while there are none.
    void read(reader &state, std::span<std::uint8_t> stereo);

  private:
    std::mutex mutex_;
    std::vector<std::int16_t> ring_ = std::vector<std::int16_t>(48000);
    std::uint64_t written_ = 0;
  };

  // The source for a session, known by the gamepad feedback queue its controllers are allocated with, registered
  // while the returned pointer lives.
  std::shared_ptr<source> open(const void *session);
  std::shared_ptr<source> find(const void *session);
}  // namespace platf::dualsense_usbip_microphone
