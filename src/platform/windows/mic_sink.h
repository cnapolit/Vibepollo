/**
 * @file src/platform/windows/mic_sink.h
 * @brief A client's microphone as a Windows capture device: Steam Streaming Microphone.
 */
#pragma once

#include <cstdint>
#include <memory>

namespace platf::mic {

  /**
   * @brief Where a client's decoded microphone goes.
   *
   * Mono float PCM at 48 kHz is written to the "Speakers (Steam Streaming Microphone)" render endpoint, which
   * Steam's driver loops back as "Microphone (Steam Streaming Microphone)". While the sink lives, that microphone
   * is Windows' default capture device (all roles), so games and voice chat on Default hear the client; the
   * previous defaults come back when it closes.
   */
  class sink_t {
  public:
    virtual ~sink_t() = default;
    /** @return false once the endpoint is gone (the sink is then dead). */
    virtual bool write(const float *mono, std::uint32_t frames) = 0;
  };

  /** @return The sink, or null without Steam's driver (Steam not installed or not running). */
  std::unique_ptr<sink_t> open_steam_microphone();

}  // namespace platf::mic
