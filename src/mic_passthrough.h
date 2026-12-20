/**
 * @file src/mic_passthrough.h
 * @brief A client's microphone, sent on the control stream (type 0x3003), played into a host microphone.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

struct OpusDecoder;

namespace platf::mic {
  class sink_t;
}

namespace mic {

  /**
   * @brief One session's microphone: decodes the client's packets in order and plays them into the host's microphone.
   *
   * A packet is `[seq_hi, seq_lo, channels = 1, flags = 0]` and one mono Opus packet at 48 kHz (xenstalker02's Vibelight and
   * Vibepollo, and Satelight's client, send it so). The control stream delivers them in order, losing some: a gap is filled
   * from the next packet's in-band FEC, or concealed, and a late one is dropped. On Windows it plays as the session's
   * virtual DualSenses' microphones (see platform/windows/mic_sink.h).
   */
  class passthrough_t {
  public:
    /** @param session The session's gamepad feedback queue, which its controllers are allocated with. */
    explicit passthrough_t(const void *session);
    ~passthrough_t();
    passthrough_t(const passthrough_t &) = delete;
    passthrough_t &operator=(const passthrough_t &) = delete;

    /** On the control stream's thread. */
    void packet(std::string_view payload);

  private:
    bool open();
    void play(const float *pcm, int frames);

    [[maybe_unused]] const void *session_;
    std::unique_ptr<OpusDecoder, void (*)(OpusDecoder *)> decoder_;
    std::unique_ptr<platf::mic::sink_t> sink_;
    bool tried_ = false;
    bool off_ = false;
    bool have_seq_ = false;
    std::uint16_t next_seq_ = 0;
    std::vector<float> pcm_;

    std::uint64_t packets_ = 0;
    std::uint64_t concealed_ = 0;
    std::uint64_t recovered_ = 0;
    std::uint64_t late_ = 0;
    std::uint64_t errors_ = 0;
  };

}  // namespace mic
