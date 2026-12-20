/**
 * @file src/platform/windows/mic_sink.cpp
 * @brief A client's microphone as Windows microphones (see mic_sink.h).
 */
#include "mic_sink.h"

#include <functional>
#include <thread>

#include "dualsense_usbip_microphone.h"
#include "mic_write.h"
#include "src/logging.h"

using namespace std::literals;

namespace platf::mic {
  namespace {

    // COM work on a thread of its own in the MTA: the caller (the control stream's thread, or session teardown) may
    // be in no apartment or in an STA, and the WASAPI objects made here are used from the writer's render thread, which
    // is in the MTA too.
    void in_mta(const std::function<void()> &work) {
      std::thread([&work] {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_SPEED_OVER_MEMORY);
        work();
        if (SUCCEEDED(hr)) {
          CoUninitialize();
        }
      }).join();
    }

    class sink_impl_t: public sink_t {
    public:
      explicit sink_impl_t(const void *session):
          dualsense_ {dualsense_usbip_microphone::open(session)} {
        in_mta([this] {
          auto writer = std::make_unique<platf::audio::mic_write_wasapi_t>();
          writer->requested_device_name = "Steam Streaming Microphone";
          writer->autodetect_patterns = {L"Speakers (Steam Streaming Microphone)", L"Steam Streaming Microphone"};
          if (writer->init() == 0) {
            steam_ = std::move(writer);
          }
        });
        BOOST_LOG(info) << "[mic] the client's microphone plays as its virtual DualSenses' microphones"sv
                        << (steam_ ? " and into Steam Streaming Microphone"sv : ""sv);
      }

      ~sink_impl_t() override {
        if (steam_) {
          in_mta([this] {
            steam_.reset();
          });
        }
      }

      void write(const float *mono, std::uint32_t frames) override {
        dualsense_->write(mono, frames);
        if (steam_ && steam_->write_pcm(mono, frames) != 0) {
          BOOST_LOG(warning) << "[mic] Steam Streaming Microphone went away"sv;
          in_mta([this] {
            steam_.reset();
          });
        }
      }

    private:
      std::shared_ptr<dualsense_usbip_microphone::source> dualsense_;
      std::unique_ptr<platf::audio::mic_write_wasapi_t> steam_;
    };

  }  // namespace

  std::unique_ptr<sink_t> open(const void *session) {
    return std::make_unique<sink_impl_t>(session);
  }

}  // namespace platf::mic
