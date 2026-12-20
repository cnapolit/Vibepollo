/**
 * @file src/platform/windows/mic_sink.h
 * @brief A client's microphone as Windows microphones.
 */
#pragma once

#include <cstdint>
#include <memory>

namespace platf::mic {

  /**
   * @brief Where a client's decoded microphone goes: mono float PCM at 48 kHz.
   *
   * The session's composite DualSenses play it as their own microphones ("Headset Microphone (DualSense Wireless
   * Controller)", which Windows makes its default when the controller arrives). Where Steam's driver is installed it
   * also plays into "Speakers (Steam Streaming Microphone)", heard as "Microphone (Steam Streaming Microphone)".
   * Windows' default devices are left as they are.
   */
  class sink_t {
  public:
    virtual ~sink_t() = default;
    virtual void write(const float *mono, std::uint32_t frames) = 0;
  };

  /** @param session The session's gamepad feedback queue, which its controllers are allocated with. */
  std::unique_ptr<sink_t> open(const void *session);

}  // namespace platf::mic
