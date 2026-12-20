/**
 * @file src/mic_passthrough.cpp
 * @brief A client's microphone into a host microphone (see mic_passthrough.h).
 */
#include "mic_passthrough.h"

#include <opus/opus.h>

#include "logging.h"

#ifdef _WIN32
  #include "platform/windows/mic_sink.h"
#endif

using namespace std::literals;

#ifndef _WIN32
namespace platf::mic {
  class sink_t {
  public:
    virtual ~sink_t() = default;
    virtual bool write(const float *mono, std::uint32_t frames) = 0;
  };
}  // namespace platf::mic
#endif

namespace mic {
  namespace {
    constexpr int rate = 48000;
    // The most a packet holds (120 ms), and the longest gap concealed rather than started over (500 ms of 20 ms packets).
    constexpr int max_frames = rate * 120 / 1000;
    constexpr int max_gap = 25;
  }  // namespace

  passthrough_t::passthrough_t():
      decoder_ {nullptr, opus_decoder_destroy},
      pcm_(max_frames) {
  }

  passthrough_t::~passthrough_t() {
    if (tried_) {
      BOOST_LOG(info) << "[mic] session end: packets="sv << packets_ << " recovered="sv << recovered_ << " concealed="sv << concealed_
                      << " late="sv << late_ << " errors="sv << errors_;
    }
  }

  bool passthrough_t::open() {
    int err = OPUS_OK;
    decoder_.reset(opus_decoder_create(rate, 1, &err));
    if (err != OPUS_OK || !decoder_) {
      BOOST_LOG(error) << "[mic] can't make an Opus decoder: "sv << opus_strerror(err);
      return false;
    }
#ifdef _WIN32
    sink_ = platf::mic::open_steam_microphone();
    if (!sink_) {
      BOOST_LOG(warning) << "[mic] the client sends its microphone, but Steam Streaming Microphone isn't here (is Steam running?)"sv;
      return false;
    }
    BOOST_LOG(info) << "[mic] the client's microphone plays into Steam Streaming Microphone"sv;
    return true;
#else
    BOOST_LOG(warning) << "[mic] the client sends its microphone; this platform has nowhere to play it"sv;
    return false;
#endif
  }

  void passthrough_t::play(const float *pcm, int frames) {
    if (dead_ || frames <= 0) {
      return;
    }
    if (!sink_->write(pcm, static_cast<std::uint32_t>(frames))) {
      BOOST_LOG(error) << "[mic] Steam Streaming Microphone went away; the client's microphone is off for this session"sv;
      dead_ = true;
    }
  }

  void passthrough_t::packet(std::string_view payload) {
    if (dead_) {
      return;
    }
    if (!tried_) {
      tried_ = true;
      if (!open()) {
        dead_ = true;
        return;
      }
    }
    const auto *bytes = reinterpret_cast<const unsigned char *>(payload.data());
    if (payload.size() <= 4 || payload.size() > 4000 || bytes[2] != 1 || bytes[3] != 0) {
      ++errors_;
      return;
    }
    const std::uint16_t seq = static_cast<std::uint16_t>((bytes[0] << 8) | bytes[1]);
    const auto *opus = bytes + 4;
    const auto length = static_cast<opus_int32>(payload.size() - 4);
    const int frames = opus_packet_get_nb_samples(opus, length, rate);
    if (frames <= 0 || frames > max_frames) {
      ++errors_;
      return;
    }
    ++packets_;

    if (have_seq_) {
      const auto ahead = static_cast<std::int16_t>(seq - next_seq_);
      if (ahead < 0) {
        ++late_;
        return;
      }
      if (ahead > 0 && ahead <= max_gap) {
        // Lost packets: all but the last concealed, the last rebuilt from this packet's FEC where it carries one.
        for (int lost = 0; lost < ahead - 1; ++lost) {
          play(pcm_.data(), opus_decode_float(decoder_.get(), nullptr, 0, pcm_.data(), frames, 0));
          ++concealed_;
        }
        const int rebuilt = opus_decode_float(decoder_.get(), opus, length, pcm_.data(), frames, 1);
        play(pcm_.data(), rebuilt);
        ++recovered_;
      }
      // Further than that: the client started over (or a long stall); carry on from here.
    }
    have_seq_ = true;
    next_seq_ = static_cast<std::uint16_t>(seq + 1);
    if (dead_) {
      return;
    }

    const int decoded = opus_decode_float(decoder_.get(), opus, length, pcm_.data(), max_frames, 0);
    if (decoded < 0) {
      ++errors_;
      return;
    }
    play(pcm_.data(), decoded);
    if (packets_ == 1) {
      BOOST_LOG(info) << "[mic] first packet from the client"sv;
    } else if (packets_ % 3000 == 0) {
      BOOST_LOG(info) << "[mic] packets="sv << packets_ << " recovered="sv << recovered_ << " concealed="sv << concealed_
                      << " late="sv << late_ << " errors="sv << errors_;
    }
  }

}  // namespace mic
