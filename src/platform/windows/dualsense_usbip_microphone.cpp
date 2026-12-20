// SPDX-License-Identifier: GPL-3.0-or-later
#include "dualsense_usbip_microphone.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace platf::dualsense_usbip_microphone {
  namespace {
    std::mutex registry_mutex;
    std::map<const void *, std::weak_ptr<source>> registry;
  }  // namespace

  void source::write(const float *mono, std::size_t frames) {
    std::lock_guard lock {mutex_};
    for (std::size_t i = 0; i < frames; ++i) {
      const float sample = std::clamp(mono[i], -1.0f, 1.0f);
      ring_[(written_ + i) % ring_.size()] = static_cast<std::int16_t>(std::lrint(sample * 32767.0f));
    }
    written_ += frames;
  }

  void source::read(reader &state, std::span<std::uint8_t> stereo) {
    const std::size_t frames = stereo.size() / 4;
    std::lock_guard lock {mutex_};
    auto &position = state.position;
    if (position > written_ || written_ - position > max_lag_frames) {
      position = written_ > prebuffer_frames ? written_ - prebuffer_frames : 0;
    }
    if (state.buffering && written_ - position < prebuffer_frames) {
      std::fill(stereo.begin(), stereo.end(), 0);
      return;
    }
    state.buffering = false;
    const std::size_t ready = static_cast<std::size_t>(std::min<std::uint64_t>(frames, written_ - position));
    for (std::size_t i = 0; i < ready; ++i) {
      const auto sample = static_cast<std::uint16_t>(ring_[(position + i) % ring_.size()]);
      const std::uint8_t bytes[4] {static_cast<std::uint8_t>(sample), static_cast<std::uint8_t>(sample >> 8), static_cast<std::uint8_t>(sample), static_cast<std::uint8_t>(sample >> 8)};
      std::memcpy(stereo.data() + i * 4, bytes, 4);
    }
    std::fill(stereo.begin() + ready * 4, stereo.end(), 0);
    position += ready;
    if (ready < frames) {
      state.buffering = true;
    }
  }

  std::shared_ptr<source> open(const void *session) {
    auto created = std::make_shared<source>();
    std::lock_guard lock {registry_mutex};
    std::erase_if(registry, [](const auto &entry) {
      return entry.second.expired();
    });
    registry[session] = created;
    return created;
  }

  std::shared_ptr<source> find(const void *session) {
    std::lock_guard lock {registry_mutex};
    const auto it = registry.find(session);
    return it == registry.end() ? nullptr : it->second.lock();
  }
}  // namespace platf::dualsense_usbip_microphone
